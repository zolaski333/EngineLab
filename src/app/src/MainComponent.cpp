#include <enginelab/app/MainComponent.hpp>
#include <enginelab/app/EngineScene.hpp>
#include <enginelab/app/Theme.hpp>
#include <enginelab/foundation/PathText.hpp>
#include <enginelab/foundation/ThreadScheduling.hpp>
#include <enginelab/gasdynamics/ExhaustNetworkLayout.hpp>
#include <enginelab/audio/ImpulseResponseLoader.hpp>
#include <enginelab/calibration/CalibrationJson.hpp>
#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/ecu/EcuMapExplanation.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/foundation/CylinderResize.hpp>
#include <enginelab/serialization/EngineFileVersion.hpp>
#include <algorithm>
#include <array>
#include <variant>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace enginelab {
namespace {

/** The Vehicle window: hides on close, as the Fuel window does. */
class VehicleWindow final : public juce::DocumentWindow {
public:
    VehicleWindow() : juce::DocumentWindow("EngineLab - Vehicle", ui::colours::background,
                                           juce::DocumentWindow::closeButton, true) {
        setUsingNativeTitleBar(true);
        setResizable(false, false);
    }
    void closeButtonPressed() override { setVisible(false); }
private:
    /** Its own tooltips: a tooltip window parented to another window shows
        none over this one. */
    juce::TooltipWindow tooltips_ { this, 650 };
};
constexpr std::array<std::uint32_t, 8> curveColours {
    0xfff26b38, 0xff40c4ff, 0xff9ccc65, 0xffffca28, 0xffab76ff, 0xffff6e9d, 0xff26d7ae, 0xffef5350
};
[[nodiscard]] juce::String utf8(const char* text) { return juce::String::fromUTF8(text); }
[[nodiscard]] juce::String utf8(const std::string& text) { return juce::String::fromUTF8(text.c_str()); }

/** The view's fine exhaust mesh, never coarser than `config`'s production
 *  mesh: a two-stroke already runs 100 mm cells, finer than the 180 mm view.
 *  Empty: the production mesh. */
[[nodiscard]] std::optional<double> exhaustCellLengthFor(const ui::EngineViewport& viewport,
                                                         const EngineConfig& config) {
    const auto chosen = viewport.exhaustCellLengthM();
    if (!chosen) return std::nullopt;
    return std::min(*chosen, EngineSimulator::productionExhaustCellLengthM(config));
}

/** A path that keeps every character of the file name, on Windows too.
 *  `std::filesystem::path` reads a narrow string through the active code page
 *  on Windows, which drops accents, and a wide one through the locale on
 *  Linux, which can throw under LC_ALL=C: each platform gets the encoding its
 *  own `path` is native in. */
[[nodiscard]] std::filesystem::path pathOf(const juce::File& file) {
#if defined(_WIN32)
    return std::filesystem::path(file.getFullPathName().toWideCharPointer());
#else
    return std::filesystem::path(file.getFullPathName().toRawUTF8());
#endif
}

[[nodiscard]] juce::File fileOf(const std::filesystem::path& path) {
#if defined(_WIN32)
    return juce::File(juce::String(path.wstring().c_str()));
#else
    return juce::File(juce::String::fromUTF8(pathText(path).c_str()));
#endif
}

[[nodiscard]] std::filesystem::path resolveCatalogRoot() {
    const auto executable = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const std::array<std::filesystem::path, 4> candidates {
        pathOf(executable.getParentDirectory()),
        pathOf(executable.getParentDirectory().getParentDirectory()),
        std::filesystem::path(ENGINELAB_CATALOG_ROOT),
        std::filesystem::current_path()
    };
    for (const auto& candidate : candidates)
        if (std::filesystem::is_directory(candidate / "engines")
            && std::filesystem::is_directory(candidate / "parts")) return candidate;
    return std::filesystem::path(ENGINELAB_CATALOG_ROOT);
}

/** The user's own files: saved engines, settings, recovery copies. */
[[nodiscard]] juce::File userFolder() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("EngineLab");
}

[[nodiscard]] juce::File engineStartedMarker() { return userFolder().getChildFile("engine-started"); }

/** Where "Save engine" writes. */
[[nodiscard]] juce::File savedEnginesFolder() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("EngineLab").getChildFile("engines");
}

[[nodiscard]] juce::String issuesText(const std::vector<calibration::CalibrationIssue>& issues) {
    juce::StringArray lines;
    for (const auto& issue : issues) lines.add(utf8(issue.path + ": " + issue.message));
    return lines.joinIntoString("\n");
}

[[nodiscard]] juce::String csvField(const std::string& source) {
    auto value = juce::String::fromUTF8(source.c_str());
    value = value.replace("\"", "\"\"");
    return "\"" + value + "\"";
}
}

MainComponent::MainComponent() {
    startup_ = ui::parseStartupOptions(juce::JUCEApplicationBase::getCommandLineParameterArray());
    openLog();
    catalogRoot_ = resolveCatalogRoot();
    const auto savedEngineErrors = loadPresets();
    config_ = presets_[std::min<std::size_t>(1, presets_.size() - 1)].config;
    setSize(1'440, 860);
    setOpaque(true);
    setWantsKeyboardFocus(true);
    model_.units.load();
    listeningRoom_.load();
    if (listeningRoom_.file.isNotEmpty())
        (void)loadListeningRoomFile(juce::File(listeningRoom_.file));

    refreshEngineChoices();
    topBar_.onEngineSelected = [this](int presetIndex) { selectEngine(presetIndex); };
    topBar_.onUnloadedEngineSelected = [this](const ui::TopBar::UnloadedEngine& engine) {
        showError(engine.file + utf8(" is not loaded"),
                  engine.reason + utf8("\n\nCorrect the file, then choose Reload engine (Return) to read the "
                                       "engine files again."));
    };
    topBar_.onMenu = [this](ui::TopMenu menu, juce::Component& anchor) { showTopMenu(menu, anchor); };

    controls_.ignition.onClick = [this] {
        if (runtime_) runtime_->setIgnitionEnabled(controls_.ignition.getToggleState());
    };
    controls_.starter.onStateChange = [this] {
        if (runtime_) runtime_->setStarterEngaged(starterKeyDown_
            || controls_.starter.getState() == juce::Button::buttonDown);
    };
    controls_.dyno.onClick = [this] { toggleDyno(); };
    controls_.gearDown.onClick = [this] { if (runtime_) runtime_->shiftDown(); };
    controls_.gearUp.onClick = [this] { if (runtime_) runtime_->shiftUp(); };
    controls_.cruise.onClick = [this] { if (runtime_) runtime_->toggleCruise(); };
    controls_.onNitrousArm = [this] { setNitrousArmed(!controls_.nitrousArmed()); };
    controls_.onAntiLagToggle = [this] {
        if (!runtime_ || runtime_->dynoRunning()) return;
        const auto store = runtime_->calibrationStore();
        const auto on = store->snapshot()->scalar(calibration::keys::antiLagEnabled).value_or(0.0) >= 0.5;
        (void)EquipmentWindow::publishScalar(*store, calibration::keys::antiLagEnabled, on ? 0.0 : 1.0);
    };
    controls_.onEngineBrakeStage = [this](std::uint32_t stage) {
        if (!runtime_) return;
        runtime_->setEngineBrakeStage(stage);
        controls_.setEngineBrakeStage(stage);
    };
    controls_.onExhaustValveMode = [this](ExhaustValveMode mode) { setExhaustValveMode(mode); };
    controls_.automatic.onClick = [this] {
        if (runtime_) runtime_->setAutomaticShifting(!model_.state.automaticShifting);
    };
    controls_.resetTrip.onClick = [this] { if (runtime_) runtime_->resetTrip(); };
    controls_.onThrottlePreset = [this](double fraction) { setThrottlePreset(fraction); };
    controls_.throttle.onValueChange = [this] {
        if (runtime_) runtime_->setThrottle(controls_.throttle.getValue() / 100.0);
    };
    controls_.afrTrim.slider.onValueChange = [this] {
        if (runtime_) runtime_->setAirFuelRatioTrim(controls_.afrTrim.slider.getValue());
    };
    controls_.sparkTrim.slider.onValueChange = [this] {
        if (runtime_) runtime_->setIgnitionTrimDegrees(controls_.sparkTrim.slider.getValue());
    };

    auto& dyno = side_.dyno;
    dyno.onSelectRun = [this](int runIndex) { selectRun(runIndex); };
    dyno.onDoneTyping = [this] { grabKeyboardFocus(); };
    dyno.onRenameRun = [this](const juce::String& name) {
        auto* presentation = selectedPresentation();
        if (presentation == nullptr || name.isEmpty()) return;
        presentation->name = name;
        side_.dyno.syncRuns();
    };
    dyno.onCycleColour = [this] {
        auto* presentation = selectedPresentation();
        if (presentation == nullptr) return;
        const auto found = std::find(curveColours.begin(), curveColours.end(), presentation->colour);
        const auto index = found == curveColours.end() ? 0U
            : (static_cast<std::size_t>(std::distance(curveColours.begin(), found)) + 1U) % curveColours.size();
        presentation->colour = curveColours[index];
        side_.dyno.syncRuns();
    };
    dyno.onToggleVisibility = [this] {
        auto* presentation = selectedPresentation();
        if (presentation == nullptr) return;
        presentation->visible = !presentation->visible;
        side_.dyno.syncRuns();
    };
    dyno.onDeleteRun = [this] {
        const auto* run = model_.selectedArchivedRun();
        if (run == nullptr) return;
        const auto selected = model_.selectedRun;
        const auto id = run->id;
        (void)dynoArchive_->erase(id);
        model_.presentations.erase(id);
        collectFinishedRuns();
        model_.selectedRun = model_.archivedRuns.empty() ? -1
            : std::min(selected, static_cast<int>(model_.archivedRuns.size()) - 1);
        side_.dyno.syncRuns();
    };
    dyno.onExportCsv = [this] { exportDynoCsv(); };
    side_.audio.onExhaustPreset = [this](int presetIndex) { applyExhaustPreset(presetIndex); };
    side_.onShowInjectors = [this] { (void)viewport_.showInjectors(); };
    side_.onShowFuel = [this] { showFuelWindow(); };
    // The Vehicle window's edits: live, as the gearbox inspector's are.
    vehiclePanel_.onEdit = [this](const VehicleConfig& vehicle) -> juce::String {
        auto edited = config_;
        edited.vehicle = vehicle;
        if (const auto invalid = validateEngineConfig(edited)) return juce::String::fromUTF8(invalid->c_str());
        if (runtime_ && runtime_->dynoRunning()) return "Stop the dyno first: the bench holds the engine.";
        if (!applyEngineEdit(edited)) return "The engine did not take the edit.";
        return {};
    };
    try {
        fuelPresets_ = loadFuelPresets(catalogRoot_);
    } catch (const std::exception&) {
        // A malformed parts/fuels.yaml: the engine's own fuel is edited only.
    }
    viewport_.setFuelPresets(fuelPresets_);
    try {
        viewport_.setPartsLibrary(loadPartsLibrary(catalogRoot_));
    } catch (const std::exception&) {
        // No parts library: the fuel system is not offered on click.
    }
    viewport_.setWheelModifierCheck([this] { return wheelModifierDown(); });
    viewport_.setGasFieldSource([this](double crankAngleDegrees, GasFieldSnapshot& field) {
        if (!runtime_) return false;
        runtime_->requestGasField(crankAngleDegrees);
        return runtime_->latestGasField(field);
    });
    viewport_.setConfigEditor([this](const EngineConfig& edited) { return applyEngineEdit(edited); });
    viewport_.setCylinderEditor([this](const EngineConfig& edited) { return applyEngineEdit(edited); });
    viewport_.onExhaustResolutionChanged = [this] { applyExhaustResolution(); };
    viewport_.onClaimKeyboard = [this] {
        if (ecuTuner_) ecuTuner_->releaseKeys();
        if (!hasKeyboardFocus(false)) grabKeyboardFocus();
    };
    viewport_.onTimeScaleRequested = [this](double timeScale) {
        if (runtime_) runtime_->setTimeScale(timeScale);
    };
    viewport_.setGasProbeSource([this](std::int32_t element, std::uint8_t sample, GasProbeTrace& trace) {
        if (!runtime_) return false;
        runtime_->requestGasProbe(element, sample);
        return runtime_->latestGasProbe(trace);
    });

    for (juce::Component* panel : { static_cast<juce::Component*>(&topBar_),
                                    static_cast<juce::Component*>(&controlsViewport_),
                                    static_cast<juce::Component*>(&viewport_),
                                    static_cast<juce::Component*>(&readouts_),
                                    static_cast<juce::Component*>(&side_),
                                    static_cast<juce::Component*>(&status_) })
        addAndMakeVisible(*panel);
    controlsViewport_.setViewedComponent(&controls_, false);
    controlsViewport_.setScrollBarsShown(true, false);
    controlsViewport_.setScrollBarThickness(8);
    controls_.onLayoutChanged = [this] { resized(); };
    addChildComponent(layoutDivider_);
    layoutDivider_.onDrag = [this](int y) {
        layout_.ecuShare = ui::ecuShareAt(getLocalBounds(), y);
        resized();
    };
    layoutDivider_.onReset = [this] {
        layout_.ecuShare = ui::LayoutSettings::defaultEcuShare;
        setMainLayout(layout_.layout);
    };
    layoutDivider_.onDone = [this] { if (!bench_) layout_.save(); };
    status_.onLayout = [this](ui::MainLayout layout) { setMainLayout(layout); };
    refreshKeyCaps();

    selectEngine(startup_ ? 0 : std::min(1, static_cast<int>(presets_.size()) - 1));
    if (startup_) {
        runStartupReport();
        return;
    }
    if (!savedEngineErrors.isEmpty())
        showError(utf8("Engine files"), savedEngineErrors.joinIntoString("\n"));
    {
        juce::String benchError;
        bench_ = ui::parseUiBench(juce::JUCEApplicationBase::getCommandLineParameterArray(), benchError);
        if (benchError.isNotEmpty()) {
            std::cerr << "--ui-bench: " << benchError << '\n';
            juce::MessageManager::callAsync([] { juce::JUCEApplicationBase::quit(); });
        }
    }
    // As left the last time; a scripted scene starts from the default.
    if (!bench_) {
        layout_.load();
        if (layout_.layout != ui::MainLayout::engine) setMainLayout(layout_.layout);
    }
    // A scripted scene is not a session of the user's.
    if (!bench_)
        startSessionRecovery(userFolder().getChildFile("recovery"));
    if (!bench_ && ui::StartHint::needed(engineStartedMarker())) viewport_.addAndMakeVisible(startHint_);
    resized();
    startTimerHz(30);
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<MainComponent>(this)] {
        if (!safe) return;
        safe->grabKeyboardFocus();
        safe->offerSessionRecovery();
    });
}

void MainComponent::openLog() {
    const auto arguments = juce::JUCEApplicationBase::getCommandLineParameterArray();
    const auto folder = startup_ ? startup_->logFolder
        : arguments.contains("--ui-bench") ? std::optional<juce::File> {} : userFolder().getChildFile("logs");
    if (!folder) return;
    log_ = std::make_unique<AppLog>(*folder);
    installIncidentReport(*folder, ProjectInfo::versionString);
    log("EngineLab " + juce::String(ProjectInfo::versionString) + ", " + juce::SystemStats::getOperatingSystemName()
        + ", " + juce::SystemStats::getCpuModel().trim() + ", " + juce::String(juce::SystemStats::getNumCpus())
        + " threads, " + juce::String(juce::SystemStats::getMemorySizeInMegabytes()) + " MB");
    log("Program: " + juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName());
    if (log_->newIncident() != juce::File()) log("Last time ended on an error: " + log_->newIncident().getFileName());
}

juce::String MainComponent::incidentNotice() const {
    if (!log_ || log_->newIncident() == juce::File()) return {};
    return utf8("EngineLab stopped on an error last time. The report is in ") + log_->newIncident().getFullPathName()
        + utf8("; it stays on this computer. Attach it to an issue on the project page to have the error looked at.");
}

void MainComponent::checkSimulation() {
    if (!graphicsLogged_ && viewport_.graphicsCard().isNotEmpty()) {
        graphicsLogged_ = true;
        log("Graphics: " + viewport_.graphicsCard());
    }
    if (simulationFailureSaid_ || !runtime_) return;
    const auto failure = runtime_->failure();
    if (!failure) return;
    simulationFailureSaid_ = true;
    shutdownAudio(); // nothing feeds it any more
    showError(utf8("The simulation stopped"),
        utf8(config_.name) + utf8(": ") + utf8(*failure)
            + utf8(".\n\nReload the engine (Enter) or choose another one to go on. Your edits are kept."));
}

void MainComponent::runStartupReport() {
    const auto& options = *startup_;
    recoveryPeriodSeconds_ = options.recoverySeconds;
    if (options.recoveryFolder) startSessionRecovery(*options.recoveryFolder);
    recoveredCount_ = recoveredEdits_.size();
    if (recoveryPending_) answerSessionRecovery(options.recover);
    if (options.probeEdit) {
        auto edited = config_;
        edited.idleRpm += 10.0;
        (void)applyEngineEdit(edited);
        (void)keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
    }
    if (options.probeView.isNotEmpty()) {
        using Refused = ui::EngineSceneRenderer::RefusedTargets;
        viewport_.refuseTargetsForTest(options.probeView == "all" ? Refused::all
            : options.probeView == "multisampled" ? Refused::multisampled : Refused::none);
        if (options.probeView == "driver") viewport_.refuseDriverForTest();
        startTimerHz(30);
        juce::Timer::callAfterDelay(3'000, [safe = juce::Component::SafePointer<MainComponent>(this)] {
            if (safe) safe->writeStartupReport();
            juce::JUCEApplicationBase::quit();
        });
        return;
    }
    writeStartupReport();
    if (options.probeEdit) startTimerHz(30); // until the test kills it
    else if (options.probeCrash == "runtime") {
        runtime_->failNextStepForTest();
        startTimerHz(30); // timerCallback finds it and quits
    } else juce::MessageManager::callAsync([kind = options.probeCrash] {
        ui::crashForTest(kind);
        juce::JUCEApplicationBase::quit();
    });
}

void MainComponent::writeStartupReport() {
    updateModified();
    juce::String text;
    text << "version=" << ProjectInfo::versionString << "\n"
         << "catalogue=" << fileOf(catalogRoot_).getFullPathName() << "\n"
         << "engine=" << utf8(config_.name) << "\n"
         << "idle_rpm=" << juce::roundToInt(config_.idleRpm) << "\n"
         << "modified=" << (configModified_ || calibrationModified_ ? 1 : 0) << "\n"
         << "recovered=" << static_cast<int>(recoveredCount_) << "\n"
         << "recovery_errors=" << recoveryErrors_.size() << "\n"
         << "incident=" << (log_ && log_->newIncident() != juce::File() ? 1 : 0) << "\n"
         << "view=" << viewport_.rendererStatus() << "\n"
         << "impulse_response=" << impulseResponseStatus_ << "\n"
         << "accuracy_rows="
         << static_cast<int>(loadAccuracySheet(accuracySheetFile(fileOf(catalogRoot_))).engines.size()) << "\n";
    if (!startup_->report.replaceWithText(text)) std::cerr << "--startup-report: cannot write the file\n";
}

