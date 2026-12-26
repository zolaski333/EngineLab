#pragma once
#include <enginelab/audio/RealtimeEngineAudio.hpp>
#include <enginelab/app/ActionMap.hpp>
#include <enginelab/app/AppLog.hpp>
#include <enginelab/app/AudioWorkshopWindow.hpp>
#include <enginelab/app/ControlPanel.hpp>
#include <enginelab/app/DashboardModel.hpp>
#include <enginelab/app/DataLogViewerWindow.hpp>
#include <enginelab/app/EcuTunerWindow.hpp>
#include <enginelab/app/MainLayout.hpp>
#include <enginelab/app/EquipmentWindow.hpp>
#include <enginelab/app/FuelWindow.hpp>
#include <enginelab/app/HelpWindow.hpp>
#include <enginelab/app/OffByDefaultWindow.hpp>
#include <enginelab/app/ListeningRoomSettings.hpp>
#include <enginelab/app/PassByWindow.hpp>
#include <enginelab/app/AccuracySheetWindow.hpp>
#include <enginelab/app/WavRecorder.hpp>
#include <enginelab/app/WhySoundWindow.hpp>
#include <enginelab/app/EngineViewport.hpp>
#include <enginelab/app/EngineDesignerWindow.hpp>
#include <enginelab/app/ExhaustDesignerWindow.hpp>
#include <enginelab/app/ReadoutStrip.hpp>
#include <enginelab/app/SidePanel.hpp>
#include <enginelab/app/StatusBar.hpp>
#include <enginelab/app/TopBar.hpp>
#include <enginelab/app/StartupOptions.hpp>
#include <enginelab/app/UiBench.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/SavedEngines.hpp>
#include <enginelab/catalog/SessionRecovery.hpp>
#include <enginelab/diagnostics/EngineDiagnostics.hpp>
#include <enginelab/foundation/EngineTypes.hpp>
#include <enginelab/render/RenderSnapshot.hpp>
#include <enginelab/runtime/DataLogger.hpp>
#include <enginelab/runtime/EngineRuntime.hpp>
#include <enginelab/scripting/EngineScriptHotReloader.hpp>
#include <enginelab/serialization/EngineEditScope.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>
#include <memory>
#include <array>
#include <atomic>
#include <thread>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace enginelab {
/** Desktop presentation layer. It owns the runtime and the audio device, writes
    controls and refreshes the panels from one snapshot per UI frame. The panels
    (top bar, controls, engine view, readouts, side tabs, status bar) only read
    the shared DashboardModel. */