void MainComponent::startSessionRecovery(const juce::File& folder) {
    constexpr int maximumSessions = 16;
    const auto lockPrefix = "EngineLab-recovery-" + juce::String::toHexString(folder.getFullPathName().hashCode64()) + "-";
    std::filesystem::path own;
    for (int session = 0; session < maximumSessions; ++session) {
        auto lock = std::make_unique<juce::InterProcessLock>(lockPrefix + juce::String(session));
        if (!lock->enter(0)) continue; // another EngineLab is running with it
        const auto file = folder.getChildFile("session-" + juce::String(session) + ".json");
        if (file.existsAsFile()) recoveredFiles_.push_back(pathOf(file));
        if (!recoveryLock_) {
            recoveryLock_ = std::move(lock);
            own = pathOf(file);
        } else {
            lock->exit();
        }
    }
    if (!recoveryLock_) return;
    recovery_ = std::make_unique<SessionRecoveryWriter>(own);
    for (const auto& file : recoveredFiles_) {
        auto read = readSessionRecovery(file);
        for (const auto& error : read.errors) recoveryErrors_.add(utf8(error));
        if (!read.errors.empty()) {
            // Kept for whoever wants to look at it, never read again.
            const auto damaged = fileOf(file);
            (void)damaged.copyFileTo(damaged.getSiblingFile(damaged.getFileName() + ".unreadable"));
        }
        std::move(read.edits.begin(), read.edits.end(), std::back_inserter(recoveredEdits_));
    }
    recoveryPending_ = !recoveredEdits_.empty();
    if (!recoveryPending_) copySessionEdits(std::exchange(recoveredFiles_, {}));
}

void MainComponent::offerSessionRecovery() {
    const auto unreadable = recoveryErrors_.isEmpty() ? juce::String()
        : utf8("\n\nNot readable, and set aside: ") + recoveryErrors_.joinIntoString("; ");
    if (!recoveryPending_) {
        if (!recoveryErrors_.isEmpty())
            showError(utf8("Unsaved edits not recovered"),
                utf8("EngineLab did not quit normally last time, and its copy of the unsaved edits could not be read.")
                    + unreadable);
        else if (const auto incident = incidentNotice(); incident.isNotEmpty())
            showError(utf8("EngineLab stopped last time"), incident);
        return;
    }
    juce::StringArray names;
    for (const auto& edit : recoveredEdits_) names.addIfNotAlreadyThere(utf8(edit.name));
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    ui::showOkCancel(this, juce::MessageBoxIconType::QuestionIcon, utf8("Restore unsaved edits?"),
        utf8("EngineLab did not quit normally last time. Edits not saved: ") + names.joinIntoString(utf8(", "))
            + utf8(".") + unreadable
            + (incidentNotice().isEmpty() ? juce::String() : utf8("\n\n") + incidentNotice()),
        utf8("Restore"), utf8("Discard"),
        [safe](bool accepted) {
            if (!safe) return;
            safe->answerSessionRecovery(accepted);
            safe->grabKeyboardFocus();
        });
}

void MainComponent::answerSessionRecovery(bool restore) {
    if (!recoveryPending_) return;
    recoveryPending_ = false;
    auto edits = std::exchange(recoveredEdits_, {});
    auto files = std::exchange(recoveredFiles_, {});
    if (!restore) {
        copySessionEdits(std::move(files));
        return;
    }
    juce::StringArray notRestored;
    // The engines kept for later first: the running one is switched to last.
    std::stable_partition(edits.begin(), edits.end(), [](const RecoveredEdit& edit) { return !edit.running; });
    for (auto& edit : edits) {
        (void)restoreAudioVoicing(edit.config, catalogRoot_);
        auto store = storeFor(Preset { edit.config, edit.calibration, {} });
        const auto index = presetIndexOf(edit.name);
        if (index >= 0 && index != selectedPresetIndex_ && !edit.running) {
            sessionEdits_.insert_or_assign(edit.name, SessionEdit { edit.config, std::move(store) });
            continue;
        }
        if (!switchEngine(edit.config, std::move(store), std::nullopt)) {
            notRestored.add(utf8(edit.name));
            continue;
        }
        if (selectedPresetIndex_ < 0) {
            // An engine of no file: nothing on disk is what it is now.
            baseline_ = {};
            configChanged_ = true;
        }
    }
    refreshEngineChoices();
    updateModified();
    if (notRestored.isEmpty()) {
        copySessionEdits(std::move(files));
        return;
    }
    // Their copy is kept beside, whole.
    for (const auto& file : files) {
        const auto kept = fileOf(file);
        (void)kept.copyFileTo(kept.getSiblingFile(kept.getFileName() + ".not-restored"));
    }
    copySessionEdits(std::move(files));
    showError(utf8("Edits not restored"), notRestored.joinIntoString(", ")
        + utf8(": the engine did not start. The copy stays in ") + fileOf(recovery_->file()).getParentDirectory().getFullPathName());
}

void MainComponent::copySessionEdits(std::vector<std::filesystem::path> replaced) {
    if (!recovery_ || recoveryPending_) return;
    nextRecoveryCopyMs_ = juce::Time::getMillisecondCounterHiRes() + recoveryPeriodSeconds_ * 1'000.0;
    updateModified();
    std::vector<SessionEditCopy> edits;
    if (runtime_ && (configModified_ || calibrationModified_)) {
        const auto name = selectedPresetIndex_ >= 0
            ? presets_[static_cast<std::size_t>(selectedPresetIndex_)].config.name : config_.name;
        edits.push_back({ name, config_, runtime_->calibrationStore()->snapshot(), true });
    }
    for (const auto& [name, edit] : sessionEdits_)
        if (edits.empty() || edits.front().name != name)
            edits.push_back({ name, edit.config, edit.calibration ? edit.calibration->snapshot() : nullptr, false });
    recovery_->submit(std::move(edits), std::move(replaced));
}

MainComponent::~MainComponent() {
    stopTimer();
    log("Quit normally");
    // Quitting normally: the edits were saved, or given up when asked. An
    // offer not answered yet is made again at the next start.
    if (recovery_ && !recoveryPending_) {
        recovery_->submit({});
        recovery_->flush();
    }
    recovery_.reset();
    stopEngineScriptWatcher();
    audioWorkshopWindow_.reset();
    exhaustDesignerWindow_.reset();
    fuelWindow_.reset();
    equipmentWindow_.reset();
    offByDefaultWindow_.reset();
    passByWindow_.reset();
    dataLogViewerWindow_.reset();
    accuracySheetWindow_.reset();
    whySoundWindow_.reset();
    helpWindow_.reset();
    vehicleWindow_.reset();
    ecuTunerWindow_.reset();
    ecuTuner_.reset();
    shutdownAudio();
    if (runtime_) runtime_->stop();
}

juce::StringArray MainComponent::loadPresets() {
    juce::StringArray lines;
    std::vector<ui::TopBar::UnloadedEngine> unloaded;
    // "file: reason" -> listed in the engine menu, and a line of the report.
    const auto notLoaded = [&lines, &unloaded](const std::string& error) {
        const auto text = utf8(error);
        const auto split = text.indexOf(": ");
        unloaded.push_back({ split > 0 ? text.substring(0, split) : text,
                             split > 0 ? text.substring(split + 2) : text });
        lines.add(utf8("Not loaded: ") + text);
    };
    presets_.clear();
    auto catalogue = loadEngineCatalog(catalogRoot_);
    if (catalogue.entries.empty()) {
        // No catalogue beside the program: the built-in engines, as before.
        for (auto& config : makeBaseEnginePresets()) presets_.push_back({ std::move(config), std::nullopt, {} });
    } else {
        for (auto& entry : catalogue.entries)
            presets_.push_back({ std::move(entry.config), std::nullopt, {} });
        // A catalogue file that fails used to vanish from the menu silently.
        for (const auto& error : catalogue.errors)
            if (error.find(" voicing: ") == std::string::npos) notLoaded(error);
            else lines.add(utf8(error));
    }
    for (const auto& warning : catalogue.warnings) lines.add(utf8("Corrected: ") + utf8(warning));
    auto saved = loadSavedEngines(pathOf(savedEnginesFolder()), catalogRoot_);
    for (const auto& error : saved.errors)
        if (error.find(" voicing: ") == std::string::npos) notLoaded(error);
        else lines.add(utf8(error));
    for (const auto& warning : saved.warnings) lines.add(utf8("Corrected: ") + utf8(warning));
    // Loaded, but without settings this version does not read (a newer
    // EngineLab's): said, and a save writes them back.
    for (const auto& line : saved.unreadKeys) lines.add(utf8("Not read: ") + utf8(line));
    for (auto& engine : saved.engines) {
        // The menu tells engines apart by name.
        if (presetIndexOf(engine.config.name) >= 0) {
            notLoaded(fileOf(engine.file).getFileName().toStdString() + ": another engine is already named \""
                      + engine.config.name + "\"; rename it in the file");
            continue;
        }
        presets_.push_back({ std::move(engine.config), std::move(engine.calibration), std::move(engine.file) });
    }
    topBar_.setUnloadedEngines(std::move(unloaded));
    return lines;
}

void MainComponent::refreshEngineChoices() {
    std::vector<ui::TopBar::EngineChoice> choices;
    choices.reserve(presets_.size());
    for (const auto& preset : presets_)
        choices.push_back({ utf8(preset.config.name), !preset.file.empty(),
                            sessionEdits_.contains(preset.config.name) });
    topBar_.setEngineChoices(std::move(choices));
}

int MainComponent::presetIndexOf(const std::string& name) const noexcept {
    const auto preset = std::find_if(presets_.begin(), presets_.end(),
        [&name](const Preset& candidate) { return candidate.config.name == name; });
    return preset != presets_.end() ? static_cast<int>(std::distance(presets_.begin(), preset)) : -1;
}

std::string MainComponent::freeEngineName(const std::string& wanted) const {
    auto name = wanted;
    for (int suffix = 2; presetIndexOf(name) >= 0 || name == config_.name; ++suffix)
        name = wanted + " " + std::to_string(suffix);
    return name;
}

std::vector<std::string> MainComponent::catalogueNames() const {
    std::vector<std::string> names;
    for (const auto& preset : presets_)
        if (preset.file.empty()) names.push_back(preset.config.name);
    return names;
}

std::shared_ptr<calibration::CalibrationStore> MainComponent::storeFor(const Preset& preset) {
    if (!preset.calibration) return {};
    auto store = std::make_shared<calibration::CalibrationStore>();
    const auto published = store->publish(*preset.calibration, { 0, "saved-engine" });
    if (published.published) return store;
    showError(utf8("Saved ECU tables rejected"),
              issuesText(published.issues) + utf8("\n\nThe engine runs on the tables its configuration implies."));
    return {};
}

void MainComponent::setBaseline(const EngineConfig& config,
                                const std::optional<calibration::CalibrationDraft>& tables) {
    auto canonical = config;
    normaliseEngineConfig(canonical);
    baseline_ = EngineBaseline(canonical, tables ? *tables : calibration::makeDefaultEcuCalibration(canonical));
    configChanged_ = true;
    seenCalibration_.reset();
    equipmentSyncAttemptedRevision_.reset();
    updateModified();
}

void MainComponent::updateModified() {
    if (!runtime_) return;
    if (configChanged_) {
        configModified_ = baseline_.configDiffers(config_);
        configChanged_ = false;
    }
    // Only the ECU window publishes tables: compare them when it has.
    if (auto snapshot = runtime_->calibrationStore()->snapshot(); snapshot != seenCalibration_) {
        calibrationModified_ = baseline_.calibrationDiffers(*snapshot);
        seenCalibration_ = std::move(snapshot);
    }
    topBar_.setModified(configModified_ || calibrationModified_);
}

std::optional<std::pair<std::string, MainComponent::SessionEdit>> MainComponent::unsavedEdit() const {
    if (!runtime_ || selectedPresetIndex_ < 0) return std::nullopt;
    const auto store = runtime_->calibrationStore();
    if (!baseline_.configDiffers(config_) && !baseline_.calibrationDiffers(*store->snapshot())) return std::nullopt;
    return std::pair { presets_[static_cast<std::size_t>(selectedPresetIndex_)].config.name,
                       SessionEdit { config_, store } };
}

bool MainComponent::switchEngine(const EngineConfig& config, std::shared_ptr<calibration::CalibrationStore> store,
                                 const std::optional<calibration::CalibrationDraft>& loadedTables) {
    auto kept = unsavedEdit();
    // Every engine starts without backfires: only the Audio workshop turns
    // them on, for the engine running.
    auto entering = config;
    disableBackfires(entering);
    if (!applyConfig(entering, false, false, std::move(store))) return false;
    resetAbVersions();
    if (kept && kept->first != config_.name) sessionEdits_.insert_or_assign(kept->first, std::move(kept->second));
    if (selectedPresetIndex_ >= 0) {
        // The edits now run; they are kept again when another engine is chosen.
        const auto& preset = presets_[static_cast<std::size_t>(selectedPresetIndex_)];
        sessionEdits_.erase(preset.config.name);
        setBaseline(preset.config, preset.calibration);
    } else {
        setBaseline(config_, loadedTables);
    }
    refreshEngineChoices();
    return true;
}

void MainComponent::selectEngine(int presetIndex) {
    if (presetIndex < 0 || presetIndex >= static_cast<int>(presets_.size())) return;
    // Choosing the running engine again keeps it as it is; Return reloads it.
    if (presetIndex == selectedPresetIndex_ && runtime_) return;
    const auto& preset = presets_[static_cast<std::size_t>(presetIndex)];
    if (const auto edit = sessionEdits_.find(preset.config.name); edit != sessionEdits_.end()) {
        const auto restored = edit->second;
        (void)switchEngine(restored.config, restored.calibration, std::nullopt);
        return;
    }
    const auto loaded = preset;
    (void)switchEngine(loaded.config, storeFor(loaded), loaded.calibration);
}

bool MainComponent::applyConfig(const EngineConfig& newConfig, bool preserveScriptWatcher,
                                bool preserveCalibration,
                                std::shared_ptr<calibration::CalibrationStore> calibration) {
    if (runtime_ && runtime_->dynoRunning()) {
        showError(utf8("Change rejected"),
            utf8("Stop the dyno before replacing the engine configuration."));
        return false;
    }
    std::unique_ptr<EngineRuntime> replacement;
    EngineConfig canonicalConfig = newConfig;
    auto retainedCalibration = preserveCalibration && runtime_
        ? runtime_->calibrationStore() : std::move(calibration);
    try {
        normaliseEngineConfig(canonicalConfig);
        setIncidentEngine(utf8(canonicalConfig.name));
        if (const auto error = validateEngineConfig(canonicalConfig))
            throw std::invalid_argument(*error);
        EngineSimulatorOptions options;
        options.exhaustTargetCellLengthM = exhaustCellLengthFor(viewport_, canonicalConfig);
        const auto built = juce::Time::getMillisecondCounterHiRes();
        replacement = std::make_unique<EngineRuntime>(
            canonicalConfig, retainedCalibration, options, dynoArchive_);
        lastLoadRuntimeMs_ = juce::Time::getMillisecondCounterHiRes() - built;
    } catch (const std::exception& error) {
        showError(utf8("Invalid engine configuration"), juce::String::fromUTF8(error.what()));
        return false;
    }
    if (!preserveScriptWatcher) stopEngineScriptWatcher();
    // The ECU tuner edits one store: another store, another tuner.
    const auto anotherStore = !runtime_ || retainedCalibration != runtime_->calibrationStore();
    shutdownAudio();
    if (runtime_) runtime_->stop();
    collectFinishedRuns();
    audio_.reset(); runtime_.reset();
    config_ = std::move(canonicalConfig);
    simulationFailureSaid_ = false;
    log("Engine: " + utf8(config_.name));
    const auto diesel = config_.fuel == FuelType::diesel;
    controls_.afrTrim.slider.setRange(diesel ? 0.0 : -3.0, diesel ? 15.0 : 3.0, 0.1);
    if (!preserveCalibration)
        controls_.afrTrim.slider.setValue(0.0, juce::dontSendNotification);
    controls_.setDiesel(diesel);
    // The new runtime starts with the engine brake off.
    controls_.setEngineBrake(config_.engineBrake.fitted && config_.cycle == EngineCycle::fourStroke
        ? config_.engineBrake.stageCount : 0U, static_cast<std::uint32_t>(config_.cylinders.size()));
    // ... and its exhaust valve on automatic.
    controls_.setExhaustValveFitted(exhaustValveFitted(config_));
    controls_.setExhaustValveMode(ExhaustValveMode::automatic);
    // ... and its nitrous kit, if any, disarmed.
    controls_.setNitrousFitted(config_.nitrous.fitted);
    controls_.setNitrousArmed(false);
    adoptAudioVoicing(config_.audioVoicing);
    voicingRevision_ = audioVoicingRevision(catalogRoot_);
    if (exhaustDesignerWindow_) exhaustDesignerWindow_->setConfig(config_);
    if (ecuTuner_ && !anotherStore)
        ecuTuner_->setFuel(config_.fuelProperties.name, config_.fuelProperties.stoichiometricAirFuelRatio,
                           config_.fuel == FuelType::diesel);
    renderSnapshotBuilder_ = std::make_unique<RenderSnapshotBuilder>(config_);
    renderSnapshotInterpolator_.reset();
    model_.renderSnapshot = {};
    runtime_ = std::move(replacement);
    audio_ = std::make_unique<RealtimeEngineAudio>(runtime_->audioEvents(), runtime_->audioState(),
        &runtime_->cylinderPressureSamples(), &runtime_->exhaustGraph(),
        &runtime_->engineConfig(), &runtime_->exhaustAcousticSamples());
    // A 96 or 192 kHz device would otherwise cost two or four times the
    // synthesis of the 48 kHz the engines are voiced at.
    audio_->setReferenceSynthesisRate(RealtimeEngineAudio::voicedSampleRateHz);
    model_.telemetry.clear();
    runtime_->setThrottle(controls_.throttle.getValue() / 100.0);
    // No external load: the dyno and the vehicle load the engine.
    runtime_->setLoad(0.0);
    runtime_->setAirFuelRatioTrim(controls_.afrTrim.slider.getValue());
    runtime_->setIgnitionTrimDegrees(controls_.sparkTrim.slider.getValue());
    runtime_->setIgnitionEnabled(controls_.ignition.getToggleState());
    runtime_->applyAudioVoicing(currentAudioMix());
    runtime_->setExhaustPreset(static_cast<AudioExhaustPreset>(exhaustPresetIndex_));
    updateAudioControlAvailability();
    configureImpulseResponse();
    applyListeningRoom(true);
    if (audioWorkshopWindow_) {
        audioWorkshopWindow_->setEngine(
            config_, catalogRoot_, physicalExhaustTopology_,
            physicalIntakeTopology_, impulseResponseAvailable_);
        audioWorkshopWindow_->setMix(currentAudioMix());
    }
    runtime_->start();
    setAudioChannels(0, 2);
    // Like the old selector's setText(), an engine whose name matches a preset
    // counts as that preset: Enter then reloads it from the catalogue.
    selectedPresetIndex_ = presetIndexOf(config_.name);
    topBar_.setEngine(config_, selectedPresetIndex_);
    const auto handed = juce::Time::getMillisecondCounterHiRes();
    // An edit keeps the view it was made in.
    if (preserveCalibration) viewport_.setEditedEngine(config_);
    else viewport_.setEngine(config_);
    viewport_.refresh();
    lastLoadViewMs_ = juce::Time::getMillisecondCounterHiRes() - handed;
    configChanged_ = true;
    if (anotherStore) replaceEcuTuner();
    return true;
}

void MainComponent::stepEngineBrake() {
    if (!runtime_) return;
    const auto stage = controls_.nextEngineBrakeStage();
    runtime_->setEngineBrakeStage(stage);
    controls_.setEngineBrakeStage(stage);
}

void MainComponent::setExhaustValveMode(ExhaustValveMode mode) {
    if (!runtime_) return;
    runtime_->setExhaustValveMode(mode);
    controls_.setExhaustValveMode(mode);
    if (equipmentWindow_) equipmentWindow_->setValveMode(mode);
}

void MainComponent::setNitrousArmed(bool armed) {
    if (!runtime_) return;
    armed = armed && config_.nitrous.fitted;
    runtime_->setNitrousArmed(armed);
    controls_.setNitrousArmed(armed);
}

bool MainComponent::applyNitrousEdit(const NitrousConfig& kit) {
    auto edited = config_;
    edited.nitrous = kit;
    if (!applySettingsEdit(edited)) return false;
    controls_.setNitrousFitted(config_.nitrous.fitted);
    if (!config_.nitrous.fitted) setNitrousArmed(false);
    return true;
}

void MainComponent::toggleDatalog() {
    if (dataLogger_.recording()) {
        dataLogger_.stop();
        datalogTooltip_ = utf8("Datalogger: last log ") + fileOf(dataLogger_.file()).getFullPathName()
            + " (" + juce::String(static_cast<juce::int64>(dataLogger_.rows())) + " rows). Key 9 starts another.";
        if (dataLogViewerWindow_) dataLogViewerWindow_->viewer().setLastLog(fileOf(dataLogger_.file()));
        return;
    }
    auto name = juce::File::createLegalFileName(utf8(config_.name)).replaceCharacter(' ', '-');
    const auto file = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("EngineLab logs")
        .getChildFile(name + "-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + ".csv")
        // A second log in the same second wrote over the first (audit DR-09).
        .getNonexistentSibling(false);
    if (!dataLogger_.start(pathOf(file))) {
        showError(utf8("Datalogger"), utf8("Cannot write ") + file.getFullPathName());
        return;
    }
    datalogTooltip_ = utf8("Recording to ") + file.getFullPathName() + utf8(" (key 9 stops)");
}

void MainComponent::showDataLogViewer() {
    // Read-only and on its own thread: it never reaches the runtime.
    if (!dataLogViewerWindow_) dataLogViewerWindow_ = std::make_unique<ui::DataLogViewerWindow>();
    const auto last = dataLogger_.file().empty() ? juce::File() : fileOf(dataLogger_.file());
    dataLogViewerWindow_->viewer().setLastLog(dataLogger_.recording() ? juce::File() : last);
    dataLogViewerWindow_->setVisible(true);
    dataLogViewerWindow_->toFront(true);
}

bool MainComponent::applyEngineEdit(const EngineConfig& requested) {
    // The view, the designers and the A/B versions hold copies made before
    // the Audio workshop's last change: none of them switches backfires.
    auto edited = requested;
    keepBackfires(config_, edited);
    // Nor do they rename it: a copy made before "Save as" carried the old
    // name back, the engine became the one it was saved from, and the next
    // Save wrote over that one (owner report 2026-10-30).
    edited.name = config_.name;
    constexpr double seaLevelPressureKpa = 101.325;
    const auto boostStepKpa = (edited.forcedInduction.wastegatePressureRatio
        - config_.forcedInduction.wastegatePressureRatio) * seaLevelPressureKpa;
    const auto applied = applyEngineEditGroups(edited);
    if (applied && boostStepKpa != 0.0 && runtime_)
        (void)calibration::shiftBoostTargetTable(*runtime_->calibrationStore(), boostStepKpa);
    return applied;
}

bool MainComponent::applyEngineEditGroups(const EngineConfig& edited) {
    auto scope = engineEditScope(config_, edited);
    if (!scope.any()) return true;
    if (scope.other || !runtime_ || !audio_ || runtime_->dynoRunning())
        return applyConfig(edited, false, true);
    // Each step either takes its group live or restarts with the whole edit;
    // what is left is measured again after it.
    if (scope.settings && !applySettingsEdit(edited)) return false;
    scope = engineEditScope(config_, edited);
    if (scope.intake && !applyIntakeEdit(edited)) return false;
    scope = engineEditScope(config_, edited);
    if (scope.exhaust && !applyExhaustEdit(edited)) return false;
    scope = engineEditScope(config_, edited);
    if (scope.camshafts && !applyCamshaftEdit(edited)) return false;
    scope = engineEditScope(config_, edited);
    if (scope.cylinders) return applyCylinderResize(edited);
    return true;
}

void MainComponent::switchAbVersion() {
    if (!runtime_ || runtime_->dynoRunning()) return;
    abVersions_[abActive_] = AbVersion { config_, runtime_->calibrationStore()->snapshot() };
    const auto next = 1U - abActive_;
    if (!abVersions_[next]) abVersions_[next] = abVersions_[abActive_];
    const auto target = *abVersions_[next];
    if (!applyEngineEdit(target.config)) return;
    // A restart keeps the store, so its tables are the running version's.
    const auto store = runtime_->calibrationStore();
    if (store->snapshot() != target.tables) {
        const auto published = store->publish(calibration::makeDraft(*target.tables), { std::nullopt, "ab-switch" });
        if (!published.published)
            showError(utf8("ECU tables of version ") + (next == 0 ? "A" : "B") + " rejected",
                      issuesText(published.issues) + utf8("\n\nThe engine keeps the tables it was running."));
    }
    abActive_ = next;
}

void MainComponent::resetAbVersions() {
    abVersions_ = {};
    abActive_ = 0;
}

bool MainComponent::applyCamshaftEdit(const EngineConfig& edited) {
    if (!runtime_ || runtime_->dynoRunning() || !runtime_->applyLiveCamshafts(edited))
        return applyConfig(edited, false, true);
    const auto& running = runtime_->engineConfig();
    config_.camshafts = running.camshafts;
    for (std::size_t index = 0; index < config_.banks.size() && index < running.banks.size(); ++index)
        config_.banks[index].camshafts = running.banks[index].camshafts;
    viewport_.updateEngine(config_);
    configChanged_ = true;
    return true;
}

bool MainComponent::applySettingsEdit(const EngineConfig& edited) {
    if (!runtime_ || !audio_ || runtime_->dynoRunning() || !runtime_->applyLiveSettings(edited))
        return applyConfig(edited, false, true);
    const auto& running = runtime_->engineConfig();
    config_.injection = running.injection;
    config_.forcedInduction = running.forcedInduction;
    config_.ignition = running.ignition;
    config_.exhaustAfterfire = running.exhaustAfterfire;
    config_.crankshafts = running.crankshafts;
    config_.rotatingInertiaKgM2 = running.rotatingInertiaKgM2;
    config_.starterFreeSpeedRpm = running.starterFreeSpeedRpm;
    config_.ambientPressureKpa = running.ambientPressureKpa;
    config_.ambientTemperatureC = running.ambientTemperatureC;
    config_.transmission = running.transmission;
    config_.vehicle = running.vehicle;
    config_.thermal = running.thermal;
    config_.octaneRating = running.octaneRating;
    config_.nitrous = running.nitrous;
    // The simulation has the new settings: a sound that cannot follow them
    // needs the restart after all.
    if (!audio_->replaceForcedInduction(config_.forcedInduction))
        return applyConfig(config_, false, true);
    viewport_.updateEngine(config_);
    configChanged_ = true;
    return true;
}

bool MainComponent::applyIntakeEdit(const EngineConfig& edited) {
    if (!runtime_ || !audio_ || runtime_->dynoRunning() || !runtime_->applyLiveIntake(edited))
        return applyConfig(edited, false, true);
    const auto& running = runtime_->engineConfig();
    config_.intake = running.intake;
    config_.intakePaths = running.intakePaths;
    config_.plenumVolumeLitres = running.plenumVolumeLitres;
    config_.throttleDiameterMm = running.throttleDiameterMm;
    config_.throttleClosingTimeConstantS = running.throttleClosingTimeConstantS;
    config_.throttleOpeningTimeConstantS = running.throttleOpeningTimeConstantS;
    for (std::size_t index = 0; index < config_.cylinders.size() && index < running.cylinders.size(); ++index) {
        config_.cylinders[index].intakeRunnerLengthMm = running.cylinders[index].intakeRunnerLengthMm;
        config_.cylinders[index].intakeRunnerDiameterMm = running.cylinders[index].intakeRunnerDiameterMm;
    }
    // The simulation has the new intake: a sound that cannot follow it needs
    // the restart after all.
    if (!audio_->replaceIntake(config_)) return applyConfig(config_, false, true);
    viewport_.updateEngine(config_);
    configChanged_ = true;
    return true;
}

bool MainComponent::applyExhaustEdit(const EngineConfig& requested) {
    // The designer holds a copy made when it opened: after a "Save as" its
    // name was the old engine's, the restart fallback below made the engine
    // that one again and the next Save wrote over it (audit APP-01). Same
    // rule as applyEngineEdit.
    auto edited = requested;
    keepBackfires(config_, edited);
    edited.name = config_.name;
    if (!runtime_ || !audio_ || runtime_->dynoRunning() || !runtime_->applyLiveExhaust(edited))
        return applyConfig(edited, false, true);
    // The simulation thread swaps the runtime's own graph: the audio gets one
    // built here from the same configuration.
    config_.exhaust = runtime_->engineConfig().exhaust;
    config_.exhaustPaths = runtime_->engineConfig().exhaustPaths;
    config_.exhaustValve = runtime_->engineConfig().exhaustValve;
    config_.solver.exhaustOutletRefinementMm = runtime_->engineConfig().solver.exhaustOutletRefinementMm;
    // A valve fitted or removed live shows or hides its switch; the mode the
    // runtime holds carries on.
    controls_.setExhaustValveFitted(exhaustValveFitted(config_));
    try {
        if (!audio_->replaceExhaustGraph(ExhaustGraph::makeForEngine(config_)) && physicalExhaustTopology_)
            return applyConfig(config_, false, true);
    } catch (const std::exception&) {
        return applyConfig(config_, false, true);
    }
    if (exhaustDesignerWindow_) exhaustDesignerWindow_->setConfig(config_);
    viewport_.updateEngine(config_);
    configChanged_ = true;
    return true;
}

bool MainComponent::applyCylinderResize(const EngineConfig& edited) {
    if (!runtime_ || runtime_->dynoRunning() || !runtime_->applyLiveCylinderResize(edited))
        return applyConfig(edited, false, true);
    // The simulation thread takes the size at each throw's next TDC.
    config_.cylinders = runtime_->engineConfig().cylinders;
    config_.crankJournals = runtime_->engineConfig().crankJournals;
    renderSnapshotBuilder_ = std::make_unique<RenderSnapshotBuilder>(config_);
    renderSnapshotInterpolator_.reset();
    if (exhaustDesignerWindow_) exhaustDesignerWindow_->setConfig(config_);
    topBar_.setEngine(config_, selectedPresetIndex_);
    viewport_.updateEngine(config_);
    configChanged_ = true;
    return true;
}

void MainComponent::applyExhaustResolution() {
    if (!runtime_) return;
    const auto cellLengthM = exhaustCellLengthFor(viewport_, config_).value_or(
        EngineSimulator::productionExhaustCellLengthM(config_));
    if (runtime_->dynoRunning() || !runtime_->applyLiveExhaust(config_, cellLengthM))
        (void) applyConfig(config_, false, true);
}

void MainComponent::updateAudioControlAvailability() {
    physicalExhaustTopology_ = audio_ != nullptr
        && audio_->compiledExhaustTopologyActive();
    physicalIntakeTopology_ = audio_ != nullptr
        && audio_->compiledIntakeTopologyActive();
    structuralRadiationActive_ = audio_ != nullptr
        && audio_->structuralRadiationActive();
    forcedInductionAcousticsActive_ = audio_ != nullptr
        && audio_->forcedInductionAcousticsActive();
    refreshAudioView();
    side_.audio.syncExhaustPreset();
}

void MainComponent::refreshAudioView() {
    auto& view = model_.audio;
    view.mix = currentAudioMix();
    view.exhaustPresetIndex = exhaustPresetIndex_;
    view.physicalExhaustTopology = physicalExhaustTopology_;
    view.physicalIntakeTopology = physicalIntakeTopology_;
    view.structuralRadiationActive = structuralRadiationActive_;
    view.forcedInductionAcousticsActive = forcedInductionAcousticsActive_;
    view.impulseResponseAvailable = impulseResponseAvailable_;
    view.impulseResponseLoadError = impulseResponseLoadError_;
    view.impulseResponseStatus = impulseResponseStatus_;
}

void MainComponent::refreshRuntimeHealth() {
    auto& health = model_.health;
    health.available = runtime_ != nullptr;
    if (runtime_) {
        health.realtimeFactor = runtime_->realtimeFactor();
        health.timeScale = runtime_->timeScale();
        health.paused = runtime_->paused();
        health.droppedFirings = runtime_->droppedEventCount();
        health.droppedPressureSamples = runtime_->droppedPressureSampleCount();
        health.droppedExhaustAcousticSamples = runtime_->droppedExhaustAcousticSampleCount();
        health.droppedDynoCycles = runtime_->droppedBrakeCycleSampleCount();
        health.timingOverruns = runtime_->timingOverrunCount();
        health.loadProtectionActive = runtime_->realtimeLoadProtectionActive();
        health.loadProtectionActivations = runtime_->realtimeLoadProtectionActivationCount();
        health.physicsCpuSets = runtime_->physicsThreadCpuSets();
        health.physicsThrottlingOptOut = runtime_->physicsThreadThrottlingOptOut();
        health.logicalProcessors = platform::usableProcessorCount();
    }
    health.audioAvailable = audio_ != nullptr;
    if (audio_) {
        health.audioSynthesisSampleRate = audio_->synthesisSampleRate();
        health.audioDeviceSampleRate = health.audioSynthesisSampleRate * audio_->upsamplingFactor();
        health.audioCallbackLoad = deviceManager.getCpuUsage();
        health.droppedReactionEvents = audio_->droppedReactionEventCount();
        health.reactionPressureLimitedSamples = audio_->reactionPressureLimitedSampleCount();
        health.lateAudioEvents = audio_->lateEventCount();
        health.droppedPendingAudioEvents = audio_->droppedPendingEventCount();
        health.minimumLevelGain = audio_->minObservedLevelGain();
        health.levelLimitedSamples = audio_->levelLimitedSampleCount();
        health.saturationProcessedSamples = audio_->saturationProcessedSampleCount();
        health.softLimitedSamples = audio_->softLimitedSampleCount();
        health.hardClampedSamples = audio_->hardClampedSampleCount();
        health.maximumPostLimiterMagnitude = audio_->maximumPostLimiterSampleMagnitude();
    }
}

void MainComponent::refreshKeyCaps() {
    controls_.setKeyCaps(actionMap_);
    side_.audio.setKeyCaps(actionMap_);
    startHint_.setLines(ui::startHintLines(actionMap_));
}

void MainComponent::configureImpulseResponse() {
    if (!audio_) return;
    constexpr juce::int64 maximumIrSamples = 262'144;
    impulseResponseLoadError_ = false;
    impulseResponseStatus_ = "IR free field";
    juce::StringArray errors;
    std::size_t authoredCount = 0;
    std::size_t loadedCount = 0;

    const auto catalogRootFile = fileOf(catalogRoot_);
    const auto configuredPaths = config_.exhaustPaths.size();
    // The physical renderer already owns pipe propagation and radiation. An IR
    // is therefore a measured downstream environment/system response, never a
    // preset or geometry-shaped substitute for missing gas physics. Load only
    // paths explicitly authored by the user; absence means true free field.
    for (std::size_t pathIndex = 0; pathIndex < configuredPaths; ++pathIndex) {
        const auto& path = config_.exhaustPaths[pathIndex];
        if (path.impulseResponsePath.empty()) continue;
        ++authoredCount;
        const auto configuredPath = juce::String::fromUTF8(
            path.impulseResponsePath.c_str());
        const auto file = juce::File::isAbsolutePath(configuredPath)
            ? juce::File(configuredPath)
            : catalogRootFile.getChildFile(configuredPath);
        auto decoded = loadImpulseResponseFile(file, maximumIrSamples);
        if (decoded.ok()) {
            audio_->setImpulseResponse(
                std::move(decoded.samples), decoded.sampleRateHz, pathIndex);
            ++loadedCount;
        } else {
            juce::String reason;
            switch (decoded.error) {
                case ImpulseResponseLoadError::missingFile:
                    reason = utf8("file not found");
                    break;
                case ImpulseResponseLoadError::unsupportedOrCorrupt:
                    reason = utf8("unreadable format or corrupt file");
                    break;
                case ImpulseResponseLoadError::invalidMetadata:
                    reason = utf8("invalid audio metadata");
                    break;
                case ImpulseResponseLoadError::empty:
                    reason = utf8("empty impulse response");
                    break;
                case ImpulseResponseLoadError::readFailure:
                    reason = utf8("audio read failed");
                    break;
                case ImpulseResponseLoadError::none:
                    reason = utf8("unspecified load failure");
                    break;
            }
            errors.add("Path " + juce::String(static_cast<int>(pathIndex + 1))
                + ": " + reason + ": " + file.getFullPathName());
        }
    }

    if (authoredCount != 0) {
        impulseResponseStatus_ = "IR " + juce::String(static_cast<int>(loadedCount))
            + "/" + juce::String(static_cast<int>(authoredCount)) + utf8(" loaded");
    }
    if (!errors.isEmpty()) {
        impulseResponseLoadError_ = true;
        impulseResponseStatus_ += utf8("  ·  load error");
        showError(utf8("Impulse response not loaded"),
            errors.joinIntoString("\n")
                + utf8("\n\nThe path stays in free field; no hidden fallback was applied."));
    }
    impulseResponseAvailable_ = loadedCount != 0;
    if (audioWorkshopWindow_) {
        audioWorkshopWindow_->setEngine(
            config_, catalogRoot_, physicalExhaustTopology_,
            physicalIntakeTopology_, impulseResponseAvailable_);
    }
    refreshAudioView();
}

void MainComponent::showError(const juce::String& title, const juce::String& message) {
    log("Message: " + title + ": " + message);
    if (startup_) return; // a test has nobody to answer it
    ui::showMessage(this, juce::MessageBoxIconType::WarningIcon, title, message);
}

void MainComponent::showConfigEditor() {
    const auto encoded = jsonSerializer_.encode(config_);
    showConfigEditor(juce::String::fromUTF8(encoded.data(), static_cast<int>(encoded.size())));
}

void MainComponent::showConfigEditor(const juce::String& initialText) {
    if (configEditor_) return;
    configEditor_ = std::make_unique<juce::AlertWindow>(utf8("JSON engine editor"),
        utf8("Exhaust, intake, bore and stroke, injector and turbo edits are taken by the running engine; any other edit restarts it. ECU tables are edited live from the ECU window."),
        juce::MessageBoxIconType::NoIcon);
    configEditor_->addTextEditor("json", initialText, {}, false);
    if (auto* editor = configEditor_->getTextEditor("json")) {
        editor->setMultiLine(true, true);
        editor->setReturnKeyStartsNewLine(true);
        editor->setSize(720, 470);
        editor->setFont(juce::FontOptions(14.0F));
    }
    configEditor_->addButton(utf8("Apply"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    configEditor_->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    ui::placeInWindow(*configEditor_, *this);
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    configEditor_->enterModalState(true, juce::ModalCallbackFunction::create([safe](int result) {
        if (!safe) return;
        juce::String retryText;
        if (result == 1 && safe->configEditor_) {
            if (const auto* editor = safe->configEditor_->getTextEditor("json")) {
                retryText = editor->getText();
                const auto utf8Text = retryText.toRawUTF8();
                auto decoded = safe->jsonSerializer_.decode(utf8Text);
                if (decoded) {
                    (void)restoreAudioVoicing(*decoded.config, safe->catalogRoot_);
                    safe->applyEngineEdit(*decoded.config);
                    // A misspelt key would otherwise be dropped in silence.
                    if (!decoded.unknownKeys.empty())
                        safe->showError(utf8("Keys not read"),
                            utf8(unknownEngineKeysNotice(decoded.writtenBy, decoded.unknownKeys)));
                }
                else safe->showError(utf8("Invalid JSON"), juce::String::fromUTF8(decoded.error.c_str()));
            }
        }
        safe->configEditor_.reset();
        if (result == 1 && retryText.isNotEmpty()) {
            const auto decoded = safe->jsonSerializer_.decode(retryText.toRawUTF8());
            if (!decoded) juce::MessageManager::callAsync([safe, retryText] {
                if (safe) safe->showConfigEditor(retryText);
            });
        }
    }), false);
}

void MainComponent::showKeyBindingsEditor() {
    if (keyBindingsEditor_) return;
    keyBindingsEditor_ = std::make_unique<juce::AlertWindow>(utf8("Key bindings"),
        utf8("Edit the JUCE key descriptions. Duplicates and invalid keys are rejected."),
        juce::MessageBoxIconType::NoIcon);
    keyBindingsEditor_->addTextEditor("bindings", actionMap_.toJson(), {}, false);
    if (auto* editor = keyBindingsEditor_->getTextEditor("bindings")) {
        editor->setMultiLine(true);
        editor->setReturnKeyStartsNewLine(true);
        editor->setSize(620, 520);
    }
    keyBindingsEditor_->addButton("Apply", 1, juce::KeyPress(juce::KeyPress::returnKey,
        juce::ModifierKeys::ctrlModifier, 0));
    keyBindingsEditor_->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    ui::placeInWindow(*keyBindingsEditor_, *this);
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    keyBindingsEditor_->enterModalState(true, juce::ModalCallbackFunction::create([safe](int result) {
        if (!safe) return;
        if (result == 1 && safe->keyBindingsEditor_) {
            juce::String error;
            if (const auto* editor = safe->keyBindingsEditor_->getTextEditor("bindings");
                !safe->actionMap_.fromJson(editor->getText(), error)) {
                safe->showError("Invalid key bindings", error);
            } else {
                safe->actionMap_.save();
                safe->refreshKeyCaps();
            }
        }
        safe->keyBindingsEditor_.reset();
        safe->grabKeyboardFocus();
    }), true);
}

void MainComponent::showEcuTuner() {
    if (!runtime_) return;
    setMainLayout(ui::MainLayout::engine);
    auto& tuner = ecuTuner();
    tuner.setDocked(false);
    if (!ecuTunerWindow_) ecuTunerWindow_ = std::make_unique<EcuTunerWindow>();
    ecuTunerWindow_->show(tuner);
}

void MainComponent::lockEcuTuner() {
    // A sweep is measured on one set of tables; a held speed takes edits, but
    // not other cams.
    const auto running = runtime_->dynoRunning();
    ecuTuner_->setSessionLocked(running && !ui::dynoTakesEdits(model_.state, runtime_->dynoHoldEnabled()));
    ecuTuner_->setVtecFittable(config_.cycle != EngineCycle::twoStroke && !running);
}

EcuTunerComponent& MainComponent::ecuTuner() {
    if (!ecuTuner_) {
        ecuTuner_ = std::make_unique<EcuTunerComponent>(runtime_->calibrationStore());
        // Tables saved before a setting existed load with its default for
        // the engine running, as a saved engine's do.
        ecuTuner_->setTableCompletion([this](calibration::CalibrationDraft& draft) {
            calibration::addMissingDefaultSettings(draft, config_);
        });
        ecuTuner_->setLoadCeiling([this](const calibration::CalibrationDraft& draft) {
            return calibration::highestMapLoad(config_, draft);
        });
        ecuTuner_->explainApplied = [this](const std::string& id) {
            return explainAppliedValue(id, config_, model_.state);
        };
        ecuTuner_->describeDyno = [this]() -> EcuTunerComponent::DynoLine {
            if (!runtime_ || !runtime_->dynoRunning()) return {};
            if (!ui::dynoTakesEdits(model_.state, runtime_->dynoHoldEnabled()))
                return { "To edit on the dyno, hold one speed (H) instead of a sweep", ui::colours::warn };
            const auto held = ui::heldTorqueText(model_.state, model_.units);
            return { held.line, held.direction > 0 ? ui::colours::ok
                : (held.direction < 0 ? ui::colours::warn : ui::colours::text) };
        };
        ecuTuner_->onFitVtecCams = [this] { fitVtecCamsToEngine(); };
        ecuTuner_->onEngineKey = [this](const juce::KeyPress& key) { return keyPressed(key); };
        ecuTuner_->onEngineKeyState = [this](bool isKeyDown) { return keyStateChanged(isKeyDown); };
        ecuTuner_->onKeysReleased = [this] { grabKeyboardFocus(); };
        ecuTuner_->onPlacement = [this] {
            if (ecuTuner_->docked()) showEcuTuner();
            else setMainLayout(ui::MainLayout::engineAndEcu);
        };
    }
    ecuTuner_->setFuel(config_.fuelProperties.name, config_.fuelProperties.stoichiometricAirFuelRatio,
                       config_.fuel == FuelType::diesel);
    lockEcuTuner();
    return *ecuTuner_;
}

void MainComponent::replaceEcuTuner() {
    if (!ecuTuner_) return;
    const auto page = ecuTuner_->shownPageId().toStdString();
    const auto view = ecuTuner_->view();
    const auto traced = ecuTuner_->traceShown();
    const auto keepsValues = ecuTuner_->axisEditKeepsValues();
    const auto inWindow = ecuTunerWindow_ && ecuTunerWindow_->isVisible();
    const auto keyboardHere = hasKeyboardFocus(true);
    if (ecuTunerWindow_ && !ecuTuner_->docked()) ecuTunerWindow_->release();
    ecuTuner_.reset();
    if (layout_.layout == ui::MainLayout::engine && !inWindow) return;
    auto& tuner = ecuTuner();
    tuner.showPage(page);
    tuner.setView(view);
    tuner.setTraceShown(traced);
    tuner.setAxisEditKeepsValues(keepsValues);
    if (inWindow) {
        ecuTunerWindow_->show(tuner);
        return;
    }
    tuner.setDocked(true);
    addAndMakeVisible(tuner);
    resized();
    if (keyboardHere && isShowing()) grabKeyboardFocus();
}

void MainComponent::setMainLayout(ui::MainLayout layout) {
    if (!runtime_) return;
    if (layout != ui::MainLayout::engine) {
        auto& tuner = ecuTuner();
        if (!tuner.docked()) {
            if (ecuTunerWindow_) ecuTunerWindow_->release();
            tuner.setDocked(true);
        }
        addAndMakeVisible(tuner);
    } else if (ecuTuner_ && ecuTuner_->docked()) {
        ecuTuner_->releaseKeys();
        ecuTuner_->setVisible(false);
    }
    layout_.layout = layout;
    viewport_.setVisible(layout != ui::MainLayout::ecu);
    layoutDivider_.setVisible(layout == ui::MainLayout::engineAndEcu);
    status_.setLayout(layout);
    resized();
    if (!bench_) layout_.save();
}

bool MainComponent::ecuHoldsKeys() const noexcept {
    return layout_.layout != ui::MainLayout::engine && ecuTuner_ && ecuTuner_->holdsKeys();
}

bool MainComponent::held(AppAction action) const {
    return actionMap_.isDown(action)
        && !(ecuHoldsKeys() && EcuTunerComponent::mapKey(actionMap_.binding(action)));
}

void MainComponent::fitVtecCamsToEngine() {
    if (!runtime_ || runtime_->dynoRunning()) return;
    auto edited = config_;
    if (!fitVtecCams(edited)) return;
    if (applyEngineEdit(edited)) syncEquipmentTables();
}

void MainComponent::syncEquipmentTables() {
    if (!runtime_ || runtime_->dynoRunning()) return;
    const auto store = runtime_->calibrationStore();
    const auto snapshot = store->snapshot();
    if (calibration::equipmentSettingsInStep(*snapshot, config_)) return;
    // One attempt per table revision: a refused table is not retried every frame.
    if (equipmentSyncAttemptedRevision_ == snapshot->revision()) return;
    equipmentSyncAttemptedRevision_ = snapshot->revision();
    auto draft = calibration::makeDraft(*snapshot);
    if (calibration::syncEquipmentSettings(draft, config_))
        (void)store->publish(draft, { snapshot->revision(), "equipment-fitted" });
}

OfflineAudioMix MainComponent::currentAudioMix() const noexcept {
    OfflineAudioMix mix;
    mix.volume = audioVolume_;
    mix.convolution = audioConvolution_;
    mix.highFrequencyGain = highFrequencyGain_;
    mix.lowFrequencyGain = lowFrequencyGain_;
    mix.lowFrequencyNoise = lowFrequencyNoise_;
    mix.highFrequencyNoise = highFrequencyNoise_;
    mix.combustionGain = combustionGain_;
    mix.exhaustGain = exhaustGain_;
    mix.intakeGain = intakeGain_;
    mix.mechanicalGain = mechanicalGain_;
    mix.stereoWidth = stereoWidth_;
    mix.outletJetGain = outletJetGain_;
    mix.saturationDrive = saturationDrive_;
    mix.saturationPlacement = saturationPlacement_;
    mix.monitorMode = audioMonitorMode_;
    return mix;
}

void MainComponent::adoptAudioVoicing(const AudioVoicingConfig& voicing) {
    audioVolume_ = voicing.volume;
    audioConvolution_ = voicing.convolution;
    highFrequencyGain_ = voicing.highFrequencyGain;
    lowFrequencyGain_ = voicing.lowFrequencyGain;
    lowFrequencyNoise_ = voicing.lowFrequencyNoise;
    highFrequencyNoise_ = voicing.highFrequencyNoise;
    combustionGain_ = voicing.combustionGain;
    exhaustGain_ = voicing.exhaustGain;
    intakeGain_ = voicing.intakeGain;
    mechanicalGain_ = voicing.mechanicalGain;
    stereoWidth_ = voicing.stereoWidth;
    outletJetGain_ = voicing.outletJetGain;
    saturationDrive_ = voicing.saturationDrive;
    saturationPlacement_ = voicing.saturationPlacement;
    audioMonitorMode_ = voicing.monitorMode;
}

void MainComponent::applyAudioWorkshopMix(
    const OfflineAudioMix& baseMix,
    const OfflineAudioMix& effectiveMix) {
    audioVolume_ = baseMix.volume;
    audioConvolution_ = baseMix.convolution;
    highFrequencyGain_ = baseMix.highFrequencyGain;
    lowFrequencyGain_ = baseMix.lowFrequencyGain;
    lowFrequencyNoise_ = baseMix.lowFrequencyNoise;
    highFrequencyNoise_ = baseMix.highFrequencyNoise;
    combustionGain_ = baseMix.combustionGain;
    exhaustGain_ = baseMix.exhaustGain;
    intakeGain_ = baseMix.intakeGain;
    mechanicalGain_ = baseMix.mechanicalGain;
    stereoWidth_ = baseMix.stereoWidth;
    outletJetGain_ = baseMix.outletJetGain;
    saturationDrive_ = baseMix.saturationDrive;
    saturationPlacement_ = baseMix.saturationPlacement;
    audioMonitorMode_ = baseMix.monitorMode;
    if (runtime_) {
        runtime_->applyAudioVoicing(effectiveMix);
    }
    refreshAudioView();
}

void MainComponent::syncAudioWorkshopMix() {
    if (audioWorkshopWindow_)
        audioWorkshopWindow_->setMix(currentAudioMix());
}

void MainComponent::showAudioWorkshop() {
    if (!runtime_ || !audio_) return;
    if (!audioWorkshopWindow_) {
        auto safe = juce::Component::SafePointer<MainComponent>(this);
        audioWorkshopWindow_ =
            std::make_unique<AudioWorkshopWindow>(
                config_, catalogRoot_, currentAudioMix(),
                physicalExhaustTopology_,
                physicalIntakeTopology_,
                impulseResponseAvailable_,
                [safe](
                    const OfflineAudioMix& baseMix,
                    const OfflineAudioMix& effectiveMix) {
                    if (safe)
                        safe->applyAudioWorkshopMix(
                            baseMix, effectiveMix);
                },
                [safe](const AudioPhysicsSettings& settings) {
                    if (!safe) return false;
                    if (!safe->runtime_ || safe->runtime_->dynoRunning()) {
                        safe->showError(utf8("Change rejected"),
                            utf8("Stop the dyno before changing the physical calibration."));
                        return false;
                    }
                    auto editedConfig = safe->config_;
                    applyAudioPhysicsSettings(editedConfig, settings);
                    normaliseEngineConfig(editedConfig);
                    if (const auto error = validateEngineConfig(editedConfig)) {
                        safe->showError(utf8("Invalid physical calibration"),
                            juce::String::fromUTF8(error->c_str()));
                        return false;
                    }
                    AudioPhysicsCalibration calibration;
                    calibration.cycleVariationCoefficientOfVariation =
                        editedConfig.combustionCalibration
                            .cycleVariationCoefficientOfVariation;
                    calibration.cycleVariationCorrelation =
                        editedConfig.combustionCalibration
                            .cycleVariationCorrelation;
                    calibration.limiterKeepsFuel =
                        editedConfig.ignition.limiterKeepsFuel;
                    calibration.exhaustAfterfire =
                        editedConfig.exhaustAfterfire;
                    safe->config_ = std::move(editedConfig);
                    safe->runtime_->applyAudioPhysicsCalibration(calibration);
                    return true;
                },
                [safe] {
                    if (!safe) return AudioPhysicsTelemetry {};
                    return audioPhysicsTelemetryFor(
                        safe->config_, safe->model_.state);
                },
                [safe] {
                    AudioWorkshopWindow::RunningEngine running;
                    if (!safe) return running;
                    running.config = safe->config_;
                    if (safe->runtime_)
                        running.calibration = safe->runtime_->calibrationStore()->snapshot();
                    return running;
                });
    } else {
        audioWorkshopWindow_->setEngine(
            config_, catalogRoot_, physicalExhaustTopology_,
            physicalIntakeTopology_,
            impulseResponseAvailable_);
        audioWorkshopWindow_->setMix(currentAudioMix());
    }
    audioWorkshopWindow_->setVisible(true);
    audioWorkshopWindow_->toFront(true);
}

void MainComponent::showFuelWindow() {
    if (!runtime_) return;
    if (!fuelWindow_) {
        auto safe = juce::Component::SafePointer<MainComponent>(this);
        fuelWindow_ = std::make_unique<FuelWindow>(config_, fuelPresets_, [safe](const EngineConfig& edited) {
            return safe && safe->applyEngineEdit(edited);
        });
    }
    fuelWindow_->setConfig(config_);
    fuelWindow_->setLocked(runtime_->dynoRunning());
    fuelWindow_->setVisible(true);
    fuelWindow_->toFront(true);
}

void MainComponent::showEquipmentWindow() {
    if (!runtime_) return;
    if (!equipmentWindow_) {
        auto safe = juce::Component::SafePointer<MainComponent>(this);
        EquipmentWindow::Callbacks callbacks;
        callbacks.applyNitrous = [safe](const NitrousConfig& kit) { return safe && safe->applyNitrousEdit(kit); };
        callbacks.refillNitrous = [safe] { if (safe && safe->runtime_) safe->runtime_->refillNitrousBottle(); };
        callbacks.applyEngine = [safe](const EngineConfig& edited) { return safe && safe->applyEngineEdit(edited); };
        callbacks.setValveMode = [safe](ExhaustValveMode mode) { if (safe) safe->setExhaustValveMode(mode); };
        callbacks.openExhaustDesigner = [safe] { if (safe) safe->showExhaustDesigner(); };
        callbacks.fitVtecCams = [safe] { if (safe) safe->fitVtecCamsToEngine(); };
        equipmentWindow_ = std::make_unique<EquipmentWindow>(config_, runtime_->calibrationStore(),
                                                             std::move(callbacks));
    }
    equipmentWindow_->setEngine(config_, runtime_->calibrationStore());
    equipmentWindow_->setLocked(runtime_->dynoRunning());
    equipmentWindow_->setVisible(true);
    equipmentWindow_->toFront(true);
}

void MainComponent::showOffByDefaultWindow() {
    if (!offByDefaultWindow_) offByDefaultWindow_ = std::make_unique<OffByDefaultWindow>();
    offByDefaultWindow_->setVisible(true);
    offByDefaultWindow_->toFront(true);
}

void MainComponent::showAccuracySheet() {
    const auto running = utf8(config_.name);
    if (!accuracySheetWindow_)
        accuracySheetWindow_ = std::make_unique<AccuracySheetWindow>(
            loadAccuracySheet(accuracySheetFile(fileOf(catalogRoot_))), running);
    accuracySheetWindow_->setRunningEngine(running);
    accuracySheetWindow_->setVisible(true);
    accuracySheetWindow_->toFront(true);
}

void MainComponent::showPassByWindow() {
    if (!passByWindow_) {
        auto safe = juce::Component::SafePointer<MainComponent>(this);
        PassByWindow::Callbacks callbacks;
        callbacks.start = [safe](const PassByRunSettings& settings, bool record) {
            if (safe) safe->startPassByRun(settings, record);
        };
        callbacks.stop = [safe] { if (safe) safe->stopPassByRun(); };
        callbacks.setMicrophone = [safe](const PassByMicrophoneChoice& choice) {
            if (safe) safe->passByMicrophone_ = choice;
        };
        passByWindow_ = std::make_unique<PassByWindow>(config_, std::move(callbacks));
        passByMicrophone_ = passByWindow_->microphone();
    }
    passByWindow_->setEngine(config_);
    passByWindow_->setLocked(runtime_ && runtime_->dynoRunning());
    passByWindow_->setState(model_.state);
    passByWindow_->setVisible(true);
    passByWindow_->toFront(true);
}

void MainComponent::startPassByRun(const PassByRunSettings& settings, bool record) {
    if (!runtime_ || runtime_->dynoRunning()) return;
    passByRecorder_.stop();
    passByRecordingCloseAtMs_ = 0.0;
    if (record && passByWindow_) {
        auto name = juce::File::createLegalFileName(utf8(config_.name)).replaceCharacter(' ', '-');
        const auto file = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile("EngineLab recordings")
            .getChildFile(name + "-pass-by-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + ".wav")
            .getNonexistentSibling(false);
        const auto rate = outputSampleRateHz_.load(std::memory_order_relaxed);
        if (passByRecorder_.start(file, rate, 2))
            passByWindow_->setRecordingStatus(utf8("Recording to ") + file.getFullPathName());
        else
            passByWindow_->setRecordingStatus(rate > 0.0 ? utf8("Cannot write ") + file.getFullPathName()
                                                         : utf8("No audio device: nothing to record"));
    } else if (passByWindow_) {
        passByWindow_->setRecordingStatus({});
    }
    runtime_->startPassByRun(settings);
}

void MainComponent::stopPassByRun() {
    if (runtime_) runtime_->stopPassByRun();
    if (passByRecorder_.recording()) {
        passByRecorder_.stop();
        passByRecordingCloseAtMs_ = 0.0;
        if (passByWindow_)
            passByWindow_->setRecordingStatus(utf8("Stopped; saved ") + passByRecorder_.file().getFullPathName());
    }
}

void MainComponent::updatePassByRecording() {
    if (!passByRecorder_.recording() || !passByWindow_) return;
    const auto phase = static_cast<PassByPhase>(model_.state.passByPhase);
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (phase == PassByPhase::finished || phase == PassByPhase::off) {
        // The end's sound needs end / c to arrive (1.5 s from 500 m).
        if (passByRecordingCloseAtMs_ <= 0.0)
            passByRecordingCloseAtMs_ = now + 1'000.0 * (0.5 + passByWindow_->runSettings().endDistanceM / 343.0);
    } else {
        passByRecordingCloseAtMs_ = 0.0;
    }
    const auto rate = std::max(1.0, outputSampleRateHz_.load(std::memory_order_relaxed));
    const auto seconds = static_cast<double>(passByRecorder_.samples()) / rate;
    if (passByRecordingCloseAtMs_ > 0.0 && now >= passByRecordingCloseAtMs_) {
        passByRecorder_.stop();
        passByRecordingCloseAtMs_ = 0.0;
        passByWindow_->setRecordingStatus(utf8("Saved ") + ui::fixed(seconds, 1) + utf8(" s to ")
            + passByRecorder_.file().getFullPathName());
        return;
    }
    passByWindow_->setRecordingStatus(utf8("Recording ") + ui::fixed(seconds, 1) + utf8(" s to ")
        + passByRecorder_.file().getFullPathName());
}

void MainComponent::showVehicleWindow() {
    if (!vehicleWindow_) {
        vehiclePanel_.setSize(400, vehiclePanel_.preferredHeight());
        vehicleWindow_ = std::make_unique<VehicleWindow>();
        vehicleWindow_->setContentNonOwned(&vehiclePanel_, true);
        ui::centreWithinScreen(*vehicleWindow_, vehicleWindow_->getWidth(), vehicleWindow_->getHeight());
    }
    vehiclePanel_.refresh();
    vehicleWindow_->setVisible(true);
    vehicleWindow_->toFront(true);
}

void MainComponent::setEditStatus(const juce::String& status) {
    viewport_.setEditStatus(status);
    if (fuelWindow_) fuelWindow_->setStatus(status);
}

void MainComponent::showExhaustDesigner() {
    if (!runtime_) return;
    if (!exhaustDesignerWindow_) {
        auto safe = juce::Component::SafePointer<MainComponent>(this);
        exhaustDesignerWindow_ = std::make_unique<ExhaustDesignerWindow>(config_,
            [safe](const EngineConfig& editedConfig) {
                if (!safe) return false;
                // applyConfig intentionally keeps the designer alive. Its content
                // invokes this callback synchronously and resumes afterwards.
                return safe->applyExhaustEdit(editedConfig);
            });
    }
    exhaustDesignerWindow_->setVisible(true);
    exhaustDesignerWindow_->toFront(true);
}

void MainComponent::showMoreMenu() {
    // Ctrl+M: the first menu; the arrows then walk to the others, so the
    // keyboard reaches every command (audits UA-07, APP-09).
    topBar_.openMenu(ui::TopMenu::design);
}

ui::MenuState MainComponent::menuState() const {
    ui::MenuState state;
    state.engineLoaded = runtime_ != nullptr;
    state.dynoRunning = runtime_ != nullptr && runtime_->dynoRunning();
    state.savedEngine = selectedPresetIndex_ >= 0
        && !presets_[static_cast<std::size_t>(selectedPresetIndex_)].file.empty();
    state.datalogRecording = dataLogger_.recording();
    state.abOnB = abActive_ == 1;
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>()) state.fullScreen = window->isFullScreen();
    state.layout = layout_.layout;
    state.layoutKey = actionMap_.shortcut(AppAction::ecuLayout);
    state.datalogKey = actionMap_.shortcut(AppAction::datalog);
    state.abKey = actionMap_.shortcut(AppAction::abSwitch);
    state.dynoKey = actionMap_.shortcut(AppAction::dyno);
    state.fullScreenKey = actionMap_.shortcut(AppAction::fullscreen);
    state.listeningRoom = ui::listeningRoomLabel(listeningRoom_, listeningRoomImpulse_.has_value());
    return state;
}

void MainComponent::showTopMenu(ui::TopMenu which, juce::Component& anchor) {
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    juce::PopupMenu menu;
    for (const auto& entry : ui::menuEntries(which, menuState())) {
        if (entry.separatorBefore) menu.addSeparator();
        if (entry.heading.isNotEmpty()) menu.addSectionHeader(entry.heading);
        if (entry.subMenu) {
            juce::PopupMenu items;
            if (entry.id == "settings.listeningRoom") addListeningRoomMenu(items);
            else model_.units.addMenu(items, [safe] { if (safe) safe->unitsChanged(); });
            menu.addSubMenu(entry.label, items, entry.enabled);
            continue;
        }
        juce::PopupMenu::Item item(entry.label);
        item.isEnabled = entry.enabled;
        item.isTicked = entry.ticked;
        item.shortcutKeyDescription = entry.shortcut;
        item.action = [safe, id = entry.id] { if (safe) safe->runMenuCommand(id); };
        menu.addItem(std::move(item));
    }
    menu.showMenuAsync(juce::PopupMenu::Options {}.withTargetComponent(&anchor).withMinimumWidth(230),
                       [safe](int) { if (safe) safe->topBar_.menuClosed(); });
}

void MainComponent::runMenuCommand(const juce::String& id) {
    if (id == "engine.new") showEngineDesigner();
    else if (id == "window.exhaust") showExhaustDesigner();
    else if (id == "window.equipment") showEquipmentWindow();
    else if (id == "window.vehicle") showVehicleWindow();
    else if (id == "engine.save") saveEngine();
    else if (id == "engine.saveAs") saveEngineAs();
    else if (id == "engine.deleteSaved") deleteSavedEngine();
    else if (id == "engine.import") importEngine();
    else if (id == "engine.export") exportEngine();
    else if (id == "engine.editJson") showConfigEditor();
    else if (id == "engine.reload") reloadEngine();
    else if (id == "layout.engine") setMainLayout(ui::MainLayout::engine);
    else if (id == "layout.engineAndEcu") setMainLayout(ui::MainLayout::engineAndEcu);
    else if (id == "layout.ecu") setMainLayout(ui::MainLayout::ecu);
    else if (id == "window.ecu") showEcuTuner();
    else if (id == "window.fuel") showFuelWindow();
    else if (id == "ab.switch") switchAbVersion();
    else if (id == "dyno.toggle") toggleDyno();
    else if (id == "dyno.exportCsv") exportDynoCsv();
    else if (id == "datalog.toggle") toggleDatalog();
    else if (id == "datalog.view") showDataLogViewer();
    else if (id == "window.audio") showAudioWorkshop();
    else if (id == "window.passBy") showPassByWindow();
    else if (id == "window.accuracy") showAccuracySheet();
    else if (id == "window.whySound") {
        if (!whySoundWindow_) whySoundWindow_ = std::make_unique<WhySoundWindow>();
        whySoundWindow_->refreshNow(config_, model_.state);
        whySoundWindow_->setVisible(true);
        whySoundWindow_->toFront(true);
    }
    else if (id == "settings.keyBindings") showKeyBindingsEditor();
    else if (id == "window.offByDefault") showOffByDefaultWindow();
    else if (id == "help.guide") showUserGuide();
    else if (id == "help.folder") openUserFolder();
    else if (id == "help.about") showAbout();
    else if (id == "view.fullScreen") {
        if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
            window->setFullScreen(!window->isFullScreen());
    } else jassertfalse; // an entry TopMenus lists and nothing runs
}

void MainComponent::showUserGuide() {
    const auto file = fileOf(catalogRoot_).getChildFile("docs").getChildFile("user-guide.md");
    if (!file.existsAsFile()) {
        showError(utf8("User guide not found"),
            utf8("It is expected in ") + file.getFullPathName() + utf8(", as the release archive has it."));
        return;
    }
    if (!helpWindow_) helpWindow_ = std::make_unique<HelpWindow>();
    helpWindow_->show("User guide", ui::readableMarkdown(file.loadFileAsString()));
}

void MainComponent::showAbout() {
    const auto version = "EngineLab " + juce::String(ProjectInfo::versionString);
    auto page = ui::readableMarkdown("# " + version
        + "\n\nAn engine simulator whose sound comes from the simulated gas dynamics.\n\n"
          "Project page, source code and issues: https://github.com/zolaski333/EngineLab\n\n"
          "Everything runs on this computer: nothing is sent.\n");
    for (const auto* name : { "LICENSE.md", "THIRD_PARTY_NOTICES.md" }) {
        const auto file = fileOf(catalogRoot_).getChildFile(name);
        const auto part = ui::readableMarkdown(file.existsAsFile() ? file.loadFileAsString()
            : juce::String(name) + " is missing beside the program.");
        page.insert(page.end(), part.begin(), part.end());
    }
    if (!helpWindow_) helpWindow_ = std::make_unique<HelpWindow>();
    helpWindow_->show("About EngineLab", page,
        version + ", " + juce::SystemStats::getOperatingSystemName());
}

void MainComponent::openUserFolder() {
    const auto folder = userFolder();
    (void)folder.createDirectory();
    folder.revealToUser();
}

void MainComponent::updateStartHint() {
    if (startHint_.getParentComponent() == nullptr) return;
    const auto& state = model_.state;
    const auto cranking = starterKeyDown_ || controls_.starter.getState() == juce::Button::buttonDown;
    const auto runs = !cranking && state.rpm > 0.7 * config_.idleRpm;
    ticksRunning_ = runs ? ticksRunning_ + 1 : 0;
    if (ticksRunning_ < 30) return; // one second on its own
    viewport_.removeChildComponent(&startHint_);
    ui::StartHint::done(engineStartedMarker());
}

bool MainComponent::loadListeningRoomFile(const juce::File& file) {
    auto decoded = ListeningRoom::decode(file);
    if (!decoded.ok()) {
        listeningRoomError_ = describe(decoded.error);
        return false;
    }
    listeningRoomImpulse_ = std::move(decoded);
    listeningRoomError_ = {};
    return true;
}

void MainComponent::applyListeningRoom(bool withImpulse) {
    if (!audio_) return;
    auto& room = audio_->listeningRoom();
    if (withImpulse && listeningRoomImpulse_) (void)room.setImpulseResponse(*listeningRoomImpulse_);
    room.setWetMix(listeningRoom_.wetMix);
    room.setEnabled(listeningRoom_.enabled && listeningRoomImpulse_.has_value());
}

void MainComponent::addListeningRoomMenu(juce::PopupMenu& menu) {
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    const auto loaded = listeningRoomImpulse_.has_value();
    const auto on = listeningRoom_.enabled && loaded;
    const auto change = [safe](auto edit) {
        return [safe, edit] {
            if (!safe) return;
            edit(safe->listeningRoom_);
            safe->listeningRoom_.save();
            safe->applyListeningRoom(false);
        };
    };
    juce::PopupMenu::Item off(utf8("Off (the engine as recorded at its microphones)"));
    off.isTicked = !on;
    off.action = change([](ui::ListeningRoomSettings& settings) { settings.enabled = false; });
    menu.addItem(std::move(off));
    const auto name = juce::File(listeningRoom_.file).getFileName();
    juce::PopupMenu::Item room(name.isEmpty() ? utf8("On (load an impulse response first)")
                                              : utf8("On: ") + name);
    room.isEnabled = loaded;
    room.isTicked = on;
    room.action = change([](ui::ListeningRoomSettings& settings) { settings.enabled = true; });
    menu.addItem(std::move(room));
    if (listeningRoomError_.isNotEmpty())
        menu.addItem(juce::PopupMenu::Item(utf8("Not loaded: ") + listeningRoomError_).setEnabled(false));
    juce::PopupMenu::Item choose(utf8("Load impulse response…"));
    choose.action = [safe] { if (safe) safe->chooseListeningRoomFile(); };
    menu.addSeparator();
    menu.addItem(std::move(choose));
    menu.addSectionHeader(utf8("Wet / dry mix"));
    for (const auto mix : ui::ListeningRoomSettings::mixChoices) {
        juce::PopupMenu::Item item(juce::String(juce::roundToInt(mix * 100.0F)) + utf8(" % wet"));
        item.isTicked = std::abs(listeningRoom_.wetMix - mix) < 1.0e-3F;
        item.action = change([mix](ui::ListeningRoomSettings& settings) { settings.wetMix = mix; });
        menu.addItem(std::move(item));
    }
}

void MainComponent::chooseListeningRoomFile() {
    const auto current = juce::File(listeningRoom_.file);
    fileChooser_ = std::make_unique<juce::FileChooser>(utf8("Load a room impulse response"),
        current.existsAsFile() ? current : juce::File {}, "*.wav;*.aif;*.aiff;*.flac");
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& chooser) {
            if (!safe) return;
            const auto file = chooser.getResult();
            safe->fileChooser_.reset();
            if (file == juce::File {}) return;
            // A refused file changes nothing: the room heard stays.
            auto decoded = ListeningRoom::decode(file);
            if (!decoded.ok()) {
                safe->showError(utf8("Impulse response refused"),
                                file.getFullPathName() + "\n\n" + describe(decoded.error) + ".");
                return;
            }
            safe->listeningRoomImpulse_ = std::move(decoded);
            safe->listeningRoomError_ = {};
            safe->listeningRoom_.file = file.getFullPathName();
            safe->listeningRoom_.enabled = true;
            safe->listeningRoom_.save();
            safe->applyListeningRoom(true);
            if (safe->listeningRoomImpulse_->truncated)
                safe->showError(utf8("Impulse response shortened"),
                    file.getFileName() + utf8(" rings longer than ")
                        + juce::String(ListeningRoom::maximumImpulseSeconds, 0)
                        + utf8(" s: its tail was cut there (with a short fade), to keep the sound in real time."));
        });
}

void MainComponent::unitsChanged() {
    // Panels format on paint, from model_.units: a full repaint is the update.
    repaint();
    for (auto* child : getChildren()) child->repaint();
    side_.resized();
}

void MainComponent::startEngineScriptWatcher(const std::filesystem::path& path) {
    stopEngineScriptWatcher();
    scriptReloader_ = std::make_unique<scripting::EngineScriptHotReloader>(path);
    scriptRevision_ = 0;
    scriptAttempt_ = 0;
    scriptReloader_->start();
}

void MainComponent::stopEngineScriptWatcher() noexcept {
    if (scriptReloader_) scriptReloader_->stop();
    scriptReloader_.reset();
    scriptRevision_ = 0;
    scriptAttempt_ = 0;
}

void MainComponent::pollEngineScript() {
    if (!scriptReloader_) return;
    const auto reload = scriptReloader_->poll();
    if (!reload || reload->attempt <= scriptAttempt_) return;
    if (reload->lastAttemptSucceeded && reload->config && reload->revision > scriptRevision_) {
        // A structural replacement is deliberately forbidden during a dyno
        // run. Do not consume the successful attempt: the timer will apply it
        // once the run has stopped, without requiring another file save.
        if (runtime_ && runtime_->dynoRunning()) return;
        scriptAttempt_ = reload->attempt;
        // A script cannot switch backfires; a reload keeps them where the
        // Audio workshop left them.
        auto reloaded = *reload->config;
        keepBackfires(config_, reloaded);
        if (applyConfig(reloaded, true, true)) {
            scriptRevision_ = reload->revision;
            resetAbVersions();
        }
        return;
    }
    scriptAttempt_ = reload->attempt;
    if (reload->lastAttemptSucceeded || reload->diagnostics.empty()) return;
    juce::String message;
    const auto count = std::min<std::size_t>(reload->diagnostics.size(), 8);
    for (std::size_t index = 0; index < count; ++index) {
        const auto& diagnostic = reload->diagnostics[index];
        if (message.isNotEmpty()) message << "\n";
        message << utf8(pathText(diagnostic.location.source)) << ':'
                << juce::String(static_cast<int>(diagnostic.location.line)) << ':'
                << juce::String(static_cast<int>(diagnostic.location.column)) << "  "
                << juce::String(diagnostic.code) << "  " << juce::String(diagnostic.message);
    }
    message << "\n\nThe last valid configuration stays active.";
    showError("Engine script rejected", message);
}

void MainComponent::pollAudioVoicing() {
    // Timer runs at 30 Hz. Filesystem probing once per second stays entirely on
    // the message thread and never enters the realtime callback.
    if (++voicingPollTicks_ < 30U) return;
    voicingPollTicks_ = 0;
    const auto revision = audioVoicingRevision(catalogRoot_);
    if (revision == voicingRevision_) return;
    voicingRevision_ = revision;
    const auto loaded = loadAudioVoicing(catalogRoot_,
        config_.audioVoicingFamily, config_.audioVoicingKey);
    if (!loaded) {
        showError("Audio voicing rejected",
            juce::String::fromUTF8(loaded.error.c_str())
                + "\n\nThe last valid voicing stays active.");
        return;
    }
    config_.audioVoicing = loaded.voicing;
    adoptAudioVoicing(loaded.voicing);
    if (runtime_) runtime_->applyAudioVoicing(loaded.voicing);
    syncAudioWorkshopMix();
    ++voicingReloadCount_;
}

void MainComponent::importEngine() {
    fileChooser_ = std::make_unique<juce::FileChooser>(utf8("Import an engine"), juce::File {},
                                                       "*.json;*.yaml;*.yml;*.els;*.engine");
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& chooser) {
            if (!safe) return;
            const auto file = chooser.getResult();
            if (file.existsAsFile()) safe->openEngineFile(file);
            safe->fileChooser_.reset();
        });
}