class MainComponent final : public juce::AudioAppComponent, public juce::FileDragAndDropTarget,
                            private juce::Timer {
public:
    MainComponent();
    ~MainComponent() override;
    void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override;
    void getNextAudioBlock(const juce::AudioSourceChannelInfo&) override;
    void releaseResources() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    bool keyStateChanged(bool isKeyDown) override;
    void focusLost(FocusChangeType cause) override;
    void focusOfChildComponentChanged(FocusChangeType cause) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    /** Quits, after asking when an engine has edits not saved (the window's
        close button, Escape, the system). */
    void requestQuit();
    /** One engine file (JSON or YAML, its ECU maps inside), ECU maps alone
        (`.ecu.json`) or an engine script dropped on the window. */
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;
private:
    /** An engine of the menu: from the catalogue (no file, no tables: it
        runs on the ones its configuration implies), or saved by the user. */
    using Preset = SavedEngine;
    /** Edits to a preset not saved yet, kept while another engine runs. */
    struct SessionEdit final {
        EngineConfig config;
        std::shared_ptr<calibration::CalibrationStore> calibration;
    };

    void timerCallback() override;
    /** The running engine's edits are kept for when it is selected again. */
    void selectEngine(int presetIndex);
    /** `calibration`: the store the new runtime reads, unless the running
        one is preserved; none for the tables the configuration implies. */
    bool applyConfig(const EngineConfig&, bool preserveScriptWatcher = false,
                     bool preserveCalibration = false,
                     std::shared_ptr<calibration::CalibrationStore> calibration = {});
    /** Replaces the running engine by a loaded one (a preset, a restored
        session edit, an import) and resets what "modified" compares with. */
    bool switchEngine(const EngineConfig&, std::shared_ptr<calibration::CalibrationStore>,
                      const std::optional<calibration::CalibrationDraft>& loadedTables);
    /** The running preset's unsaved edits, if it has any. */
    [[nodiscard]] std::optional<std::pair<std::string, SessionEdit>> unsavedEdit() const;
    /** A store holding a preset's saved tables, or none for a catalogue engine. */
    [[nodiscard]] std::shared_ptr<calibration::CalibrationStore> storeFor(const Preset&);
    /** The catalogue, then the saved engines; returns what could not be read. */
    juce::StringArray loadPresets();
    void refreshEngineChoices();
    [[nodiscard]] int presetIndexOf(const std::string& name) const noexcept;
    [[nodiscard]] std::vector<std::string> catalogueNames() const;
    /** `wanted`, or `wanted 2`, `wanted 3`...: a name no engine has. */
    [[nodiscard]] std::string freeEngineName(const std::string& wanted) const;
    void setBaseline(const EngineConfig&, const std::optional<calibration::CalibrationDraft>&);
    void updateModified();
    void saveEngine();
    void saveEngineAs();
    void confirmSaveAs(const juce::String& name);
    /** "New engine...": an engine designed from nothing (EngineDesignerWindow). */
    void showEngineDesigner();
    /** Runs and saves a designed engine; false (with a message) if its name is taken. */
    bool runDesignedEngine(const EngineConfig& designed);
    /** By value: Save passes the selected preset's own name and file, and the
        preset list changes under them (placeSavedEngine). */
    void writeSavedEngine(std::string name, std::filesystem::path file);
    void deleteSavedEngine();
    void removeSavedEngine(const std::filesystem::path& file);
    /** Any edit of the running engine: the groups it can take live
        (engineEditScope) are taken live, one after the other; anything else
        restarts it with its tables kept. Nothing changed, nothing done.
        Cylinder sizes and camshafts change at the next cycle. A wastegate
        edit moves the ECU's boost table by the same gauge step: the table
        owns the boost. */
    bool applyEngineEdit(const EngineConfig&);
    bool applyEngineEditGroups(const EngineConfig&);
    /** A spark engine whose map is held under a measured knock limit gets
        the limit measured again for a new octane, off the message thread,
        the running engine paused meanwhile (as the designer does). */
    /** Starts or stops the datalogger (Documents/EngineLab logs). */
    void toggleDatalog();
    void showDataLogViewer();
    /** The engine brake's switch, one stage up (off after the last). */
    void stepEngineBrake();
    void setExhaustValveMode(ExhaustValveMode mode);
    /** The nitrous kit's arming switch: the runtime and Drive's button. */
    void setNitrousArmed(bool armed);
    /** A kit fitted, edited or taken off from the Fuel window, taken live. */
    bool applyNitrousEdit(const NitrousConfig& kit);
    /** An edit of the camshafts only: taken by the running engine at the
        next cycle when its banks and valve controls stay
        (EngineSimulator::camshaftsReplaceable), else a restart. */
    bool applyCamshaftEdit(const EngineConfig&);
    /** An edit of config.exhaust and config.exhaustPaths only: taken by the
        running engine when it keeps the network's topology, else a restart. */
    bool applyExhaustEdit(const EngineConfig&);
    /** An edit of config.injection and config.forcedInduction only: taken by
        the running engine and its sound when the machine stays the same
        (EngineSimulator::settingsReplaceable), else a restart. */
    bool applySettingsEdit(const EngineConfig&);
    /** An edit of the intake's sizes only (runners, plenums, throttles):
        taken by the running engine and its sound when the intake keeps its
        topology (EngineSimulator::intakeReplaceable), else a restart. */
    bool applyIntakeEdit(const EngineConfig&);
    /** The camera microphone's positions to the sound, when they change or
        a new renderer plays. */
    void pushCameraMicrophones();
    std::optional<std::array<AcousticPoint3M, 2>> pushedMicrophones_;
    const void* microphoneRenderer_ { nullptr };
    std::uint64_t pushedSoundSourcesVersion_ { 0 };
    /** A bore and stroke edit (resizeCylinders()): taken by the running
        engine at the next cycle, else a restart. */
    bool applyCylinderResize(const EngineConfig&);
    /** Remeshes the running exhaust at the view's wave resolution. */
    void applyExhaustResolution();
    void showConfigEditor();
    void showConfigEditor(const juce::String& initialText);
    void showKeyBindingsEditor();
    void showAudioWorkshop();
    /** The ECU tuner in its own window. */
    void showEcuTuner();
    /** The running engine's tuner, made when first shown. */
    EcuTunerComponent& ecuTuner();
    void lockEcuTuner();
    /** Another store runs: a tuner for it, where the last one was. */
    void replaceEcuTuner();
    /** Docks the tuner under the engine view or in its place, or puts it
     *  away; saved for the next start (not by --ui-bench). */
    void setMainLayout(ui::MainLayout layout);
    /** The docked tuner's map holds its keys: they do not drive the engine. */
    [[nodiscard]] bool ecuHoldsKeys() const noexcept;
    /** An action's key is held, and is the engine's now. */
    [[nodiscard]] bool held(AppAction action) const;
    /** Lets go of what the keyboard holds (throttle, starter, brake). */
    void releaseHeldKeys();
    /** Fits VTEC cams to the running engine (the tuner's VTEC button), live:
     *  they start on the low cam. */
    void fitVtecCamsToEngine();
    /** Puts the running tables' equipment settings in step with the engine
     *  (calibration::syncEquipmentSettings): VTEC with its cams, a turbo's
     *  boost target, overboost cut and anti-lag with the turbo, whatever
     *  fitted or removed them (the inspector, the tuner, A/B, a loaded table). */
    void syncEquipmentTables();
    void showExhaustDesigner();
    void showFuelWindow();
    /** Every optional part: nitrous, the active valve, VTEC, launch control. */
    void showEquipmentWindow();
    /** Every feature a new engine has off, read-only (OffByDefaultFeatures.hpp). */
    void showOffByDefaultWindow();
    /** A pass-by run: the car, a scripted driver and a trackside microphone. */
    void showPassByWindow();
    /** Each catalogue engine against its maker (assets/accuracy-sheet.csv). */
    void showAccuracySheet();
    /** The user guide shipped beside the program, or the version, the licence
        and the third-party notices. */
    void showUserGuide();
    void showAbout();
    void openUserFolder();
    void updateStartHint();
    void startPassByRun(const PassByRunSettings& settings, bool record);
    void stopPassByRun();
    /** Closes the run's WAV file once the run is over and its sound has
     *  reached the microphone; says where it is. */
    void updatePassByRecording();
    /** The vehicle's figures, in their own window. */
    void showVehicleWindow();
    /** A line in the 3-D view's inspector and in the Fuel window. */
    void setEditStatus(const juce::String&);
    void showMoreMenu();
    [[nodiscard]] ui::MenuState menuState() const;
    void showTopMenu(ui::TopMenu, juce::Component& anchor);
    void runMenuCommand(const juce::String& id);
    /** `--ui-bench` (UiBench.hpp): the scripted scene, one step per tick. */
    void stepUiBench();
    std::optional<ui::UiBenchSettings> bench_;
    struct BenchRun final {
        int phase { 0 };
        double phaseStartWall { 0.0 };
        double lastSampleWall { 0.0 };
        double lastThreadCpu { 0.0 };
        double lastProcessCpu { 0.0 };
        std::vector<ui::UiBenchSample> samples;
        /** --switch-to: wall ms the switch held the message thread, of it the
            new runtime's construction, and from the switch to the new scene
            shown; negative until measured. */
        double switchMs { -1.0 };
        double switchRuntimeMs { -1.0 };
        double switchViewMs { -1.0 };
        double switchSceneShownMs { -1.0 };
        double switchWall { 0.0 };
    } benchRun_;
    /** Wall ms the last engine load spent building its runtime and handing
        the engine to the 3-D view (read by --ui-bench --switch-to). */
    double lastLoadRuntimeMs_ { 0.0 };
    double lastLoadViewMs_ { 0.0 };
    /** Repaints every panel after the display units changed. */
    void unitsChanged();
    void startEngineScriptWatcher(const std::filesystem::path&);
    void stopEngineScriptWatcher() noexcept;
    void pollEngineScript();
    void pollAudioVoicing();
    void adoptAudioVoicing(const AudioVoicingConfig&);
    void importEngine();
    /** Runs an engine file or script, from Import or a drop. */
    void openEngineFile(const juce::File&);
    /** Loads ECU maps into the running engine, from a drop. */
    void openCalibrationFile(const juce::File&);
    /** Whether the running engine differs from the engine as it was loaded. */
    [[nodiscard]] bool runningEngineModified() const;
    /** Runs `then` now when `lost` is empty, otherwise once the user agrees
        to lose the edits `lost` names. */
    void confirmReplacing(const juce::String& lost, std::function<void()> then);
    void exportEngine();
    void exportDynoCsv();
    void showError(const juce::String& title, const juce::String& message);
    /** `--startup-report` (StartupOptions.hpp): the scripted start. */
    void runStartupReport();
    /** The engine as it is on disk again, after asking when it has edits. */
    void reloadEngine();
    void reloadEngineNow();
    /** Unsaved edits are copied to a file every `recoveryPeriodSeconds_`
        while the program runs, and offered back after a session that did
        not quit (SessionRecovery.hpp). Each running EngineLab has its own
        file in the folder. */
    void startSessionRecovery(const juce::File& folder);
    void copySessionEdits(std::vector<std::filesystem::path> replaced = {});
    void offerSessionRecovery();
    void answerSessionRecovery(bool restore);
    void collectFinishedRuns();
    void selectRun(int runIndex);
    void ensureDynoPresentation(const DynoRun&, std::size_t paletteIndex);
    [[nodiscard]] DynoCurvePresentation* selectedPresentation();
    void setThrottlePreset(double value);
    void updateMomentaryThrottle();
    void toggleDyno();
    void applyExhaustPreset(int presetIndex);
    void updateAudioControlAvailability();
    void configureImpulseResponse();
    /** The listening room (ListeningRoom), applied to the running sound;
        `withImpulse` hands it the decoded file too (a new engine, a new file). */
    void applyListeningRoom(bool withImpulse);
    /** Decodes the room's file (the message thread, never the audio one). */
    [[nodiscard]] bool loadListeningRoomFile(const juce::File& file);
    void addListeningRoomMenu(juce::PopupMenu& menu);
    void chooseListeningRoomFile();
    void refreshKeyCaps();
    void refreshAudioView();
    void refreshRuntimeHealth();
    [[nodiscard]] bool wheelModifierDown() const noexcept;
    [[nodiscard]] OfflineAudioMix currentAudioMix() const noexcept;
    void applyAudioWorkshopMix(
        const OfflineAudioMix& baseMix,
        const OfflineAudioMix& effectiveMix);
    void syncAudioWorkshopMix();
    void adjustAudioOrSimulation(double wheelDelta);

    std::vector<Preset> presets_;
    /** By preset name. */
    std::map<std::string, SessionEdit> sessionEdits_;
    std::optional<ui::StartupOptions> startup_;
    void openLog();
    void log(const juce::String& line) { if (log_) log_->write(line); }
    /** The simulation stopped by itself: said once, the program goes on. */
    void checkSimulation();
    [[nodiscard]] juce::String incidentNotice() const;
    void writeStartupReport();
    std::unique_ptr<AppLog> log_;
    bool simulationFailureSaid_ { false };
    bool graphicsLogged_ { false };
    std::size_t recoveredCount_ { 0 };
    /** Held while this program runs: its file is not an ended session's. */
    std::unique_ptr<juce::InterProcessLock> recoveryLock_;
    std::unique_ptr<SessionRecoveryWriter> recovery_;
    double recoveryPeriodSeconds_ { 30.0 };
    double nextRecoveryCopyMs_ { 0.0 };
    /** What ended sessions left, until the user answers; no copy is written
        meanwhile, so an unanswered offer is made again. */
    std::vector<RecoveredEdit> recoveredEdits_;
    std::vector<std::filesystem::path> recoveredFiles_;
    juce::StringArray recoveryErrors_;
    bool recoveryPending_ { false };
    /** One A/B version of the running engine: its configuration and its
        ECU tables. */
    struct AbVersion final {
        EngineConfig config;
        std::shared_ptr<const calibration::CalibrationSnapshot> tables;
    };
    /** The one not running is kept here; empty until first switched to. */
    std::array<std::optional<AbVersion>, 2> abVersions_;
    std::size_t abActive_ { 0 };
    /** The datalog lamp's tooltip: where the log goes, or went. */
    juce::String datalogTooltip_;
    /** Runs the other A/B version: live where the edit allows, instantly. */
    void switchAbVersion();
    void resetAbVersions();
    /** The running engine as it was loaded. */
    EngineBaseline baseline_;
    bool configChanged_ { true };
    bool configModified_ { false };
    bool calibrationModified_ { false };
    std::shared_ptr<const calibration::CalibrationSnapshot> seenCalibration_;
    /** The table revision syncEquipmentTables last tried to complete. */
    std::optional<std::uint64_t> equipmentSyncAttemptedRevision_;
    std::filesystem::path catalogRoot_;
    EngineConfig config_;
    int selectedPresetIndex_ { -1 };
    std::unique_ptr<EngineRuntime> runtime_;
    std::unique_ptr<RealtimeEngineAudio> audio_;
    EngineDiagnostics diagnostics_;
    /** What of diagnostics_ the dashboard shows: a reading that holds. */
    DiagnosticFilter diagnosticFilter_;
    ActionMap actionMap_;
    JsonEngineSerializer jsonSerializer_;
    DashboardModel model_ { config_ };
    std::unique_ptr<RenderSnapshotBuilder> renderSnapshotBuilder_;
    RenderSnapshotInterpolator renderSnapshotInterpolator_;
    std::shared_ptr<DynoRunArchive> dynoArchive_ {
        std::make_shared<DynoRunArchive>() };
    DataLogger dataLogger_;
    std::uint64_t visibleDynoArchiveRevision_ {
        std::numeric_limits<std::uint64_t>::max() };
    bool starterKeyDown_ { false };
    /** The starter key went down with Ctrl held (Ctrl+S saves): it does not
        crank until released. */
    bool starterChord_ { false };
    bool quitDialogOpen_ { false };
    bool replaceDialogOpen_ { false };
    /** The engines whose edits are not saved: the running one and those kept
        from earlier in the session. */
    [[nodiscard]] juce::StringArray unsavedEngineNames() const;
    bool brakeKeyDown_ { false };
    /** The brake pressure sent to the runtime: it builds up while the brake
        key or button is held and lets go at once. */
    double brakeCommand_ { 0.0 };
    bool throttleKeyActive_ { false };
    double targetClutchPressure_ { 1.0 };
    double currentClutchPressure_ { 1.0 };
    /** The side tab the dyno-statistics key (I) returns to (audit UA-09). */
    int tabBeforeDynoStats_ { ui::SidePanel::telemetryTab };
    double audioVolume_ { 1.0 };
    double audioConvolution_ { 0.45 };
    double highFrequencyGain_ { 1.0 };
    double lowFrequencyGain_ { 1.0 };
    double lowFrequencyNoise_ { 0.35 };
    double highFrequencyNoise_ { 0.35 };
    double combustionGain_ { 1.0 };
    double exhaustGain_ { 1.0 };
    double intakeGain_ { 0.85 };
    double mechanicalGain_ { 0.0 };
    double stereoWidth_ { 1.0 };
    double outletJetGain_ { 1.0 };
    double saturationDrive_ { 0.0 };
    AudioSaturationPlacement saturationPlacement_ {
        AudioSaturationPlacement::postShelf
    };
    AudioMonitorMode audioMonitorMode_ {
        AudioMonitorMode::physicalReference
    };
    int exhaustPresetIndex_ { 0 };
    bool physicalExhaustTopology_ { false };
    bool physicalIntakeTopology_ { false };
    bool structuralRadiationActive_ { false };
    bool forcedInductionAcousticsActive_ { false };
    bool impulseResponseAvailable_ { false };
    bool impulseResponseLoadError_ { false };
    juce::String impulseResponseStatus_ { "IR free field" };
    std::unique_ptr<juce::FileChooser> fileChooser_;
    ui::ListeningRoomSettings listeningRoom_;
    /** The decoded room, kept to hand to each new engine's audio. */
    std::optional<ListeningRoomImpulse> listeningRoomImpulse_;
    /** Why the saved file did not load, for the menu; empty when it did. */
    juce::String listeningRoomError_;
    std::unique_ptr<juce::AlertWindow> configEditor_;
    std::unique_ptr<juce::AlertWindow> keyBindingsEditor_;
    std::unique_ptr<juce::AlertWindow> saveDialog_;
    std::unique_ptr<EngineDesignerWindow> engineDesignerWindow_;
    /** Docked in this window or shown by ecuTunerWindow_ (reset first). */
    std::unique_ptr<EcuTunerComponent> ecuTuner_;
    std::unique_ptr<EcuTunerWindow> ecuTunerWindow_;
    ui::LayoutSettings layout_;
    ui::LayoutDivider layoutDivider_;
    std::unique_ptr<ExhaustDesignerWindow> exhaustDesignerWindow_;
    std::unique_ptr<FuelWindow> fuelWindow_;
    std::unique_ptr<EquipmentWindow> equipmentWindow_;
    std::unique_ptr<OffByDefaultWindow> offByDefaultWindow_;
    std::unique_ptr<PassByWindow> passByWindow_;
    std::unique_ptr<ui::DataLogViewerWindow> dataLogViewerWindow_;
    std::unique_ptr<AccuracySheetWindow> accuracySheetWindow_;
    std::unique_ptr<WhySoundWindow> whySoundWindow_;
    std::unique_ptr<HelpWindow> helpWindow_;
    /** On the engine view until an engine has once run on this computer. */
    ui::StartHint startHint_;
    int ticksRunning_ { 0 };
    PassByMicrophoneChoice passByMicrophone_ {};
    /** What the speakers play during a run, to a WAV file (getNextAudioBlock). */
    WavRecorder passByRecorder_;
    std::atomic<double> outputSampleRateHz_ { 0.0 };
    /** When the run is over, the file closes this much later (ms, 0: not
     *  over): the far end's sound is still on its way. */
    double passByRecordingCloseAtMs_ { 0.0 };
    /** Shows `vehiclePanel_` (not owned: reset before it in the destructor). */
    std::unique_ptr<juce::DocumentWindow> vehicleWindow_;
    std::vector<FuelPreset> fuelPresets_;
    std::unique_ptr<AudioWorkshopWindow> audioWorkshopWindow_;
    std::unique_ptr<scripting::EngineScriptHotReloader> scriptReloader_;
    std::uint64_t scriptRevision_ {};
    std::uint64_t scriptAttempt_ {};
    std::filesystem::file_time_type voicingRevision_ {
        std::filesystem::file_time_type::min()
    };
    std::uint32_t voicingPollTicks_ {};
    std::uint64_t voicingReloadCount_ {};

    ui::TopBar topBar_;
    ui::ControlPanel controls_;
    /** Scrolls the Drive panel when the window is shorter than it. */
    juce::Viewport controlsViewport_;
    ui::EngineViewport viewport_ { model_ };
    ui::ReadoutStrip readouts_ { model_ };
    ui::SidePanel side_ { model_, [this] { return wheelModifierDown(); } };
    ui::StatusBar status_ { model_ };
    ui::VehiclePanel vehiclePanel_ { model_ };
    juce::TooltipWindow tooltipWindow_ { this, 650 };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
} // namespace enginelab