bool MainComponent::isInterestedInFileDrag(const juce::StringArray& files) {
    return files.size() == 1 && droppedFileKind(pathOf(juce::File(files[0]))) != DroppedFileKind::none;
}

void MainComponent::filesDropped(const juce::StringArray& files, int, int) {
    if (files.size() != 1) return;
    const juce::File file(files[0]);
    if (!file.existsAsFile()) return;
    // Over the engine view, not a window of its own: its keys work again.
    grabKeyboardFocus();
    if (droppedFileKind(pathOf(file)) == DroppedFileKind::calibration) openCalibrationFile(file);
    else openEngineFile(file);
}

bool MainComponent::runningEngineModified() const {
    return runtime_ && (baseline_.configDiffers(config_)
                        || baseline_.calibrationDiffers(*runtime_->calibrationStore()->snapshot()));
}

void MainComponent::confirmReplacing(const juce::String& lost, std::function<void()> then) {
    if (lost.isEmpty()) {
        then();
        return;
    }
    if (replaceDialogOpen_) return;
    replaceDialogOpen_ = true;
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    ui::showOkCancel(this, juce::MessageBoxIconType::WarningIcon, utf8("Replace without saving?"),
        utf8("Edits not saved: ") + lost
            + utf8(". They are lost if this file replaces them; Save engine (Ctrl+S) keeps them."),
        utf8("Replace"), utf8("Cancel"),
        [safe, then = std::move(then)](bool accepted) {
            if (!safe) return;
            safe->replaceDialogOpen_ = false;
            if (accepted) then();
            safe->grabKeyboardFocus();
        });
}

void MainComponent::openEngineFile(const juce::File& file) {
    if (file.getSize() > 2 * 1024 * 1024) {
        showError(utf8("Import failed"), utf8("The file exceeds the 2 MiB limit."));
        return;
    }
    if (runtime_ && runtime_->dynoRunning()) {
        showError(utf8("Change rejected"), utf8("Stop the dyno before replacing the engine configuration."));
        return;
    }
    const auto path = pathOf(file);
    if (droppedFileKind(path) == DroppedFileKind::engineScript) {
        // A script replaces the running engine as it is.
        confirmReplacing(runningEngineModified() ? utf8(config_.name) : juce::String {},
                         [this, path] { startEngineScriptWatcher(path); });
        return;
    }
    // JSON or YAML, its ECU tables inside it (or beside it, from 0.9.1 or earlier).
    auto read = readSavedEngine(path);
    if (!read.engine) {
        showError(utf8("Import failed"), utf8(read.error));
        return;
    }
    auto engine = std::move(*read.engine);
    // What the load could not keep as written: settings this version does not
    // read (a newer EngineLab's, or a typo) and values clamped into range.
    // Shown once the engine runs; nothing waits on it.
    auto notice = unknownEngineKeysNotice(read.writtenBy, read.unknownKeys);
    for (const auto& warning : read.warnings) notice += (notice.empty() ? "" : "\n") + ("Corrected: " + warning);
    // A file named like an engine of the menu is not that engine (unless it is
    // that saved engine's own file): running under its name, Save would write
    // over it.
    if (const auto index = presetIndexOf(engine.config.name);
        index >= 0 && presets_[static_cast<std::size_t>(index)].file != engine.file)
        engine.config.name = freeEngineName(engine.config.name + " (imported)");
    // The edits of an engine of the menu wait for it, unless the file is that
    // engine; anything else running is replaced as it is.
    const auto kept = unsavedEdit();
    const auto lost = kept ? kept->first == engine.config.name : runningEngineModified();
    confirmReplacing(lost ? utf8(config_.name) : juce::String {},
                     [this, engine = std::move(engine), notice = std::move(notice)]() mutable {
        if (const auto error = restoreAudioVoicing(engine.config, catalogRoot_))
            showError(utf8("Voicing not found"), utf8(*error));
        auto store = storeFor(Preset { engine.config, engine.calibration, engine.file });
        if (!store) engine.calibration.reset();
        const auto fileName = fileOf(engine.file).getFileName();
        if (switchEngine(engine.config, std::move(store), engine.calibration) && !notice.empty())
            showError(fileName + utf8(": loaded, not as written"), utf8(notice));
    });
}

void MainComponent::openCalibrationFile(const juce::File& file) {
    if (!runtime_) return;
    if (runtime_->dynoRunning()) {
        showError(utf8("Change rejected"), utf8("Stop the dyno before loading ECU tables."));
        return;
    }
    if (file.getSize() > 2 * 1024 * 1024) {
        showError(utf8("ECU load failed"), utf8("The file exceeds the 2 MiB limit."));
        return;
    }
    auto parsed = calibration::CalibrationJson::parse(file.loadFileAsString().toStdString());
    if (!parsed) {
        showError(utf8("ECU load rejected"), issuesText(parsed.issues()));
        return;
    }
    auto draft = parsed.value();
    calibration::addMissingDefaultSettings(draft, config_);
    const auto lost = baseline_.calibrationDiffers(*runtime_->calibrationStore()->snapshot())
        ? utf8("the ECU tables of ") + utf8(config_.name) : juce::String {};
    const auto source = pathText(pathOf(file));
    confirmReplacing(lost, [this, draft = std::move(draft), source] {
        if (!runtime_ || runtime_->dynoRunning()) return;
        const auto published = runtime_->calibrationStore()->publish(draft, { {}, source });
        if (!published.published) showError(utf8("ECU load rejected"), issuesText(published.issues));
    });
}

void MainComponent::exportEngine() {
    fileChooser_ = std::make_unique<juce::FileChooser>(utf8("Export the engine"),
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile(juce::File::createLegalFileName(juce::String(config_.name)) + ".json"),
        "*.json;*.yaml");
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe](const juce::FileChooser& chooser) {
            if (!safe) return;
            auto file = chooser.getResult();
            if (file != juce::File {}) {
                if (!file.hasFileExtension("json;yaml;yml")) file = file.withFileExtension("json");
                if (safe->runtime_) {
                    // One file, JSON or YAML, its ECU tables inside it.
                    const auto snapshot = safe->runtime_->calibrationStore()->snapshot();
                    if (const auto error = enginelab::saveEngine(pathOf(file), safe->config_, snapshot.get()))
                        safe->showError(utf8("Export failed"), utf8(*error));
                }
            }
            safe->fileChooser_.reset();
        });
}

void MainComponent::exportDynoCsv() {
    collectFinishedRuns();
    const DynoRun* run = nullptr;
    if (const auto* selected = model_.selectedArchivedRun()) run = selected;
    else if (!model_.archivedRuns.empty()) run = &model_.archivedRuns.back();
    else if (!model_.currentRun.points.empty()) run = &model_.currentRun;
    if (run == nullptr) { showError("Dyno CSV", utf8("No run to export.")); return; }
    juce::String csv;
    csv << "#schema;enginelab-dyno-v3\n"
        << "#run_id;" << juce::String(static_cast<juce::int64>(run->id)) << '\n'
        << "#engine;" << csvField(run->engineName) << '\n'
        << "#status;" << ui::dynoStatusToken(run->status) << '\n'
        << "#stop_reason;" << ui::dynoStopReasonToken(run->stopReason) << '\n'
        << "#mode;" << ui::dynoModeToken(run->sessionConfig.mode) << '\n'
        << "#calibration_revision;"
        << juce::String(static_cast<juce::int64>(run->calibrationRevision)) << '\n'
        << "#tuning_edits;" << juce::String(static_cast<juce::int64>(run->tuningEditCount)) << '\n'
        << "#started_simulation_s;"
        << juce::String(run->startedAtSimulationSeconds, 6) << '\n'
        << "#ended_simulation_s;"
        << juce::String(run->endedAtSimulationSeconds, 6) << '\n'
        << "#sweep_entry_rpm;"
        << juce::String(run->sessionConfig.sweepEntryRpm, 3) << '\n'
        << "#sweep_ceiling_rpm;"
        << juce::String(run->sessionConfig.sweepCeilingRpm, 3) << '\n'
        << "#ramp_rate_rpm_s;"
        << juce::String(run->sessionConfig.rampRateRpmPerSecond, 3) << '\n'
        << "#bin_width_rpm;"
        << juce::String(run->sessionConfig.binWidthRpm, 3) << '\n'
        << "#rolling_window_s;"
        << juce::String(run->sessionConfig.rollingWindowSeconds, 6) << '\n'
        << "rpm;valid;quality_reasons;bin_rpm;window_mean_rpm;window_min_rpm;window_max_rpm;window_duration_s;torque_variance_nm2;first_cycle_id;last_cycle_id;accepted_cycle_count;"
        << "torque_nm;power_kw;actual_afr;actual_afr_valid;target_afr;lambda;volumetric_efficiency;air_flow_g_s;fuel_flow_g_s;bsfc_g_kwh;map_kpa;"
        << "exhaust_pressure_kpa;coolant_c;oil_c;oil_pressure_kpa;exhaust_c;ignition_advance_deg;correction_factor;"
        << "corrected_torque_nm;corrected_power_kw\n";
    for (const auto& point : run->points) {
        csv << juce::String(point.rpm, 1) << ';' << (point.valid ? "1" : "0") << ';'
            << juce::String(static_cast<juce::int64>(point.qualityReasons)) << ';'
            << juce::String(point.binRpm, 1) << ';' << juce::String(point.windowMeanRpm, 3) << ';'
            << juce::String(point.windowMinimumRpm, 3) << ';' << juce::String(point.windowMaximumRpm, 3) << ';'
            << juce::String(point.windowDurationSeconds, 6) << ';' << juce::String(point.torqueVarianceNm2, 6) << ';'
            << juce::String(static_cast<juce::int64>(point.firstCycleId)) << ';'
            << juce::String(static_cast<juce::int64>(point.lastCycleId)) << ';'
            << juce::String(static_cast<juce::int64>(point.acceptedCycleCount));
        if (!point.valid) {
            for (int column = 0; column < 20; ++column) csv << ';';
            csv << '\n';
            continue;
        }
        csv << ';' << juce::String(point.torqueNm, 2) << ';'
            << juce::String(point.powerKw, 2) << ';' << juce::String(point.airFuelRatio, 2) << ';'
            << (point.airFuelRatioValid ? "1" : "0") << ';'
            << juce::String(point.targetAirFuelRatio, 2) << ';' << juce::String(point.lambda, 4) << ';'
            << juce::String(point.volumetricEfficiency, 4) << ';' << juce::String(point.airFlowGramsPerSecond, 4) << ';'
            << juce::String(point.fuelFlowGramsPerSecond, 4) << ';'
            << juce::String(point.brakeSpecificFuelConsumptionGPerKwh, 2) << ';' << juce::String(point.manifoldPressureKpa, 3) << ';'
            << juce::String(point.exhaustPressureKpa, 3) << ';' << juce::String(point.coolantTemperatureC, 2) << ';'
            << juce::String(point.oilTemperatureC, 2) << ';' << juce::String(point.oilPressureKpa, 2) << ';'
            << juce::String(point.exhaustTemperatureC, 2)
            << ';' << juce::String(point.ignitionAdvanceDegrees, 2) << ';'
            << juce::String(point.atmosphericCorrectionFactor, 4) << ';'
            << juce::String(point.correctedTorqueNm, 2) << ';' << juce::String(point.correctedPowerKw, 2) << '\n';
    }
    fileChooser_ = std::make_unique<juce::FileChooser>("Export CSV",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(juce::String(run->engineName) + ".csv"), "*.csv");
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe, csv](const juce::FileChooser& chooser) {
            if (!safe) return;
            auto file = chooser.getResult();
            if (file != juce::File {} && !file.withFileExtension("csv").replaceWithText(csv))
                safe->showError("Dyno CSV", utf8("The file could not be written."));
            safe->fileChooser_.reset();
        });
}

void MainComponent::reloadEngine() {
    if (runtime_ && runtime_->dynoRunning()) {
        showError(utf8("Change rejected"), utf8("Stop the dyno before replacing the engine configuration."));
        return;
    }
    // Return is a key anyone may press: it does not drop edits by itself
    // (audit INT-02).
    if (selectedPresetIndex_ < 0 || !runningEngineModified()) {
        reloadEngineNow();
        return;
    }
    if (replaceDialogOpen_) return;
    replaceDialogOpen_ = true;
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    ui::showOkCancel(this, juce::MessageBoxIconType::WarningIcon, utf8("Reload without saving?"),
        utf8("Edits not saved: ") + utf8(config_.name)
            + utf8(". They are lost if the engine is reloaded; Save engine (Ctrl+S) keeps them."),
        utf8("Reload"), utf8("Cancel"),
        [safe](bool accepted) {
            if (!safe) return;
            safe->replaceDialogOpen_ = false;
            if (accepted) safe->reloadEngineNow();
            safe->grabKeyboardFocus();
        });
}

void MainComponent::reloadEngineNow() {
    if (runtime_ && runtime_->dynoRunning()) return; // started while the question was open
    if (selectedPresetIndex_ >= 0) {
        // The engine as it is on disk: its unsaved edits are dropped.
        const auto name = presets_[static_cast<std::size_t>(selectedPresetIndex_)].config.name;
        const auto previousIndex = selectedPresetIndex_;
        const auto errors = loadPresets();
        sessionEdits_.erase(name);
        if (!errors.isEmpty()) showError(utf8("Engine files"), errors.joinIntoString("\n"));
        auto index = presetIndexOf(name);
        if (index < 0) index = std::clamp(previousIndex, 0, static_cast<int>(presets_.size()) - 1);
        // Not an edit to keep: the selection forgets the running engine first.
        selectedPresetIndex_ = -1;
        const auto loaded = presets_[static_cast<std::size_t>(index)];
        if (!switchEngine(loaded.config, storeFor(loaded), loaded.calibration)) refreshEngineChoices();
        return;
    }
    applyConfig(config_, false, true);
}

juce::StringArray MainComponent::unsavedEngineNames() const {
    juce::StringArray names;
    if (runtime_ && (baseline_.configDiffers(config_)
                     || baseline_.calibrationDiffers(*runtime_->calibrationStore()->snapshot())))
        names.add(utf8(config_.name));
    for (const auto& [name, edit] : sessionEdits_) names.addIfNotAlreadyThere(utf8(name));
    return names;
}

void MainComponent::requestQuit() {
    if (quitDialogOpen_) return;
    const auto names = unsavedEngineNames();
    if (names.isEmpty()) {
        juce::JUCEApplicationBase::quit();
        return;
    }
    quitDialogOpen_ = true;
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    ui::showOkCancel(this, juce::MessageBoxIconType::WarningIcon, utf8("Quit without saving?"),
        utf8("Edits not saved: ") + names.joinIntoString(utf8(", "))
            + utf8(". They are lost if you quit now; Save engine (Ctrl+S) keeps them."),
        utf8("Quit"), utf8("Cancel"),
        [safe](bool accepted) {
            if (!safe) return;
            safe->quitDialogOpen_ = false;
            if (accepted) juce::JUCEApplicationBase::quit();
            else safe->grabKeyboardFocus();
        });
}

void MainComponent::saveEngine() {
    if (!runtime_) return;
    if (selectedPresetIndex_ < 0 || presets_[static_cast<std::size_t>(selectedPresetIndex_)].file.empty()) {
        saveEngineAs();
        return;
    }
    const auto& preset = presets_[static_cast<std::size_t>(selectedPresetIndex_)];
    writeSavedEngine(preset.config.name, preset.file);
}

void MainComponent::saveEngineAs() {
    if (!runtime_ || saveDialog_) return;
    const auto savedEngine = selectedPresetIndex_ >= 0
        && !presets_[static_cast<std::size_t>(selectedPresetIndex_)].file.empty();
    const auto suggested = savedEngine ? utf8(config_.name) : utf8(config_.name) + utf8(" (mine)");
    saveDialog_ = std::make_unique<juce::AlertWindow>(utf8("Save engine"),
        utf8("The engine is saved as it runs now: exhaust, intake, cylinders, every setting and the ECU tables. "
             "It is then listed under My engines."),
        juce::MessageBoxIconType::NoIcon);
    saveDialog_->addTextEditor("name", suggested, utf8("Name"));
    saveDialog_->addButton(utf8("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    saveDialog_->addButton(utf8("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    ui::placeInWindow(*saveDialog_, *this);
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    saveDialog_->enterModalState(true, juce::ModalCallbackFunction::create([safe](int result) {
        if (!safe) return;
        juce::String name;
        if (const auto* editor = safe->saveDialog_ ? safe->saveDialog_->getTextEditor("name") : nullptr)
            name = editor->getText();
        safe->saveDialog_.reset();
        safe->grabKeyboardFocus();
        if (result == 1) safe->confirmSaveAs(name);
    }), false);
}

void MainComponent::confirmSaveAs(const juce::String& typedName) {
    const auto name = typedName.trim().toStdString();
    if (const auto error = savedEngineNameError(name, catalogueNames())) {
        showError(utf8("Engine not saved"), utf8(*error));
        return;
    }
    const auto file = savedEngineFile(pathOf(savedEnginesFolder()), name);
    // Another saved engine with this name, or this file, is replaced: ask.
    const auto replaced = std::find_if(presets_.begin(), presets_.end(), [&](const Preset& preset) {
        return !preset.file.empty() && (preset.config.name == name || sameSavedEngineFile(preset.file, file));
    });
    const auto replacesOther = replaced != presets_.end()
        && static_cast<int>(std::distance(presets_.begin(), replaced)) != selectedPresetIndex_;
    if (!replacesOther && !fileOf(file).existsAsFile()) {
        writeSavedEngine(name, file);
        return;
    }
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    ui::showOkCancel(this, juce::MessageBoxIconType::QuestionIcon, utf8("Replace the saved engine?"),
        utf8("\"") + fileOf(file).getFileNameWithoutExtension()
            + utf8("\" is already saved. Replace it with the running engine?"),
        utf8("Replace"), utf8("Cancel"),
        [safe, name, file](bool accepted) {
            if (safe && accepted) safe->writeSavedEngine(name, file);
        });
}

void MainComponent::showEngineDesigner() {
    if (!runtime_) return;
    if (!engineDesignerWindow_) {
        auto safe = juce::Component::SafePointer<MainComponent>(this);
        engineDesignerWindow_ = std::make_unique<EngineDesignerWindow>(catalogRoot_,
            [safe](const EngineConfig& designed) { return safe && safe->runDesignedEngine(designed); },
            // The design's real-time check must not share the computer with the running engine.
            [safe](bool pause) {
                if (!safe || !safe->runtime_) return false;
                const auto before = safe->runtime_->paused();
                safe->runtime_->setPaused(pause);
                return before;
            });
    }
    engineDesignerWindow_->setVisible(true);
    engineDesignerWindow_->toFront(true);
}

bool MainComponent::runDesignedEngine(const EngineConfig& designed) {
    if (const auto error = savedEngineNameError(designed.name, catalogueNames())) {
        showError(utf8("Engine not built"), utf8(*error));
        return false;
    }
    if (presetIndexOf(designed.name) >= 0 || designed.name == config_.name) {
        showError(utf8("Engine not built"), utf8("Another engine is named \"") + utf8(designed.name)
            + utf8("\": choose another name."));
        return false;
    }
    // "A?B" and "A*B" are one file, as are names that differ only in case on
    // Windows: the build wrote over the other engine without a word (audit
    // DR-01). Save As asks before replacing; a new design never replaces.
    const auto file = savedEngineFile(pathOf(savedEnginesFolder()), designed.name);
    const auto fileTaken = fileOf(file).existsAsFile()
        || std::any_of(presets_.begin(), presets_.end(), [&file](const Preset& preset) {
               return !preset.file.empty() && sameSavedEngineFile(preset.file, file);
           });
    if (fileTaken) {
        showError(utf8("Engine not built"), utf8("Another saved engine is kept in \"")
            + fileOf(file).getFileName() + utf8("\": choose another name."));
        return false;
    }
    if (!switchEngine(designed, {}, std::nullopt)) return false;
    writeSavedEngine(designed.name, file);
    return true;
}

void MainComponent::writeSavedEngine(std::string name, std::filesystem::path file) {
    if (!runtime_) return;
    auto config = config_;
    config.name = name;
    const auto snapshot = runtime_->calibrationStore()->snapshot();
    if (const auto error = enginelab::saveEngine(file, config, snapshot.get())) {
        showError(utf8("Engine not saved"), utf8(*error));
        return;
    }
    // The edits are saved: the engine they were made on is as on disk again.
    if (selectedPresetIndex_ >= 0) sessionEdits_.erase(presets_[static_cast<std::size_t>(selectedPresetIndex_)].config.name);
    sessionEdits_.erase(name);
    // Saved engines follow the catalogue, by file name, as they load.
    auto tables = calibration::makeDraft(*snapshot);
    (void)placeSavedEngine(presets_, Preset { config, tables, file });
    // The running engine is the saved one now, without a restart.
    config_.name = name;
    runtime_->renameEngine(name);
    selectedPresetIndex_ = presetIndexOf(name);
    topBar_.setEngine(config_, selectedPresetIndex_);
    setBaseline(config_, tables);
    refreshEngineChoices();
    copySessionEdits();
}

void MainComponent::deleteSavedEngine() {
    if (selectedPresetIndex_ < 0) return;
    const auto& preset = presets_[static_cast<std::size_t>(selectedPresetIndex_)];
    if (preset.file.empty()) return;
    auto safe = juce::Component::SafePointer<MainComponent>(this);
    ui::showOkCancel(this, juce::MessageBoxIconType::QuestionIcon, utf8("Delete the saved engine?"),
        utf8("\"") + utf8(preset.config.name)
            + utf8("\" goes to the recycle bin with its ECU tables. The running engine keeps running: "
                   "Save engine as… saves it again."),
        utf8("Delete"), utf8("Cancel"),
        [safe, file = preset.file](bool accepted) {
            if (safe && accepted) safe->removeSavedEngine(file);
        });
}

void MainComponent::removeSavedEngine(const std::filesystem::path& file) {
    for (const auto& path : { file, savedCalibrationFile(file) }) {
        const auto target = fileOf(path);
        if (target.existsAsFile() && !target.moveToTrash()) {
            showError(utf8("Engine not deleted"), target.getFullPathName() + utf8(" could not be moved to the recycle bin."));
            return;
        }
    }
    const auto removed = std::find_if(presets_.begin(), presets_.end(),
        [&file](const Preset& preset) { return preset.file == file; });
    if (removed == presets_.end()) return;
    sessionEdits_.erase(removed->config.name);
    presets_.erase(removed);
    selectedPresetIndex_ = presetIndexOf(config_.name);
    topBar_.setEngine(config_, selectedPresetIndex_);
    refreshEngineChoices();
}

void MainComponent::prepareToPlay(int blockSize, double sampleRate) {
    outputSampleRateHz_.store(sampleRate, std::memory_order_relaxed);
    if (audio_) audio_->prepare(sampleRate, blockSize);
}
void MainComponent::getNextAudioBlock(const juce::AudioSourceChannelInfo& info) {
    if (audio_ && info.buffer != nullptr) audio_->render(*info.buffer, info.startSample, info.numSamples);
    else if (info.buffer != nullptr) info.buffer->clear(info.startSample, info.numSamples);
    if (info.buffer != nullptr && passByRecorder_.recording())
        passByRecorder_.write(*info.buffer, info.startSample, info.numSamples);
}
void MainComponent::releaseResources() { if (audio_) audio_->release(); }

void MainComponent::collectFinishedRuns() {
    const auto revision = dynoArchive_->revision();
    if (revision == visibleDynoArchiveRevision_) return;
    const auto previousCount = model_.archivedRuns.size();
    model_.archivedRuns = dynoArchive_->snapshot();
    for (std::size_t index = 0; index < model_.archivedRuns.size(); ++index)
        ensureDynoPresentation(model_.archivedRuns[index], index);
    visibleDynoArchiveRevision_ = revision;
    const auto count = static_cast<int>(model_.archivedRuns.size());
    // A run that just finished is selected, so its peaks are the ones shown;
    // otherwise the user's selection is kept.
    if (count == 0) model_.selectedRun = -1;
    else if (model_.selectedRun < 0 || model_.selectedRun >= count
             || model_.archivedRuns.size() > previousCount)
        model_.selectedRun = count - 1;
    side_.dyno.syncRuns();
}

void MainComponent::ensureDynoPresentation(
    const DynoRun& run, std::size_t paletteIndex) {
    if (model_.presentations.contains(run.id)) return;
    DynoCurvePresentation presentation;
    presentation.name = juce::String::fromUTF8(run.engineName.c_str())
        + "  #" + juce::String(run.id);
    presentation.colour = curveColours[
        paletteIndex % curveColours.size()];
    model_.presentations.emplace(run.id, std::move(presentation));
}

DynoCurvePresentation* MainComponent::selectedPresentation() {
    const auto* run = model_.selectedArchivedRun();
    if (run == nullptr) return nullptr;
    const auto found = model_.presentations.find(run->id);
    return found != model_.presentations.end() ? &found->second : nullptr;
}

void MainComponent::selectRun(int runIndex) {
    if (runIndex < 0 || runIndex >= static_cast<int>(model_.archivedRuns.size())) return;
    model_.selectedRun = runIndex;
    side_.dyno.syncRuns();
}

void MainComponent::setThrottlePreset(double value) {
    controls_.throttle.setValue(value * 100.0, juce::sendNotificationSync);
}

void MainComponent::updateMomentaryThrottle() {
    double target = 0.0;
    if (held(AppAction::throttleFull)) target = 1.0;
    else if (held(AppAction::throttleHalf)) target = 0.20;
    else if (held(AppAction::throttleQuarter)) target = 0.10;
    else if (held(AppAction::throttleIdle)) target = 0.01;
    throttleKeyActive_ = target > 0.0;
    setThrottlePreset(target);
}

void MainComponent::toggleDyno() {
    if (!runtime_) return;
    if (runtime_->dynoRunning()) runtime_->stopDyno(); else runtime_->startDyno();
}

void MainComponent::applyExhaustPreset(int presetIndex) {
    if (physicalExhaustTopology_) return;
    exhaustPresetIndex_ = std::clamp(presetIndex, 0, 4);
    if (runtime_) runtime_->setExhaustPreset(static_cast<AudioExhaustPreset>(exhaustPresetIndex_));
    refreshAudioView();
    side_.audio.syncExhaustPreset();
}

bool MainComponent::wheelModifierDown() const noexcept {
    return actionMap_.isDown(AppAction::wheelDynoRpm)
        || actionMap_.isDown(AppAction::wheelVolume) || actionMap_.isDown(AppAction::wheelConvolution)
        || actionMap_.isDown(AppAction::wheelHighGain) || actionMap_.isDown(AppAction::wheelLowNoise)
        || actionMap_.isDown(AppAction::wheelHighNoise) || actionMap_.isDown(AppAction::wheelCombustion)
        || actionMap_.isDown(AppAction::wheelExhaust) || actionMap_.isDown(AppAction::wheelIntake)
        || actionMap_.isDown(AppAction::wheelMechanical) || actionMap_.isDown(AppAction::wheelSimulationRate)
        || actionMap_.isDown(AppAction::wheelFineThrottle);
}

void MainComponent::adjustAudioOrSimulation(double wheelDelta) {
    if (!runtime_ || wheelDelta == 0.0) return;
    const auto step = actionMap_.isDown(AppAction::wheelFineThrottle) ? 0.01 : 0.05;
    bool audioMixChanged = false;
    bool authoredVoicingChanged = false;
    if (actionMap_.isDown(AppAction::wheelDynoRpm) && model_.state.dynoHoldEnabled) {
        runtime_->adjustDynoHoldRpm(wheelDelta > 0.0 ? 100.0 : -100.0);
    } else if (actionMap_.isDown(AppAction::wheelVolume)) {
        audioVolume_ = std::clamp(audioVolume_ + wheelDelta * step, 0.0, 2.0);
        runtime_->setAudioVolume(audioVolume_);
        audioMixChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelConvolution)) {
        if (!impulseResponseAvailable_) return;
        audioConvolution_ = std::clamp(audioConvolution_ + wheelDelta * step, 0.0, 1.0);
        runtime_->setAudioConvolution(audioConvolution_);
        audioMixChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelHighGain)) {
        highFrequencyGain_ = std::clamp(highFrequencyGain_ + wheelDelta * step, 0.2, 2.5);
        runtime_->setHighFrequencyGain(highFrequencyGain_);
        audioMixChanged = true;
        authoredVoicingChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelLowNoise)) {
        if (physicalIntakeTopology_) return;
        lowFrequencyNoise_ = std::clamp(lowFrequencyNoise_ + wheelDelta * step, 0.0, 1.5);
        runtime_->setLowFrequencyNoise(lowFrequencyNoise_);
        audioMixChanged = true;
        authoredVoicingChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelHighNoise)) {
        if (physicalExhaustTopology_) return;
        highFrequencyNoise_ = std::clamp(highFrequencyNoise_ + wheelDelta * step, 0.0, 1.5);
        runtime_->setHighFrequencyNoise(highFrequencyNoise_);
        audioMixChanged = true;
        authoredVoicingChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelCombustion)) {
        if (physicalExhaustTopology_) return;
        combustionGain_ = std::clamp(combustionGain_ + wheelDelta * step, 0.0, 2.0);
        runtime_->setCombustionGain(combustionGain_);
        audioMixChanged = true;
        authoredVoicingChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelExhaust)) {
        exhaustGain_ = std::clamp(exhaustGain_ + wheelDelta * step, 0.0, 2.0);
        runtime_->setExhaustGain(exhaustGain_);
        audioMixChanged = true;
        authoredVoicingChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelIntake)) {
        intakeGain_ = std::clamp(intakeGain_ + wheelDelta * step, 0.0, maximumIntakeGain);
        runtime_->setIntakeGain(intakeGain_);
        audioMixChanged = true;
        authoredVoicingChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelMechanical)) {
        mechanicalGain_ = std::clamp(mechanicalGain_ + wheelDelta * step, 0.0, 2.0);
        runtime_->setMechanicalGain(mechanicalGain_);
        audioMixChanged = true;
        authoredVoicingChanged = true;
    } else if (actionMap_.isDown(AppAction::wheelSimulationRate)) {
        runtime_->setTimeScale(runtime_->timeScale() + wheelDelta * step);
    } else if (actionMap_.isDown(AppAction::wheelFineThrottle)) {
        controls_.throttle.setValue(std::clamp(controls_.throttle.getValue() + wheelDelta * 2.0, 0.0, 100.0),
                                    juce::sendNotificationSync);
    }
    if (authoredVoicingChanged) {
        // Physical-reference mode deliberately fixes authored layer/EQ gains
        // at unity. Moving one of those controls is therefore an explicit
        // request for the voiced monitor, exactly as in Audio Workshop.
        audioMonitorMode_ = AudioMonitorMode::captureVoiced;
        runtime_->applyAudioVoicing(currentAudioMix());
    }
    if (audioMixChanged) {
        syncAudioWorkshopMix();
        refreshAudioView();
        // The levels being turned are only visible on the Audio tab.
        side_.showTab(ui::SidePanel::audioTab);
    }
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
    if (key.getKeyCode() >= juce::KeyPress::F1Key && key.getKeyCode() <= juce::KeyPress::F12Key) {
        const auto presetIndex = key.getKeyCode() - juce::KeyPress::F1Key;
        if (runtime_ && !runtime_->dynoRunning() && presetIndex < static_cast<int>(presets_.size()))
            selectEngine(presetIndex);
        return true;
    }
    // Ctrl+S saves, Ctrl+Shift+S saves as (the starter ignores S with Ctrl
    // held; see keyStateChanged).
    if (const auto mods = key.getModifiers();
        mods.isCommandDown() && !mods.isAltDown() && (key.getKeyCode() == 'S' || key.getKeyCode() == 's')) {
        if (mods.isShiftDown()) saveEngineAs();
        else saveEngine();
        return true;
    }
    // The docked map's keys, wherever the last click went.
    if (ecuHoldsKeys() && ecuTuner_->takeKey(key)) return true;
    if (actionMap_.matches(AppAction::ecuLayout, key)) {
        setMainLayout(static_cast<ui::MainLayout>((static_cast<int>(layout_.layout) + 1) % 3));
        return true;
    }
    if (key == juce::KeyPress::escapeKey) { requestQuit(); return true; }
    if (key == juce::KeyPress::returnKey) { reloadEngine(); return true; }
    if (actionMap_.matches(AppAction::nextScreen, key)) { side_.nextTab(); return true; }
    if (actionMap_.matches(AppAction::shiftUp, key)) { if (runtime_) runtime_->shiftUp(); return true; }
    if (actionMap_.matches(AppAction::shiftDown, key)) { if (runtime_) runtime_->shiftDown(); return true; }
    if (actionMap_.matches(AppAction::pause, key)) { if (runtime_) runtime_->setPaused(!runtime_->paused()); return true; }
    if (actionMap_.matches(AppAction::fullscreen, key)) {
        if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
            window->setFullScreen(!window->isFullScreen());
        return true;
    }
    // The dyno's curves and runs: shows the Dyno tab, and again goes back.
    if (actionMap_.matches(AppAction::dynoStats, key)) {
        if (side_.currentTab() != ui::SidePanel::dynoTab) {
            tabBeforeDynoStats_ = side_.currentTab();
            side_.showTab(ui::SidePanel::dynoTab);
        } else {
            side_.showTab(tabBeforeDynoStats_);
        }
        return true;
    }
    if (actionMap_.matches(AppAction::moreMenu, key)) { showMoreMenu(); return true; }
    if (actionMap_.matches(AppAction::engineMenu, key)) {
        if (!runtime_ || !runtime_->dynoRunning()) topBar_.showEngineMenu();
        return true;
    }
    if (actionMap_.matches(AppAction::exhaustPreset, key)) {
        if (!physicalExhaustTopology_) applyExhaustPreset((exhaustPresetIndex_ + 1) % 5);
        return true;
    }
    if (actionMap_.matches(AppAction::layerUp, key)) { viewport_.stepLayer(1); return true; }
    if (actionMap_.matches(AppAction::layerDown, key)) { viewport_.stepLayer(-1); return true; }
    if (actionMap_.matches(AppAction::timeQuarter, key)) { if (runtime_) runtime_->setTimeScale(0.25); return true; }
    if (actionMap_.matches(AppAction::timeHalf, key)) { if (runtime_) runtime_->setTimeScale(0.5); return true; }
    if (actionMap_.matches(AppAction::timeNormal, key)) { if (runtime_) runtime_->setTimeScale(1.0); return true; }
    if (actionMap_.matches(AppAction::timeDouble, key)) { if (runtime_) runtime_->setTimeScale(2.0); return true; }
    if (actionMap_.matches(AppAction::timeQuadruple, key)) { if (runtime_) runtime_->setTimeScale(4.0); return true; }
    if (actionMap_.matches(AppAction::ignition, key)) {
        controls_.ignition.setToggleState(!controls_.ignition.getToggleState(), juce::sendNotificationSync);
        return true;
    }
    if (actionMap_.matches(AppAction::throttleIdle, key)
        || actionMap_.matches(AppAction::throttleFull, key)
        || actionMap_.matches(AppAction::throttleQuarter, key)
        || actionMap_.matches(AppAction::throttleHalf, key)) {
        updateMomentaryThrottle();
        return true;
    }
    if (actionMap_.matches(AppAction::dyno, key)) { toggleDyno(); return true; }
    if (actionMap_.matches(AppAction::dynoHold, key)) { if (runtime_) runtime_->setDynoHoldEnabled(!runtime_->dynoHoldEnabled()); return true; }
    if (actionMap_.matches(AppAction::dynoRamp, key)) { if (runtime_) runtime_->setDynoRampEnabled(!runtime_->dynoRampEnabled()); return true; }
    if (actionMap_.matches(AppAction::abSwitch, key)) { switchAbVersion(); return true; }
    if (actionMap_.matches(AppAction::cruise, key)) { if (runtime_) runtime_->toggleCruise(); return true; }
    if (actionMap_.matches(AppAction::engineBrake, key)) {
        if (!controls_.engineBrake.isVisible()) return false;
        stepEngineBrake();
        return true;
    }
    if (actionMap_.matches(AppAction::exhaustValve, key)) {
        if (!controls_.exhaustValve.isVisible()) return false;
        setExhaustValveMode(controls_.nextExhaustValveMode());
        return true;
    }
    if (actionMap_.matches(AppAction::datalog, key)) { toggleDatalog(); return true; }
    if (actionMap_.matches(AppAction::automaticGearbox, key)) {
        if (runtime_) runtime_->setAutomaticShifting(!model_.state.automaticShifting);
        return true;
    }
    if (actionMap_.matches(AppAction::clutchDecrease, key)) {
        targetClutchPressure_ = std::clamp(targetClutchPressure_ - 0.08, 0.0, 1.0);
        return true;
    }
    if (actionMap_.matches(AppAction::clutchIncrease, key)) {
        targetClutchPressure_ = std::clamp(targetClutchPressure_ + 0.08, 0.0, 1.0);
        return true;
    }
    return actionMap_.matches(AppAction::starter, key);
}

bool MainComponent::keyStateChanged(bool) {
    const auto anyThrottleDown = held(AppAction::throttleIdle) || held(AppAction::throttleQuarter)
        || held(AppAction::throttleHalf) || held(AppAction::throttleFull);
    if (anyThrottleDown || throttleKeyActive_) updateMomentaryThrottle();
    const auto starterHeld = held(AppAction::starter);
    if (!starterHeld) starterChord_ = false;
    else if (!starterKeyDown_ && juce::ModifierKeys::getCurrentModifiersRealtime().isCommandDown())
        starterChord_ = true;
    const auto down = starterHeld && !starterChord_;
    if (down != starterKeyDown_) {
        starterKeyDown_ = down;
        if (runtime_) runtime_->setStarterEngaged(down || controls_.starter.getState() == juce::Button::buttonDown);
        controls_.starter.setEngaged(down);
    }
    // The brake builds up in the UI timer (timerCallback).
    const auto brakeDown = held(AppAction::brake);
    brakeKeyDown_ = brakeDown;
    return down || brakeDown || anyThrottleDown || held(AppAction::clutchHold) || held(AppAction::nitrous)
        || (!ecuHoldsKeys() && juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown());
}

void MainComponent::focusLost(FocusChangeType) {
    // The docked tuner took the keyboard: it hands the engine's keys on.
    if (ecuTuner_ && ecuTuner_->docked() && ecuTuner_->hasKeyboardFocus(true)) return;
    releaseHeldKeys();
}

void MainComponent::focusOfChildComponentChanged(FocusChangeType) {
    // From a cell of the docked tuner to another window: focusLost is not
    // called here.
    if (ecuTuner_ && ecuTuner_->docked() && !hasKeyboardFocus(true)) releaseHeldKeys();
}

void MainComponent::releaseHeldKeys() {
    // What a key holds is let go: its release goes to the window clicked. A
    // throttle set by its slider or a preset button holds nothing and stays,
    // so an engine keeps its load while its ECU maps are edited.
    if (throttleKeyActive_) setThrottlePreset(0.0);
    throttleKeyActive_ = false;
    if (runtime_) {
        runtime_->setStarterEngaged(false);
        runtime_->setBrakePressure(0.0);
    }
    starterKeyDown_ = false;
    brakeKeyDown_ = false;
    brakeCommand_ = 0.0;
    controls_.starter.setEngaged(false);
}

void MainComponent::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) {
    // Panels that do not use the wheel themselves pass it up to here.
    adjustAudioOrSimulation(wheel.deltaY);
}

void MainComponent::timerCallback() {
    pollEngineScript();
    pollAudioVoicing();
    if (!runtime_) return;
    // A live exhaust change retires the audio's previous network here, off
    // the audio thread.
    if (audio_) audio_->collectRetiredExhaustNetworks();
    if (throttleKeyActive_) updateMomentaryThrottle();
    // A held brake builds up over ~1.1 s (~3 s with the fine key held) and
    // lets go in ~0.1 s: a key gives a progressive pedal, not an on/off one.
    const auto brakeHeld = brakeKeyDown_ || controls_.brake.isDown();
    const auto brakeRate = brakeHeld ? (actionMap_.isDown(AppAction::wheelFineThrottle) ? 0.33 : 0.9) : -10.0;
    const auto brake = std::clamp(brakeCommand_ + brakeRate / 30.0, 0.0, 1.0);
    if (brake != brakeCommand_) {
        brakeCommand_ = brake;
        runtime_->setBrakePressure(brake);
    }
    // The clutch and nitrous keys are read as they are held, not as they are
    // typed: only while this window is the active one, or the Shift that
    // selects a block of cells in the ECU tuner would declutch the engine;
    // docked, that Shift is the map's while it holds the keys.
    const auto* window = findParentComponentOfClass<juce::TopLevelWindow>();
    const auto keysHere = window == nullptr || window->isActiveWindow();
    // A message closed, or a click back from another window, can leave the
    // keyboard to nobody (or to the window's frame): the engine's keys were
    // dead until a second click.
    if (window != nullptr && keysHere && juce::Component::getNumCurrentlyModalComponents() == 0) {
        const auto* focused = juce::Component::getCurrentlyFocusedComponent();
        const auto* peer = getPeer();
        if (peer != nullptr && peer->isFocused() && (focused == nullptr || focused->isParentOf(this)))
            grabKeyboardFocus();
    }
    const auto clutchTarget = controls_.clutch.isDown()
        || (keysHere && (held(AppAction::clutchHold)
                         || (!ecuHoldsKeys() && juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown())))
        ? 0.0 : targetClutchPressure_;
    const auto slowClutch = actionMap_.isDown(AppAction::wheelFineThrottle);
    const auto clutchRate = slowClutch ? 2.2 : 12.0;
    currentClutchPressure_ += (clutchTarget - currentClutchPressure_) * (1.0 - std::exp(-clutchRate / 30.0));
    runtime_->setClutchPressure(currentClutchPressure_);
    // The nitrous kit's push button: held with its key.
    runtime_->setNitrousButton(keysHere && held(AppAction::nitrous));
    model_.state = runtime_->snapshot();
    model_.redlineRpm = displayRedlineRpm(config_, *runtime_->calibrationStore()->snapshot());
    model_.units.ambientPressureKpa = config_.ambientPressureKpa;
    syncEquipmentTables();
    if (ecuTuner_) {
        // The load the ECU read its maps at: a diesel's and a two-stroke's
        // are not their manifold pressure.
        ecuTuner_->setOperatingPoint(model_.state.rpm, model_.state.ecuMapReadout.load);
    }
    if (renderSnapshotBuilder_) {
        renderSnapshotInterpolator_.push(renderSnapshotBuilder_->build(model_.state));
        model_.renderSnapshot = renderSnapshotInterpolator_.sample(model_.state.simulationTimeSeconds);
    }
    model_.telemetry.push(model_.state);
    dataLogger_.push(model_.state);
    model_.currentRun = runtime_->currentDynoRun();
    model_.diagnostics = diagnosticFilter_.update(diagnostics_.evaluate(config_, model_.state),
        model_.state.simulationTimeSeconds);
    model_.dynoRunning = runtime_->dynoRunning();
    model_.scriptLive = scriptReloader_ != nullptr;
    model_.scriptRevision = scriptRevision_;
    model_.voicingReloadCount = voicingReloadCount_;
    refreshRuntimeHealth();
    refreshAudioView();
    collectFinishedRuns();
    const auto running = model_.dynoRunning;
    if (ecuTuner_) lockEcuTuner();
    if (fuelWindow_ && fuelWindow_->isVisible()) {
        fuelWindow_->setLocked(running);
        fuelWindow_->setConfig(config_);
    }
    if (runtime_) {
        const auto antiLag = runtime_->calibrationStore()->snapshot()->scalar(calibration::keys::antiLagEnabled);
        controls_.setAntiLag(antiLag.has_value(), antiLag.value_or(0.0) >= 0.5);
    }
    if (equipmentWindow_ && equipmentWindow_->isVisible()) {
        equipmentWindow_->setLocked(running);
        equipmentWindow_->setEngine(config_, runtime_->calibrationStore());
        equipmentWindow_->setState(model_.state);
    }
    if (passByWindow_) {
        passByWindow_->setLocked(running);
        if (passByWindow_->isVisible()) {
            passByWindow_->setEngine(config_);
            passByWindow_->setState(model_.state);
        }
        updatePassByRecording();
    }
    if (whySoundWindow_ && whySoundWindow_->isVisible()) whySoundWindow_->refresh(config_, model_.state);
    updateModified();

    // Each panel repaints only its own area; the static chrome does not
    // repaint at all unless its content changed.
    topBar_.refresh(model_, { controls_.ignition.getToggleState(), dataLogger_.recording(), abActive_ == 1,
                              datalogTooltip_ });
    controls_.refresh(model_);
    viewport_.refresh();
    pushCameraMicrophones();
    readouts_.repaint();
    side_.refresh();
    if (vehicleWindow_ && vehicleWindow_->isVisible()) vehiclePanel_.refresh();
    status_.refresh();
    if (recovery_ && juce::Time::getMillisecondCounterHiRes() >= nextRecoveryCopyMs_) copySessionEdits();
    updateStartHint();
    checkSimulation();
    if (startup_ && simulationFailureSaid_) juce::JUCEApplicationBase::quit();
    if (bench_) stepUiBench();
}

void MainComponent::stepUiBench() {
    auto& run = benchRun_;
    const auto& settings = *bench_;
    const auto now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const auto elapsed = now - run.phaseStartWall;
    const auto next = [&run, now] { ++run.phase; run.phaseStartWall = now; };
    // The tool window the scene opened: brought above the main window (which
    // stays on top for the capture) and captured instead of it.
    const auto toolWindow = [this]() -> juce::TopLevelWindow* {
        auto* main = findParentComponentOfClass<juce::TopLevelWindow>();
        for (int index = 0; index < juce::TopLevelWindow::getNumTopLevelWindows(); ++index) {
            auto* window = juce::TopLevelWindow::getTopLevelWindow(index);
            if (window != nullptr && window != main && window->isVisible() && window->isOnDesktop()
                && dynamic_cast<juce::AlertWindow*>(window) == nullptr)
                return window;
        }
        return nullptr;
    };
    switch (run.phase) {
    case 0: {
        juce::Desktop::getInstance().setGlobalScaleFactor(settings.scale);
        if (settings.engine.isNotEmpty()) {
            for (std::size_t index = 0; index < presets_.size(); ++index) {
                if (juce::String(presets_[index].config.name).containsIgnoreCase(settings.engine)) {
                    selectEngine(static_cast<int>(index));
                    break;
                }
            }
        }
        if (settings.gearbox.isNotEmpty()) {
            auto edited = config_;
            const auto scooter = settings.gearbox == "scooter";
            if (const auto style = parseShiftStyle(scooter ? "cvt" : settings.gearbox.toStdString())) {
                edited.transmission.shiftStyle = *style;
                edited.transmission.centrifugalClutch = scooter;
                (void)applyConfig(edited, false, true);
            }
        }
        if (auto* window = findParentComponentOfClass<juce::ResizableWindow>()) {
            window->setContentComponentSize(settings.width, settings.height);
            window->setTopLeftPosition(0, 0);
            window->setAlwaysOnTop(true);
        }
        static const juce::StringArray tabs { "dyno", "telemetry", "audio", "diagnostics" };
        if (tabs.contains(settings.tab)) side_.showTab(tabs.indexOf(settings.tab));
        if (settings.renderer == "2d") viewport_.forceCutaway();
        if (settings.shading.isNotEmpty()) viewport_.setXray(settings.shading != "solid");
        if (settings.shadows) viewport_.setShadows(true);
        viewport_.measureGpu();
        static const juce::StringArray layers { "all", "combustion", "mechanical", "gas" };
        if (layers.contains(settings.layer)) {
            viewport_.stepLayer(-3);
            viewport_.stepLayer(layers.indexOf(settings.layer));
        }
        controls_.ignition.setToggleState(true, juce::dontSendNotification);
        if (runtime_) {
            runtime_->setIgnitionEnabled(true);
            runtime_->setStarterEngaged(true);
        }
        next();
        break;
    }
    case 1: // cranking until it runs on its own
        if (model_.state.rpm > 500.0 || elapsed > 5.0) {
            if (runtime_) runtime_->setStarterEngaged(false);
            setThrottlePreset(settings.throttle);
            next();
        }
        break;
    case 2: // warm-up, then the tool window and the dyno
        if (elapsed >= settings.warmupSeconds) {
            if (settings.switchTo.isNotEmpty()) {
                for (std::size_t index = 0; index < presets_.size(); ++index) {
                    if (!juce::String(presets_[index].config.name).containsIgnoreCase(settings.switchTo)) continue;
                    const auto start = juce::Time::getMillisecondCounterHiRes();
                    selectEngine(static_cast<int>(index));
                    run.switchMs = juce::Time::getMillisecondCounterHiRes() - start;
                    run.switchRuntimeMs = lastLoadRuntimeMs_;
                    run.switchViewMs = lastLoadViewMs_;
                    run.switchWall = start;
                    if (runtime_) {
                        runtime_->setIgnitionEnabled(true);
                        runtime_->setStarterEngaged(true);
                    }
                    break;
                }
            }
            if (settings.open == "ecu") showEcuTuner();
            else if (settings.open == "ecu-docked") setMainLayout(ui::MainLayout::engineAndEcu);
            else if (settings.open == "ecu-alone") setMainLayout(ui::MainLayout::ecu);
            else if (settings.open == "exhaust") showExhaustDesigner();
            else if (settings.open == "fuel") showFuelWindow();
            else if (settings.open == "equipment") showEquipmentWindow();
            else if (settings.open == "passby") showPassByWindow();
            else if (settings.open == "vehicle") showVehicleWindow();
            else if (settings.open == "audio") showAudioWorkshop();
            else if (settings.open == "designer") showEngineDesigner();
            static const std::array<std::pair<const char*, render::PartRole>, 5> benchParts { {
                { "crankshaft", render::PartRole::crankshaft }, { "gearbox", render::PartRole::gearbox },
                { "turbo", render::PartRole::turbo }, { "plug", render::PartRole::sparkPlug },
                { "throttle", render::PartRole::throttlePlate } } };
            for (const auto& [name, role] : benchParts)
                if (settings.part == name) (void)viewport_.showPart(role);
            static const juce::StringArray views { "front", "side", "3/4", "exhaust", "gearbox" };
            if (views.contains(settings.view)) viewport_.showView(views.indexOf(settings.view));
            if (auto* window = toolWindow()) {
                window->setAlwaysOnTop(true);
                if (auto* main = findParentComponentOfClass<juce::TopLevelWindow>()) {
                    main->setAlwaysOnTop(false);
                    main->toBehind(window);
                }
            }
            if (settings.dyno && runtime_ && !runtime_->dynoRunning()) runtime_->startDyno();
            run.lastSampleWall = now;
            run.lastThreadCpu = ui::currentThreadCpuSeconds();
            run.lastProcessCpu = ui::processCpuSeconds();
            next();
        }
        break;
    case 3: // one sample a second
        if (run.switchMs >= 0.0 && run.switchSceneShownMs < 0.0 && !viewport_.scenePending())
            run.switchSceneShownMs = juce::Time::getMillisecondCounterHiRes() - run.switchWall;
        if (run.switchMs >= 0.0 && runtime_ && model_.state.rpm > 500.0) runtime_->setStarterEngaged(false);
        if (now - run.lastSampleWall >= 1.0) {
            const auto thread = ui::currentThreadCpuSeconds();
            const auto process = ui::processCpuSeconds();
            const auto span = now - run.lastSampleWall;
            ui::UiBenchSample sample;
            sample.wallSeconds = elapsed;
            sample.rpm = model_.state.rpm;
            sample.realtimeFactor = model_.health.realtimeFactor;
            sample.viewFps = viewport_.measuredFps();
            sample.viewRenderCpuMs = viewport_.renderCpuMs();
            sample.viewGpuMs = viewport_.renderGpuMs();
            sample.messageThreadCpuMs = (thread - run.lastThreadCpu) * 1'000.0 / span;
            sample.processCpuMs = (process - run.lastProcessCpu) * 1'000.0 / span;
            run.samples.push_back(sample);
            run.lastSampleWall = now;
            run.lastThreadCpu = thread;
            run.lastProcessCpu = process;
        }
        if (elapsed >= settings.measureSeconds) {
            static const juce::StringArray menus { "design", "tune", "test", "listen", "more" };
            if (menus.contains(settings.menu)) topBar_.openMenu(static_cast<ui::TopMenu>(menus.indexOf(settings.menu)));
            if (settings.captureMarker != juce::File()) {
                const auto scale = juce::Desktop::getInstance().getGlobalScaleFactor();
                auto* window = toolWindow();
                if (auto* main = findParentComponentOfClass<juce::TopLevelWindow>(); window != nullptr && main != nullptr)
                    main->toBehind(window);
                const auto bounds = (window != nullptr ? window->getScreenBounds() : getScreenBounds()).toFloat()
                    * scale;
                (void)settings.captureMarker.replaceWithText(
                    juce::String(juce::roundToInt(bounds.getX())) + " " + juce::String(juce::roundToInt(bounds.getY()))
                    + " " + juce::String(juce::roundToInt(bounds.getWidth())) + " "
                    + juce::String(juce::roundToInt(bounds.getHeight())));
            }
            next();
        }
        break;
    case 4: // held still for a screen capture
        if (elapsed >= (settings.captureMarker != juce::File() ? settings.captureHoldSeconds : 0.0)) {
            if (settings.output != juce::File())
                (void)settings.output.replaceWithText(
                    ui::uiBenchCsv(settings, juce::String(config_.name), run.samples)
                    + (run.switchMs < 0.0 ? juce::String()
                       : "# switch to " + juce::String(config_.name) + ": message thread "
                            + juce::String(run.switchMs, 1) + " ms (runtime " + juce::String(run.switchRuntimeMs, 1)
                            + " ms, 3-D view " + juce::String(run.switchViewMs, 1) + " ms), scene shown after "
                            + juce::String(run.switchSceneShownMs, 1) + " ms\n"));
            next();
            juce::JUCEApplicationBase::quit();
        }
        break;
    default:
        break;
    }
}

void MainComponent::pushCameraMicrophones() {
    if (!audio_) return;
    audio_->setPassByGeometry(passByMicrophone_.laneDistanceM, passByMicrophone_.microphoneHeightM,
                              passByMicrophone_.ground, passByMicrophone_.normalisedLevel);
    // A pass-by run places its own microphone: none on the camera meanwhile.
    const auto microphones = model_.state.passByPhase != 0
        ? std::optional<std::array<AcousticPoint3M, 2>> {} : viewport_.cameraMicrophones();
    const auto same = [](const auto& a, const auto& b) {
        if (a.has_value() != b.has_value()) return false;
        if (!a) return true;
        for (std::size_t index = 0; index < 2; ++index)
            if ((*a)[index].x != (*b)[index].x || (*a)[index].y != (*b)[index].y || (*a)[index].z != (*b)[index].z)
                return false;
        return true;
    };
    // A new renderer starts at the authored positions, with no placements.
    if (microphoneRenderer_ != audio_.get()) {
        microphoneRenderer_ = audio_.get();
        pushedMicrophones_.reset();
        pushedSoundSourcesVersion_ = 0;
    }
    if (pushedSoundSourcesVersion_ != viewport_.soundSourcesVersion()) {
        audio_->setSoundSources(viewport_.soundSources());
        pushedSoundSourcesVersion_ = viewport_.soundSourcesVersion();
    }
    if (audio_->passByEnabled() != viewport_.tracksideMicrophone())
        audio_->setPassByEnabled(viewport_.tracksideMicrophone());
    if (same(microphones, pushedMicrophones_)) return;
    audio_->setMicrophones(microphones);
    pushedMicrophones_ = microphones;
}

void MainComponent::paint(juce::Graphics& g) {
    g.fillAll(ui::colours::background);
}

void MainComponent::resized() {
    const auto areas = ui::mainAreas(getLocalBounds(), layout_.layout, layout_.ecuShare);
    topBar_.setBounds(areas.topBar);
    status_.setBounds(areas.status);
    controlsViewport_.setBounds(areas.controls);
    {
        // Taller than the window, the Drive panel scrolls (its scroll bar
        // takes 8 px of its width).
        const auto needed = controls_.preferredHeight();
        const auto visible = controlsViewport_.getHeight();
        const auto scrolls = needed > visible;
        controls_.setSize(ui::ControlPanel::width - (scrolls ? 8 : 0), std::max(needed, visible));
    }
    side_.setBounds(areas.side);
    readouts_.setBounds(areas.readouts);
    // Hidden, the engine view keeps its last size.
    if (!areas.viewport.isEmpty()) viewport_.setBounds(areas.viewport);
    layoutDivider_.setBounds(areas.divider);
    if (ecuTuner_ && ecuTuner_->docked() && !areas.ecu.isEmpty()) ecuTuner_->setBounds(areas.ecu);
    // Above the view's information line.
    startHint_.setBounds(viewport_.getLocalBounds().withTrimmedBottom(44)
        .removeFromBottom(ui::StartHint::height).withSizeKeepingCentre(ui::StartHint::width, ui::StartHint::height));
}
} // namespace enginelab
