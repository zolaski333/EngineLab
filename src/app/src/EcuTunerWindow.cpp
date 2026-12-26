#include <enginelab/app/EcuTunerWindow.hpp>
#include <enginelab/foundation/PathText.hpp>
#include <enginelab/app/Theme.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <variant>

namespace enginelab {
namespace {

/** The calibration file as std::filesystem sees it: a narrow string is the
 *  ANSI code page on Windows, and an accented path was never watched (audit
 *  DR-05). */
[[nodiscard]] std::filesystem::path watchedPath(const juce::File& file) {
#if defined(_WIN32)
    return std::filesystem::path(file.getFullPathName().toWideCharPointer());
#else
    return std::filesystem::path(file.getFullPathName().toRawUTF8());
#endif
}

[[nodiscard]] juce::String utf8(std::string_view value) {
    return juce::String::fromUTF8(value.data(), static_cast<int>(value.size()));
}

[[nodiscard]] juce::String number(double value, int precision) {
    return juce::String(value, std::clamp(precision, 0, 9));
}

[[nodiscard]] juce::Colour cellColour(double value, double minimum, double maximum) {
    const auto span = std::max(1.0e-9, maximum - minimum);
    const auto amount = static_cast<float>(std::clamp((value - minimum) / span, 0.0, 1.0));
    return juce::Colour::fromHSV(0.58F - amount * 0.55F, 0.52F, 0.32F + amount * 0.23F, 1.0F);
}

[[nodiscard]] bool parseFinite(const juce::String& text, double& value) {
    try {
        std::size_t consumed = 0;
        const auto source = text.trim().toStdString();
        value = std::stod(source, &consumed);
        return consumed == source.size() && std::isfinite(value);
    } catch (...) {
        return false;
    }
}

/** A character a cell's number is typed with (a decimal comma too). */
[[nodiscard]] bool numberCharacter(juce::juce_wchar character) noexcept {
    return (character >= '0' && character <= '9') || character == '.' || character == ',' || character == '-';
}

} // namespace

EcuTunerComponent::EcuTunerComponent(
    std::shared_ptr<calibration::CalibrationStore> store)
    : store_(store ? std::move(store) : std::make_shared<calibration::CalibrationStore>()),
      hotReloader_(std::make_unique<calibration::CalibrationFileHotReloader>(*store_)) {
    setOpaque(true);
    setWantsKeyboardFocus(true);
    writeClipboard = [](const juce::String& text) { juce::SystemClipboard::copyTextToClipboard(text); };
    readClipboard = [] { return juce::SystemClipboard::getTextFromClipboard(); };
    tabs_.onChange = [this](int index) { chooseTab(index); };
    loadButton_.onClick = [this] { chooseCalibrationToLoad(); };
    saveButton_.onClick = [this] { chooseCalibrationToSave(); };
    moreButton_.onClick = [this] { showMoreMenu(); };
    moreButton_.setTooltip("Load, save and reload the tables; this map as CSV; what a moved breakpoint does; the "
                           "operating point's trace; the VTEC and anti-lag switches.");
    rowsButton_.onClick = [this] { setAllRowsShown(!allRowsShown_); };
    // The tuner moves to another window here: after the click is over.
    placementButton_.onClick = [this] {
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<EcuTunerComponent>(this)] {
            if (!safe || !safe->onPlacement) return;
            const auto place = safe->onPlacement;
            place();
        });
    };
    setDocked(false);
    compareButton_.setTooltip("Compares the map with its original (as the tuner first opened it, or as last loaded) "
                              "or with another calibration file: each cell is tinted by its difference, warm above, "
                              "cool below, and shows it.");
    compareButton_.onClick = [this] { showCompareMenu(); };
    viewButton_.setTooltip("The map as its cells with its surface beside them (3-D: drag to turn, click to select "
                           "a cell), its cells alone, its curves (one line a load against speed) or its surface "
                           "alone.");
    viewButton_.onClick = [this] { showViewMenu(); };
    addChildComponent(mapView_);
    showWarning = [this](const juce::String& title, const juce::String& message) {
        ui::showMessage(this, juce::MessageBoxIconType::WarningIcon, title, message);
    };
    vtecButton_.onClick = [this] { pressVtecButton(); };
    antiLagButton_.onClick = [this] { pressAntiLagButton(); };
    antiLagButton_.setTooltip("Anti-lag: with your foot off, the throttle held open, a late spark and a share of the "
                              "sparks cut, fuel kept: the manifold burns it and the turbo keeps spinning. All its "
                              "settings are on the Anti-lag tab.");
    vtecButton_.setTooltip("VTEC: the ECU's switch over the high cam. All its settings are on the VTEC tab.");
    using calibration::CellOperation;
    const auto step = [this] {
        const auto* entry = draft_.find(toolEntryId());
        return entry != nullptr ? calibration::cellStep(calibration::metadataOf(*entry)) : 0.0;
    };
    stepDownButton_.onClick = [this, step] { applyTool(CellOperation::add, -step()); };
    stepUpButton_.onClick = [this, step] { applyTool(CellOperation::add, step()); };
    percentDownButton_.onClick = [this] { applyTool(CellOperation::scalePercent, -5.0); };
    percentUpButton_.onClick = [this] { applyTool(CellOperation::scalePercent, 5.0); };
    smoothButton_.onClick = [this] { applyTool(CellOperation::smooth, 0.0); };
    amountField_.setName("amount");
    amountField_.setJustification(juce::Justification::centred);
    amountField_.setTextToShowWhenEmpty("value", ui::colours::muted);
    amountField_.setTooltip("A number for the selected cells: Set (or Enter) sets them to it, Add adds it, % scales "
                            "them by it in percent (-10 takes a tenth off). Typed as the cells read.");
    amountField_.onReturnKey = [this] { applyAmount(CellOperation::set); };
    amountField_.addKeyListener(&amountKeys_);
    // In a box of its own: the tuner's direct text editors are its cells.
    amountBox_.addAndMakeVisible(amountField_);
    setButton_.setTooltip("Sets every selected cell to the number beside it.");
    addButton_.setTooltip("Adds the number beside it to every selected cell (a negative one takes it off).");
    scaleButton_.setTooltip("Scales every selected cell by the number beside it, in percent.");
    setButton_.onClick = [this] { applyAmount(CellOperation::set); };
    addButton_.onClick = [this] { applyAmount(CellOperation::add); };
    scaleButton_.onClick = [this] { applyAmount(CellOperation::scalePercent); };
    interpolateButton_.onClick = [this] { applyTool(CellOperation::interpolate, 0.0); };
    undoButton_.onClick = [this] { stepHistory(true); };
    redoButton_.onClick = [this] { stepHistory(false); };
    statusLabel_.setColour(juce::Label::textColourId, ui::colours::ok);
    descriptionLabel_.setColour(juce::Label::textColourId, ui::colours::muted);
    descriptionLabel_.setFont(juce::FontOptions(12.0F));
    selectionLabel_.setColour(juce::Label::textColourId, ui::colours::label);
    selectionLabel_.setFont(juce::FontOptions(12.0F));
    nowLabel_.setColour(juce::Label::textColourId, ui::colours::text);
    nowLabel_.setFont(juce::FontOptions(13.5F));
    nowLabel_.setMinimumHorizontalScale(0.85F);
    dynoLabel_.setFont(juce::FontOptions(13.5F, juce::Font::bold));
    dynoLabel_.setMinimumHorizontalScale(0.85F);
    dynoLabel_.setJustificationType(juce::Justification::centredRight);
    addChildComponent(dynoLabel_);
    const std::array<juce::Component*, 21> components {
        &tabs_, &loadButton_, &saveButton_, &moreButton_, &statusLabel_, &nowLabel_,
        &descriptionLabel_, &stepDownButton_, &stepUpButton_, &percentDownButton_, &percentUpButton_,
        &smoothButton_, &interpolateButton_, &amountBox_, &setButton_, &addButton_, &scaleButton_, &undoButton_,
        &redoButton_, &selectionLabel_, &compareButton_
    };
    for (auto* component : components)
        addAndMakeVisible(*component);
    addChildComponent(vtecButton_);
    addChildComponent(antiLagButton_);
    addChildComponent(viewButton_);
    addChildComponent(rowsButton_);
    addChildComponent(placementButton_);
    reloadFromSnapshot(false);
    original_ = draft_;
    startTimerHz(10);
}

EcuTunerComponent::~EcuTunerComponent() {
    stopTimer();
    rebuilding_ = true;
    for (auto& editor : valueEditors_) {
        editor->onReturnKey = nullptr;
        editor->onFocusLost = nullptr;
    }
    // Destroy editors while their callbacks' backing state still exists. JUCE
    // may emit focus-loss notifications during component teardown.
    valueEditors_.clear();
}

void EcuTunerComponent::setOperatingPoint(double rpm, double normalizedLoad) {
    const auto nextRpm = std::isfinite(rpm) ? std::max(0.0, rpm) : 0.0;
    const auto nextLoad = std::isfinite(normalizedLoad)
        ? std::clamp(normalizedLoad, calibration::ecuLimits::minimumNormalizedLoad,
                     calibration::ecuLimits::maximumNormalizedLoad)
        : 0.0;
    if (std::abs(nextRpm - operatingRpm_) < 1.0 && std::abs(nextLoad - operatingLoad_) < 0.002) return;
    operatingRpm_ = nextRpm;
    operatingLoad_ = nextLoad;
    // Only what shows it is drawn again: this runs with the display.
    const auto traced = traceArea();
    trace_.emplace_back(nextRpm, nextLoad);
    while (trace_.size() > traceCapacity) trace_.pop_front();
    if (nextLoad > highestLoadSeen_) {
        highestLoadSeen_ = nextLoad;
        if (updateShownRows()) resized();
    }
    updateActiveCellHighlight();
    repaint(traced.getUnion(traceArea()));
    repaint(operatingTextArea());
    mapView_.repaint();
}

juce::Rectangle<int> EcuTunerComponent::traceArea() const {
    if (!traceShown_ || !cellsShown()) return {};
    juce::Rectangle<float> area;
    for (const auto& [rpm, load] : trace_) {
        const auto point = traceAt(rpm, load);
        if (!point) return {};
        const auto dot = juce::Rectangle<float>(30.0F, 30.0F).withCentre(*point);
        area = area.isEmpty() ? dot : area.getUnion(dot);
    }
    return area.getSmallestIntegerContainer();
}

juce::Rectangle<int> EcuTunerComponent::operatingTextArea() const {
    return compact() ? juce::Rectangle<int>(getWidth() - 132, getHeight() - 22, 126, 18)
                     : juce::Rectangle<int>(getWidth() - 162, 75, 150, 18);
}

void EcuTunerComponent::setLoadCeiling(std::function<double(const calibration::CalibrationDraft&)> ceiling) {
    loadCeiling_ = std::move(ceiling);
    if (updateShownRows()) resized();
}

void EcuTunerComponent::setAllRowsShown(bool shown) {
    if (allRowsShown_ == shown) return;
    commitPending();
    allRowsShown_ = shown;
    if (updateShownRows()) resized();
    updateToolState();
}

std::size_t EcuTunerComponent::shownCells() const noexcept {
    return cellIds_.empty() ? std::min(valueEditors_.size(), shownRows_ * std::max<std::size_t>(1, xCount_))
                            : valueEditors_.size();
}

bool EcuTunerComponent::updateShownRows() {
    reachedRows_ = yCount_;
    const auto* entry = cellIds_.empty() ? draft_.find(selectedCalibrationId().toStdString()) : nullptr;
    const auto* table = entry != nullptr ? std::get_if<calibration::CalibrationTable2D>(entry) : nullptr;
    if (loadCeiling_ && table != nullptr
        && table->yAxis.metadata.quantity == calibration::AxisQuantity::normalizedLoad) {
        const auto& loads = table->yAxis.breakpoints;
        const auto highest = std::max(loadCeiling_(draft_), highestLoadSeen_);
        // The ECU reads between two rows: the first one over the highest load
        // still counts.
        const auto over = std::find_if(loads.begin(), loads.end(), [highest](double load) { return load >= highest; });
        if (over != loads.end())
            reachedRows_ = std::min(yCount_, static_cast<std::size_t>(std::distance(loads.begin(), over)) + 1);
    }
    const auto rows = allRowsShown_ ? yCount_ : reachedRows_;
    const auto changed = rows != shownRows_;
    shownRows_ = rows;
    if (!mapPage()) return changed;
    // What is folded away is not left selected.
    const auto cells = shownCells();
    std::erase_if(selection_, [cells](std::size_t index) { return index >= cells; });
    if (selectionCursor_ >= cells) selectionCursor_ = selection_.empty() ? 0 : selection_.back();
    if (selectionAnchor_ >= cells) selectionAnchor_ = selectionCursor_;
    const auto unreached = static_cast<int>(unreachedRows());
    rowsButton_.setButtonText(allRowsShown_ ? "Fold rows" : "+" + juce::String(unreached)
                                                                + (unreached == 1 ? " row" : " rows"));
    rowsButton_.setTooltip(allRowsShown_
        ? "Folds away the load rows this engine does not reach."
        : "The load rows this engine does not reach, folded away: show them. They come back by themselves when it "
          "does reach them.");
    return changed;
}

void EcuTunerComponent::updateAppliedText(bool now) {
    // Read, not watched: five times a second.
    const auto time = juce::Time::getMillisecondCounter();
    if (!now && time - appliedAtMs_ < 200U) return;
    appliedAtMs_ = time;
    updateDynoText();
    auto text = explainApplied ? utf8(explainApplied(selectedCalibrationId().toStdString())) : juce::String {};
    // In the narrow form it shares its place with the description, and with
    // the comparison's summary.
    if (compact() && !descriptionLabel_.isVisible() && (text.isEmpty() || comparing()))
        text = descriptionLabel_.getText();
    if (text == nowLabel_.getText()) return;
    nowLabel_.setText(text, juce::dontSendNotification);
    nowLabel_.setTooltip(text);
}

void EcuTunerComponent::updateDynoText() {
    const auto line = describeDyno ? describeDyno() : DynoLine {};
    dynoLabel_.setColour(juce::Label::textColourId, line.colour);
    if (line.text == dynoLabel_.getText()) return;
    dynoLabel_.setText(line.text, juce::dontSendNotification);
    dynoLabel_.setTooltip(line.text);
    placeAppliedLine();
}

void EcuTunerComponent::placeAppliedLine() {
    auto row = appliedRow_;
    const auto text = dynoLabel_.getText();
    dynoLabel_.setVisible(text.isNotEmpty());
    if (dynoLabel_.isVisible()) {
        const auto wanted = juce::GlyphArrangement::getStringWidthInt(dynoLabel_.getFont(), text) + 12;
        dynoLabel_.setBounds(row.removeFromRight(std::min(wanted, row.getWidth() * 3 / 5)));
    }
    nowLabel_.setBounds(row);
}

void EcuTunerComponent::setFuel(const std::string& name, double stoichiometricAirFuelRatio, bool diesel) {
    const auto scale = diesel || !(stoichiometricAirFuelRatio > 0.0)
        ? 1.0 : stoichiometricAirFuelRatio / calibration::ecuLimits::petrolStoichiometricAirFuelRatio;
    const auto fuelAfr = !diesel && scale > 0.0;
    if (scale == afrDisplayScale_ && name == fuelName_ && fuelAfr == fuelAfr_) return;
    afrDisplayScale_ = scale;
    fuelName_ = name;
    fuelAfr_ = fuelAfr;
    if (!rebuilding_) rebuildCells();
}

double EcuTunerComponent::displayScaleOf(const std::string& id) const noexcept {
    return fuelAfr_ && id == calibration::keys::targetAirFuelRatio ? afrDisplayScale_ : 1.0;
}

void EcuTunerComponent::setVtecFittable(bool fittable) {
    if (vtecFittable_ == fittable) return;
    vtecFittable_ = fittable;
    updateVtecButton();
}

void EcuTunerComponent::updateVtecButton() {
    const auto* entry = draft_.find(calibration::keys::vtecEnabled);
    const auto* setting = entry != nullptr ? std::get_if<calibration::ScalarCalibration>(entry) : nullptr;
    const auto on = setting != nullptr && setting->value >= 0.5;
    vtecButton_.setButtonText(setting != nullptr ? (on ? "VTEC on" : "VTEC off") : "Fit VTEC cams");
    vtecButton_.setColour(juce::TextButton::buttonColourId,
                          on ? ui::colours::accentDeep : ui::colours::panelRaised);
    vtecButton_.setEnabled(!sessionLocked_);
    if (const auto offered = setting != nullptr || vtecFittable_; offered != vtecOffered_) {
        vtecOffered_ = offered;
        resized();
    }
}

void EcuTunerComponent::updateAntiLagButton() {
    const auto* entry = draft_.find(calibration::keys::antiLagEnabled);
    const auto* setting = entry != nullptr ? std::get_if<calibration::ScalarCalibration>(entry) : nullptr;
    const auto on = setting != nullptr && setting->value >= 0.5;
    antiLagButton_.setButtonText(on ? "Anti-lag on" : "Anti-lag off");
    antiLagButton_.setColour(juce::TextButton::buttonColourId,
                             on ? ui::colours::accentDeep : ui::colours::panelRaised);
    antiLagButton_.setEnabled(!sessionLocked_);
    if (antiLagOffered_ != (setting != nullptr)) {
        antiLagOffered_ = setting != nullptr;
        resized();
    }
}

void EcuTunerComponent::pressAntiLagButton() {
    if (sessionLocked_) return;
    const auto* current = draft_.find(calibration::keys::antiLagEnabled);
    if (current == nullptr) return;
    auto edited = *current;
    auto* setting = std::get_if<calibration::ScalarCalibration>(&edited);
    if (setting == nullptr) return;
    setting->value = setting->value >= 0.5 ? 0.0 : 1.0;
    const auto previous = *current;
    if (publishEdit(std::move(edited), previous)) rebuildCells();
}

void EcuTunerComponent::pressVtecButton() {
    if (sessionLocked_) return;
    const auto* current = draft_.find(calibration::keys::vtecEnabled);
    if (current == nullptr) {
        if (vtecFittable_ && onFitVtecCams) onFitVtecCams();
        return;
    }
    auto edited = *current;
    auto* setting = std::get_if<calibration::ScalarCalibration>(&edited);
    if (setting == nullptr) return;
    setting->value = setting->value >= 0.5 ? 0.0 : 1.0;
    const auto previous = *current;
    if (publishEdit(std::move(edited), previous)) rebuildCells();
}

void EcuTunerComponent::setSessionLocked(bool locked) {
    if (sessionLocked_ == locked) return;
    sessionLocked_ = locked;
    loadButton_.setEnabled(!locked);
    if (!locked) {
        reloadFromSnapshot();
        return;
    }
    for (auto& editor : valueEditors_)
        editor->setReadOnly(locked);
    for (auto* labels : { &xLabels_, &yLabels_ })
        for (auto& label : *labels) label->setEditable(false, false, false);
    updateToolState();
    statusLabel_.setText(locked
        ? utf8("Dyno sweep · revision ") + juce::String(baseRevision_)
            + utf8(" pinned, editing locked")
        : "Revision " + juce::String(baseRevision_) + utf8("  ·  live mode"),
        juce::dontSendNotification);
}

juce::String EcuTunerComponent::selectedCalibrationId() const {
    const auto* page = selectedPage();
    return page != nullptr ? utf8(page->id) : juce::String {};
}

const EcuTunerComponent::Page* EcuTunerComponent::selectedPage() const {
    return pageIndex_ < pages_.size() ? &pages_[pageIndex_] : nullptr;
}

std::string EcuTunerComponent::entryIdOfCell(std::size_t valueIndex) const {
    if (!cellIds_.empty()) return valueIndex < cellIds_.size() ? cellIds_[valueIndex] : std::string {};
    return selectedCalibrationId().toStdString();
}

std::string EcuTunerComponent::toolEntryId() const {
    if (cellIds_.empty()) return selectedCalibrationId().toStdString();
    return selection_.empty() ? std::string {} : entryIdOfCell(selection_.front());
}

void EcuTunerComponent::selectPageOf(const std::string& entryId) {
    for (std::size_t index = 0; index < pages_.size(); ++index) {
        const auto& members = pages_[index].members;
        if (pages_[index].id != entryId && std::find(members.begin(), members.end(), entryId) == members.end())
            continue;
        if (pageIndex_ != index) {
            pageIndex_ = index;
            selection_.clear();
        }
        return;
    }
}

void EcuTunerComponent::choosePage(std::size_t index) {
    if (index >= pages_.size() || index == pageIndex_) return;
    commitPending();
    pageIndex_ = index;
    selection_.clear();
    rebuildCells();
}

void EcuTunerComponent::chooseTab(int index) {
    if (index < 0) return;
    if (static_cast<std::size_t>(index) < tabbedPages_) {
        choosePage(static_cast<std::size_t>(index));
        return;
    }
    // Its tab is not a page: the one shown stays selected.
    tabs_.setSelected(static_cast<int>(std::min(pageIndex_, tabbedPages_)));
    showOtherPagesMenu();
}

void EcuTunerComponent::showOtherPagesMenu() {
    juce::PopupMenu menu;
    for (auto index = tabbedPages_; index < pages_.size(); ++index)
        menu.addItem(static_cast<int>(index) + 1, utf8(pages_[index].title), true, index == pageIndex_);
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&tabs_), [safe](int choice) {
        if (safe && choice > 0) safe->choosePage(static_cast<std::size_t>(choice) - 1);
    });
}

void EcuTunerComponent::layOutTabs(juce::Rectangle<int> area) {
    const auto namesOf = [this](std::size_t count) {
        juce::StringArray names;
        for (std::size_t index = 0; index < count; ++index) names.add(utf8(pages_[index].tab));
        if (count < pages_.size())
            names.add((pageIndex_ >= count && pageIndex_ < pages_.size() ? utf8(pages_[pageIndex_].tab)
                                                                         : juce::String("Other")) + "...");
        return names;
    };
    tabbedPages_ = pages_.size();
    tabs_.setOptions(namesOf(tabbedPages_));
    while (tabbedPages_ > 0 && tabs_.minimumWidth() > area.getWidth()) tabs_.setOptions(namesOf(--tabbedPages_));
    for (std::size_t index = 0; index < tabbedPages_; ++index)
        tabs_.setOptionTooltip(static_cast<int>(index), utf8(pages_[index].title));
    tabs_.setSelected(static_cast<int>(std::min(pageIndex_, tabbedPages_)));
    tabs_.setBounds(area.withWidth(std::min(area.getWidth(), tabs_.idealWidth())));
}

std::vector<EcuTunerComponent::Page> EcuTunerComponent::pagesOf(const calibration::CalibrationSnapshot& snapshot) {
    namespace keys = calibration::keys;
    const auto prefixOf = [](const std::string& id) {
        const auto dot = id.find('.');
        return dot == std::string::npos ? std::string {} : id.substr(0, dot);
    };
    /** Where an entry goes: its tab's rank and name, and the page it shares
     *  (empty: one of its own). */
    struct Theme final {
        int rank { 100 };
        std::string tab;
        std::string group;
        std::string title;
    };
    std::map<std::string, std::size_t> scalarsPerPrefix;
    for (const auto& [id, entry] : snapshot.entries())
        if (std::holds_alternative<calibration::ScalarCalibration>(entry) && !prefixOf(id).empty())
            ++scalarsPerPrefix[prefixOf(id)];
    const auto diesel = snapshot.find(keys::dieselFuelQuantityMgPerCycle) != nullptr;
    const auto themeOf = [&](const std::string& id, const calibration::CalibrationEntry& entry) -> Theme {
        // A diesel's advance is its injection's start, its mixture map its
        // smoke limit; its quantity curve is what makes its torque.
        if (id == keys::ignitionAdvance) return { 0, diesel ? "Injection" : "Spark", {}, {} };
        if (id == keys::dieselFuelQuantityMgPerCycle) return { 1, "Fuel", {}, {} };
        if (id == keys::targetAirFuelRatio) return { 2, diesel ? "Smoke limit" : "Mixture", {}, {} };
        if (id == keys::boostTargetGauge) return { 3, "Boost", {}, {} };
        const auto prefix = prefixOf(id);
        if (std::holds_alternative<calibration::ScalarCalibration>(entry)) {
            if (prefix == "limits" || prefix == "idle" || prefix == "knock")
                return { 4, "Limits", "limits.*", "Idle, limits and knock control" };
            if (prefix == "vtec") return { 5, "VTEC", "vtec.*", "VTEC" };
            if (prefix == "antilag") return { 6, "Anti-lag", "antilag.*", "Anti-lag" };
            if (prefix == "afterfire") return { 7, "Pops", "afterfire.*", "Pops and bangs" };
        }
        // Not one of this tuner's: by itself, or with those of its prefix.
        const auto& name = calibration::metadataOf(entry).displayName;
        const auto title = name.empty() ? id : name;
        if (std::holds_alternative<calibration::ScalarCalibration>(entry) && !prefix.empty()
            && scalarsPerPrefix[prefix] >= 2)
            return { 100, prefix, prefix + ".*", prefix };
        return { 100, title, {}, title };
    };
    std::vector<std::pair<int, Page>> ranked;
    std::map<std::string, std::size_t> groupPage;
    for (const auto& [id, entry] : snapshot.entries()) {
        const auto theme = themeOf(id, entry);
        if (!theme.group.empty()) {
            if (const auto found = groupPage.find(theme.group); found != groupPage.end()) {
                ranked[found->second].second.members.push_back(id);
                continue;
            }
            groupPage.emplace(theme.group, ranked.size());
            ranked.push_back({ theme.rank, { theme.group, theme.title, theme.tab, { id } } });
            continue;
        }
        const auto& name = calibration::metadataOf(entry).displayName;
        ranked.push_back({ theme.rank, { id, name.empty() ? id : name, theme.tab, { id } } });
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Page> pages;
    for (auto& [rank, page] : ranked) {
        // A group's switch ("enabled") reads first.
        std::stable_partition(page.members.begin(), page.members.end(),
                              [](const std::string& id) { return id.ends_with(".enabled"); });
        pages.push_back(std::move(page));
    }
    return pages;
}

void EcuTunerComponent::reloadFromSnapshot(bool preserveSelection) {
    const auto selected = preserveSelection ? selectedCalibrationId().toStdString() : std::string {};
    const auto snapshot = store_->snapshot();
    draft_ = calibration::makeDraft(*snapshot);
    baseRevision_ = snapshot->revision();
    pages_ = pagesOf(*snapshot);
    const auto kept = std::find_if(pages_.begin(), pages_.end(), [&](const Page& page) { return page.id == selected; });
    if (kept == pages_.end()) {
        pageIndex_ = 0;
        selection_.clear();
    } else {
        pageIndex_ = static_cast<std::size_t>(std::distance(pages_.begin(), kept));
    }
    statusLabel_.setText("Revision " + juce::String(baseRevision_) + utf8("  ·  ")
        + (hotReloader_->watching() ? "hot reload: " + juce::String::fromUTF8(pathText(hotReloader_->path()).c_str())
                                    : juce::String("live mode")),
        juce::dontSendNotification);
    rebuildCells();
}

void EcuTunerComponent::rebuildCells() {
    rebuilding_ = true;
    xLabels_.clear();
    yLabels_.clear();
    rowLabels_.clear();
    cellIds_.clear();
    valueEditors_.clear();
    committedTexts_.clear();
    blockTyping_.reset();
    xCount_ = 1;
    yCount_ = 1;

    if (const auto* page = selectedPage(); page != nullptr && page->group()) {
        rebuildGroupPage(*page);
        return;
    }
    const auto id = selectedCalibrationId().toStdString();
    const auto* entry = draft_.find(id);
    if (entry == nullptr) {
        descriptionLabel_.setText("No table available.", juce::dontSendNotification);
        (void)updateShownRows();
        rebuilding_ = false;
        resized();
        repaint();
        return;
    }
    const auto& metadata = calibration::metadataOf(*entry);
    const auto scale = displayScaleOf(id);
    // A spark engine's AFR map is stored in petrol AFR; it reads in the
    // fuel's own AFR, the number the dyno and the gauges show.
    const auto fuelAfr = fuelAfr_ && id == calibration::keys::targetAirFuelRatio;
    const auto unitText = fuelAfr
        ? "AFR of " + fuelName_ + ", lambda x " + juce::String(scale * calibration::ecuLimits::petrolStoichiometricAirFuelRatio, 2).toStdString()
        : std::string(calibration::toString(metadata.unit));
    const auto description = fuelAfr
        ? std::string("Commanded mixture by engine speed and load, in the fuel's own AFR (stored as petrol AFR: "
                      "another fuel is metered at the same lambda).")
        : metadata.description;
    descriptionLabel_.setText(utf8(metadata.displayName + "  ·  " + description
        + "  [" + unitText + "]"), juce::dontSendNotification);

    const std::vector<double>* values = nullptr;
    const calibration::CalibrationAxis* xAxis = nullptr;
    const calibration::CalibrationAxis* yAxis = nullptr;
    double scalarValue = 0.0;
    if (const auto* scalar = std::get_if<calibration::ScalarCalibration>(entry)) {
        scalarValue = scalar->value;
    } else if (const auto* curve = std::get_if<calibration::CalibrationCurve1D>(entry)) {
        values = &curve->values;
        xAxis = &curve->axis;
        xCount_ = curve->axis.breakpoints.size();
    } else if (const auto* table = std::get_if<calibration::CalibrationTable2D>(entry)) {
        values = &table->values;
        xAxis = &table->xAxis;
        yAxis = &table->yAxis;
        xCount_ = table->xAxis.breakpoints.size();
        yCount_ = table->yAxis.breakpoints.size();
    }

    // A breakpoint is moved by a double-click on it (axisEditKeepsValues_
    // says what the cells do).
    const auto addAxisLabel = [this](double breakpoint, bool onYAxis, std::size_t index) {
        auto label = std::make_unique<juce::Label>();
        label->setText(number(breakpoint, onYAxis ? 2 : 0), juce::dontSendNotification);
        label->setJustificationType(onYAxis ? juce::Justification::centredRight : juce::Justification::centred);
        label->setColour(juce::Label::textColourId, ui::colours::label);
        label->setComponentID(juce::String(onYAxis ? "y-breakpoint-" : "x-breakpoint-") + juce::String(static_cast<int>(index)));
        label->setEditable(false, !sessionLocked_, false);
        label->setTooltip("Double-click to move this breakpoint; it must stay between its neighbours.");
        auto* raw = label.get();
        label->onTextChange = [this, raw, onYAxis, index] { commitBreakpoint(onYAxis, index, raw->getText()); };
        addAndMakeVisible(*label);
        (onYAxis ? yLabels_ : xLabels_).push_back(std::move(label));
    };
    if (xAxis != nullptr)
        for (std::size_t index = 0; index < xAxis->breakpoints.size(); ++index)
            addAxisLabel(xAxis->breakpoints[index], false, index);
    if (yAxis != nullptr)
        for (std::size_t index = 0; index < yAxis->breakpoints.size(); ++index)
            addAxisLabel(yAxis->breakpoints[index], true, index);

    const auto count = values != nullptr ? values->size() : 1U;
    const auto minimum = values != nullptr && !values->empty()
        ? *std::min_element(values->begin(), values->end()) : scalarValue;
    const auto maximum = values != nullptr && !values->empty()
        ? *std::max_element(values->begin(), values->end()) : scalarValue;
    valueEditors_.reserve(count);
    committedTexts_.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const auto value = (values != nullptr ? (*values)[index] : scalarValue) * scale;
        auto editor = std::make_unique<juce::TextEditor>();
        const auto text = number(value, metadata.displayPrecision);
        editor->setText(text, false);
        editor->setJustification(juce::Justification::centred);
        editor->setFont(juce::FontOptions(14.0F, juce::Font::bold));
        editor->setColour(juce::TextEditor::backgroundColourId, cellColour(value, minimum * scale, maximum * scale));
        editor->setColour(juce::TextEditor::textColourId, juce::Colours::white);
        editor->setColour(juce::TextEditor::highlightColourId, ui::colours::accentDeep);
        wireCell(*editor, index);
        addAndMakeVisible(*editor);
        committedTexts_.push_back(text);
        valueEditors_.push_back(std::move(editor));
    }

    updateActiveCellHighlight();
    updateDifferences();
    for (auto& editor : valueEditors_)
        editor->setReadOnly(sessionLocked_);
    std::erase_if(selection_, [count](std::size_t index) { return index >= count; });
    (void)updateShownRows();
    updateToolState();
    rebuilding_ = false;
    resized();
    updateAppliedText(true);
    repaint();
}

void EcuTunerComponent::rebuildGroupPage(const Page& page) {
    // One row per setting: its name and unit, its value, its description
    // as the row's tooltip. A switch reads 1 on, 0 off.
    descriptionLabel_.setText(utf8(page.title + "  ·  type a value and press Enter, it is taken at once; a "
                                                "switch is 1 on, 0 off."), juce::dontSendNotification);
    for (const auto& member : page.members) {
        const auto* entry = draft_.find(member);
        const auto* scalar = entry != nullptr ? std::get_if<calibration::ScalarCalibration>(entry) : nullptr;
        if (scalar == nullptr) continue;
        const auto& metadata = calibration::metadataOf(*entry);
        const auto unit = std::string(calibration::toString(metadata.unit));
        auto label = std::make_unique<juce::Label>();
        label->setText(utf8((metadata.displayName.empty() ? member : metadata.displayName)
            + (unit.empty() ? std::string {} : "  [" + unit + "]")), juce::dontSendNotification);
        label->setJustificationType(juce::Justification::centredLeft);
        label->setColour(juce::Label::textColourId, ui::colours::text);
        label->setTooltip(utf8(member + ": " + metadata.description));
        addAndMakeVisible(*label);
        rowLabels_.push_back(std::move(label));
        const auto text = number(scalar->value * displayScaleOf(member), metadata.displayPrecision);
        auto editor = std::make_unique<juce::TextEditor>();
        editor->setText(text, false);
        editor->setJustification(juce::Justification::centred);
        editor->setFont(juce::FontOptions(14.0F, juce::Font::bold));
        editor->setColour(juce::TextEditor::backgroundColourId, ui::colours::well);
        editor->setColour(juce::TextEditor::textColourId, juce::Colours::white);
        editor->setColour(juce::TextEditor::highlightColourId, ui::colours::accentDeep);
        editor->setColour(juce::TextEditor::outlineColourId, ui::colours::lineHover);
        editor->setTooltip(utf8(member + ": " + metadata.description));
        const auto index = valueEditors_.size();
        wireCell(*editor, index);
        editor->setReadOnly(sessionLocked_);
        addAndMakeVisible(*editor);
        committedTexts_.push_back(text);
        valueEditors_.push_back(std::move(editor));
        cellIds_.push_back(member);
    }
    xCount_ = 1;
    yCount_ = valueEditors_.size();
    const auto count = valueEditors_.size();
    std::erase_if(selection_, [count](std::size_t index) { return index >= count; });
    (void)updateShownRows();
    updateDifferences();
    updateToolState();
    rebuilding_ = false;
    resized();
    updateAppliedText(true);
    repaint();
}

void EcuTunerComponent::wireCell(juce::TextEditor& editor, std::size_t index) {
    // A click selects the whole number, so what is typed replaces it; a
    // second click puts the caret in it.
    editor.setSelectAllWhenFocused(true);
    // A commit may rebuild the cells, this one and these functions included:
    // the index is copied first, and nothing of the cell is touched after.
    editor.onReturnKey = [this, index] {
        const auto cell = index;
        auto* const tuner = this;
        if (tuner->commitCell(cell)) tuner->focusCell(cell);
    };
    editor.onFocusLost = [this, index] {
        auto& left = *valueEditors_[index];
        if (!left.hasKeyboardFocus(true)) left.setHighlightedRegion({});
        commitCell(index);
    };
    editor.addMouseListener(this, true);
    editor.addKeyListener(&cellKeys_);
}

void EcuTunerComponent::updateActiveCellHighlight() {
    const auto nearest = [](const std::vector<double>& axis, double value) {
        auto best = std::size_t { 0 };
        auto distance = std::numeric_limits<double>::infinity();
        for (std::size_t index = 0; index < axis.size(); ++index) {
            const auto candidate = std::abs(axis[index] - value);
            if (candidate < distance) { distance = candidate; best = index; }
        }
        return best;
    };
    const auto* entry = draft_.find(selectedCalibrationId().toStdString());
    const auto* table = entry != nullptr
        ? std::get_if<calibration::CalibrationTable2D>(entry) : nullptr;
    auto active = valueEditors_.size();
    if (table != nullptr && !table->xAxis.breakpoints.empty() && !table->yAxis.breakpoints.empty())
        active = nearest(table->yAxis.breakpoints, operatingLoad_) * xCount_
            + nearest(table->xAxis.breakpoints, operatingRpm_);
    for (std::size_t index = 0; index < valueEditors_.size(); ++index) {
        const auto colour = index == active ? ui::colours::accent : ui::colours::lineHover;
        auto& editor = *valueEditors_[index];
        if (editor.findColour(juce::TextEditor::outlineColourId) == colour) continue;
        editor.setColour(juce::TextEditor::outlineColourId, colour);
        editor.repaint();
    }
}

bool EcuTunerComponent::commitCell(std::size_t valueIndex) {
    if (rebuilding_ || sessionLocked_
        || valueIndex >= valueEditors_.size()) return false;
    // Typed over a block: the number goes into all of it, even the one the
    // cell already showed.
    std::vector<std::size_t> block;
    if (blockTyping_ && blockTyping_->cell == valueIndex) {
        block = std::move(blockTyping_->cells);
        blockTyping_.reset();
    }
    const auto text = valueEditors_[valueIndex]->getText().trim();
    if (block.empty() && valueIndex < committedTexts_.size() && text == committedTexts_[valueIndex]) return false;
    double value = 0.0;
    if (!parseFinite(text.replaceCharacter(',', '.'), value)) {
        valueEditors_[valueIndex]->setText(committedTexts_[valueIndex], false);
        if (showWarning) showWarning("Invalid ECU value", "Enter a finite number.");
        return false;
    }
    const auto id = entryIdOfCell(valueIndex);
    const auto* current = draft_.find(id);
    if (current == nullptr) return false;
    // A group page's row is its setting's only value.
    const auto entryIndex = cellIds_.empty() ? valueIndex : std::size_t { 0 };
    // Typed in the fuel's own AFR, stored in petrol AFR.
    value /= displayScaleOf(id);
    auto edited = *current;
    auto changed = false;
    std::visit([&](auto& calibrationEntry) {
        using T = std::decay_t<decltype(calibrationEntry)>;
        if constexpr (std::is_same_v<T, calibration::ScalarCalibration>) {
            if (entryIndex == 0) { calibrationEntry.value = value; changed = true; }
        } else {
            if (block.empty()) block.push_back(entryIndex);
            for (const auto cell : block) {
                if (cell >= calibrationEntry.values.size()) continue;
                changed = changed || calibrationEntry.values[cell] != value;
                calibrationEntry.values[cell] = value;
            }
        }
    }, edited);
    if (!changed) {
        // The number the cells already hold, typed another way ("13" for
        // "13.00"): nothing to publish.
        valueEditors_[valueIndex]->setText(committedTexts_[valueIndex], false);
        return false;
    }
    const auto previous = *current;
    if (!publishEdit(std::move(edited), previous)) return false;
    if (cellIds_.empty()) refreshValues();
    else committedTexts_[valueIndex] = text;
    return true;
}

bool EcuTunerComponent::publishEdit(calibration::CalibrationEntry edited,
                                    const calibration::CalibrationEntry& previous) {
    draft_.set(std::move(edited));
    const auto result = store_->publish(draft_, { baseRevision_, "ecu-tuner" });
    if (!result.published) {
        showIssues(result, "Calibration rejected");
        reloadFromSnapshot();
        return false;
    }
    baseRevision_ = result.activeRevision;
    undo_.push_back(previous);
    redo_.clear();
    if (undo_.size() > 200) undo_.erase(undo_.begin());
    statusLabel_.setText("Revision " + juce::String(baseRevision_) + utf8("  ·  applied live"),
                         juce::dontSendNotification);
    updateToolState();
    return true;
}

void EcuTunerComponent::applyTool(calibration::CellOperation operation, double amount) {
    if (sessionLocked_ || selection_.empty()) return;
    if (!cellIds_.empty()) {
        // A group page: the tool acts on each selected row's setting.
        auto any = false;
        for (const auto index : selection_) {
            const auto* row = draft_.find(entryIdOfCell(index));
            if (row == nullptr) continue;
            auto edited = *row;
            if (!calibration::applyCellOperation(edited, { 0 }, operation, amount)) continue;
            const auto previous = *row;
            if (!publishEdit(std::move(edited), previous)) return;
            any = true;
        }
        if (any) rebuildCells();
        return;
    }
    const auto* current = draft_.find(selectedCalibrationId().toStdString());
    if (current == nullptr) return;
    auto edited = *current;
    if (!calibration::applyCellOperation(edited, selection_, operation, amount)) return;
    const auto previous = *current;
    if (publishEdit(std::move(edited), previous)) refreshValues();
}

void EcuTunerComponent::stepHistory(bool undo) {
    auto& from = undo ? undo_ : redo_;
    auto& to = undo ? redo_ : undo_;
    if (sessionLocked_ || from.empty()) return;
    auto restored = std::move(from.back());
    from.pop_back();
    const auto id = calibration::metadataOf(restored).id;
    const auto* current = draft_.find(id);
    if (current == nullptr) {
        // The engine changed under the history: it no longer applies.
        undo_.clear();
        redo_.clear();
        updateToolState();
        return;
    }
    to.push_back(*current);
    draft_.set(std::move(restored));
    const auto result = store_->publish(draft_, { baseRevision_, "ecu-tuner" });
    if (!result.published) {
        undo_.clear();
        redo_.clear();
        showIssues(result, "Calibration rejected");
        reloadFromSnapshot();
        return;
    }
    baseRevision_ = result.activeRevision;
    selectPageOf(id);
    statusLabel_.setText("Revision " + juce::String(baseRevision_)
        + utf8(undo ? "  ·  UNDONE" : "  ·  REDONE"), juce::dontSendNotification);
    rebuildCells();
}

void EcuTunerComponent::updateToolState() {
    const auto editable = !sessionLocked_ && !selection_.empty();
    const auto* entry = draft_.find(toolEntryId());
    const auto isGrid = entry != nullptr && !std::holds_alternative<calibration::ScalarCalibration>(*entry);
    for (auto* button : { &stepDownButton_, &stepUpButton_, &percentDownButton_, &percentUpButton_,
                          &setButton_, &addButton_, &scaleButton_ })
        button->setEnabled(editable);
    amountField_.setReadOnly(sessionLocked_);
    smoothButton_.setEnabled(editable && isGrid);
    interpolateButton_.setEnabled(editable && isGrid && selection_.size() > 1);
    undoButton_.setEnabled(!sessionLocked_ && !undo_.empty());
    redoButton_.setEnabled(!sessionLocked_ && !redo_.empty());
    updateVtecButton();
    updateAntiLagButton();
    const auto step = entry != nullptr ? calibration::cellStep(calibration::metadataOf(*entry)) : 0.0;
    selectionLabel_.setText(selection_.empty() || entry == nullptr
            ? juce::String(docked_ ? "Click a cell to edit it; the keys drive the engine"
                                   : "Click a cell; drag or shift-click for a block, ctrl-click adds one")
            : juce::String(static_cast<int>(selection_.size()))
                + utf8(selection_.size() == 1 ? (cellIds_.empty() ? " cell" : " setting")
                                              : (cellIds_.empty() ? " cells" : " settings"))
                + utf8("  ·  step ") + juce::String(step * displayScaleOf(calibration::metadataOf(*entry).id),
                    std::max(0, calibration::metadataOf(*entry).displayPrecision - 1))
                + utf8(docked_ ? (holdsKeys_ ? "  ·  digits and arrows edit, Esc: the engine"
                                             : "  ·  the keys drive the engine")
                       : selection_.size() > 1 && cellIds_.empty() ? "  ·  a number typed sets them all" : ""),
        juce::dontSendNotification);
    selectionLabel_.setColour(juce::Label::textColourId, holdsKeys() ? ui::colours::intake : ui::colours::label);
    repaint();
}

void EcuTunerComponent::mouseDown(const juce::MouseEvent& event) {
    // The click lands on the editor's inner text holder: walk up to the cell.
    const auto found = std::find_if(valueEditors_.begin(), valueEditors_.end(), [&](const auto& editor) {
        for (auto* component = event.eventComponent; component != nullptr && component != this;
             component = component->getParentComponent())
            if (component == editor.get()) return true;
        return false;
    });
    if (found == valueEditors_.end()) return;
    const auto index = static_cast<std::size_t>(std::distance(valueEditors_.begin(), found));
    const auto plain = !event.mods.isShiftDown() && !event.mods.isCtrlDown() && !event.mods.isCommandDown();
    // In the number being typed for a block: it places the caret, the block
    // stays the one that takes it.
    if (plain && blockTyping_ && blockTyping_->cell == index) return;
    clickCell(index, event.mods);
    dragSelecting_ = event.mods.isLeftButtonDown() && !event.mods.isCtrlDown() && !event.mods.isCommandDown();
    draggedToBlock_ = false;
}

void EcuTunerComponent::clickCell(std::size_t index, juce::ModifierKeys mods) {
    if (mods.isShiftDown() && !selection_.empty()) {
        selection_ = calibration::cellRectangle(selectionAnchor_, index, std::max<std::size_t>(1, xCount_));
    } else if (mods.isCtrlDown() || mods.isCommandDown()) {
        const auto existing = std::find(selection_.begin(), selection_.end(), index);
        if (existing != selection_.end()) selection_.erase(existing);
        else selection_.push_back(index);
        selectionAnchor_ = index;
    } else {
        selection_ = { index };
        selectionAnchor_ = index;
    }
    selectionCursor_ = index;
    holdsKeys_ = docked_;
    updateToolState();
}

std::optional<std::size_t> EcuTunerComponent::cellAt(juce::Point<int> position) const {
    if (gridArea_.isEmpty()) {
        // A page of single values: its rows.
        for (std::size_t index = 0; index < valueEditors_.size(); ++index)
            if (valueEditors_[index]->getBounds().expanded(0, 2).contains(position)) return index;
        return std::nullopt;
    }
    const auto step = [](int offset, int length, std::size_t count) {
        const auto cell = static_cast<int>(std::floor(static_cast<double>(offset) * static_cast<double>(count)
                                                      / static_cast<double>(length)));
        return static_cast<std::size_t>(std::clamp(cell, 0, static_cast<int>(count) - 1));
    };
    const auto columns = std::max<std::size_t>(1, xCount_);
    const auto index = step(position.y - gridArea_.getY(), gridArea_.getHeight(), std::max<std::size_t>(1, shownRows_))
        * columns + step(position.x - gridArea_.getX(), gridArea_.getWidth(), columns);
    return index < valueEditors_.size() ? std::optional(index) : std::nullopt;
}

void EcuTunerComponent::mouseDrag(const juce::MouseEvent& event) {
    if (!dragSelecting_) return;
    const auto cell = cellAt(event.getEventRelativeTo(this).getPosition());
    if (!cell || *cell == selectionCursor_) return;
    selection_ = calibration::cellRectangle(selectionAnchor_, *cell, std::max<std::size_t>(1, xCount_));
    selectionCursor_ = *cell;
    draggedToBlock_ = true;
    updateToolState();
}

void EcuTunerComponent::mouseUp(const juce::MouseEvent&) {
    // The keyboard goes to a selected cell: the corner a drag ended on, or,
    // when Ctrl took the clicked cell out of the selection, one still in it.
    const auto out = !selection_.empty()
        && std::find(selection_.begin(), selection_.end(), selectionCursor_) == selection_.end();
    if (out) selectionCursor_ = selection_.back();
    if (out || draggedToBlock_) focusCell(selectionCursor_);
    dragSelecting_ = false;
    draggedToBlock_ = false;
}

void EcuTunerComponent::applyAmount(calibration::CellOperation operation) {
    if (sessionLocked_ || selection_.empty()) return;
    commitPending();
    double amount = 0.0;
    if (!parseFinite(amountField_.getText().replaceCharacter(',', '.'), amount)) {
        statusLabel_.setText("Type a number in the field beside Set first.", juce::dontSendNotification);
        return;
    }
    // Set and Add are typed as the cells read (the fuel's own AFR); a
    // percentage is a percentage.
    if (operation != calibration::CellOperation::scalePercent) amount /= displayScaleOf(toolEntryId());
    applyTool(operation, amount);
}

juce::String EcuTunerComponent::cellText(std::size_t index) const {
    return index < valueEditors_.size() ? valueEditors_[index]->getText() : juce::String {};
}

void EcuTunerComponent::showPage(const std::string& id) {
    selectPageOf(id);
    rebuildCells();
}

void EcuTunerComponent::selectCell(std::size_t index) {
    if (index >= valueEditors_.size()) return;
    if (index >= shownCells()) setAllRowsShown(true);
    selection_ = { index };
    selectionAnchor_ = index;
    selectionCursor_ = index;
    updateToolState();
}

void EcuTunerComponent::commitPending() {
    for (std::size_t index = 0; index < valueEditors_.size() && index < committedTexts_.size(); ++index)
        if (valueEditors_[index]->getText().trim() != committedTexts_[index]
            || (blockTyping_ && blockTyping_->cell == index)) commitCell(index);
}

bool EcuTunerComponent::CellKeys::keyPressed(const juce::KeyPress& key, juce::Component* cell) {
    const auto& cells = owner_.valueEditors_;
    const auto found = std::find_if(cells.begin(), cells.end(), [cell](const auto& editor) {
        return cell != nullptr && (editor.get() == cell || editor->isParentOf(cell));
    });
    return found == cells.end() ? owner_.handleKey(key)
                                : owner_.cellKeyPressed(key, static_cast<std::size_t>(std::distance(cells.begin(), found)));
}

bool EcuTunerComponent::cellKeyPressed(const juce::KeyPress& key, std::size_t index) {
    if (routeTyped(key)) return true;
    const auto mods = key.getModifiers();
    if (numberCharacter(key.getTextCharacter()) && !mods.isCtrlDown() && !mods.isCommandDown() && !sessionLocked_ && cellIds_.empty()
        && selection_.size() > 1 && std::find(selection_.begin(), selection_.end(), index) != selection_.end())
        blockTyping_ = BlockTyping { index, selection_ };
    return handleKey(key);
}

void EcuTunerComponent::refreshValues() {
    const auto* page = selectedPage();
    const auto id = selectedCalibrationId().toStdString();
    const auto* entry = draft_.find(id);
    if (page == nullptr || page->group() || entry == nullptr) {
        rebuildCells();
        return;
    }
    const auto shape = calibration::gridShapeOf(*entry);
    const auto grid = !std::holds_alternative<calibration::ScalarCalibration>(*entry);
    if (shape.columns * shape.rows != valueEditors_.size() || (grid && shape.columns != xCount_)) {
        rebuildCells();
        return;
    }
    const auto values = std::visit([](const auto& calibrationEntry) -> std::vector<double> {
        using T = std::decay_t<decltype(calibrationEntry)>;
        if constexpr (std::is_same_v<T, calibration::ScalarCalibration>) return { calibrationEntry.value };
        else return calibrationEntry.values;
    }, *entry);
    if (values.empty() || values.size() != valueEditors_.size()) {
        rebuildCells();
        return;
    }
    const auto& metadata = calibration::metadataOf(*entry);
    const auto scale = displayScaleOf(id);
    // The axes' breakpoints may have moved (a CSV, an axis edit).
    const auto relabel = [](std::vector<std::unique_ptr<juce::Label>>& labels, const std::vector<double>& breakpoints,
                            int precision) {
        for (std::size_t index = 0; index < labels.size() && index < breakpoints.size(); ++index)
            labels[index]->setText(number(breakpoints[index], precision), juce::dontSendNotification);
    };
    if (const auto* curve = std::get_if<calibration::CalibrationCurve1D>(entry)) {
        relabel(xLabels_, curve->axis.breakpoints, 0);
    } else if (const auto* table = std::get_if<calibration::CalibrationTable2D>(entry)) {
        relabel(xLabels_, table->xAxis.breakpoints, 0);
        relabel(yLabels_, table->yAxis.breakpoints, 2);
    }
    const auto [low, high] = std::minmax_element(values.begin(), values.end());
    for (std::size_t index = 0; index < values.size(); ++index) {
        const auto text = number(values[index] * scale, metadata.displayPrecision);
        auto& editor = *valueEditors_[index];
        if (editor.getText() != text) {
            editor.setText(text, false);
            // The cell with the keyboard: what is typed next still replaces it.
            if (editor.hasKeyboardFocus(true)) editor.selectAll();
        }
        editor.setColour(juce::TextEditor::backgroundColourId,
                         cellColour(values[index] * scale, *low * scale, *high * scale));
        committedTexts_[index] = text;
    }
    // An edited boost target or load axis may move the rows folded away.
    if (updateShownRows()) resized();
    updateActiveCellHighlight();
    updateDifferences();
    updateToolState();
    updateAppliedText(true);
    repaint();
}

std::size_t EcuTunerComponent::selectionTopLeft() const {
    const auto columns = std::max<std::size_t>(1, xCount_);
    auto left = std::numeric_limits<std::size_t>::max();
    auto top = std::numeric_limits<std::size_t>::max();
    for (const auto index : selection_) {
        left = std::min(left, index % columns);
        top = std::min(top, index / columns);
    }
    return selection_.empty() ? 0 : top * columns + left;
}

void EcuTunerComponent::focusCell(std::size_t index) {
    if (index >= valueEditors_.size()) return;
    auto& editor = *valueEditors_[index];
    if (!editor.isShowing()) return;
    editor.grabKeyboardFocus();
    editor.selectAll();
    // A drag that also brought the window to the front leaves the number of
    // the cell it started on selected, after that cell reported its loss.
    for (auto& other : valueEditors_)
        if (other.get() != &editor) other->setHighlightedRegion({});
}

void EcuTunerComponent::moveSelectionTo(std::size_t index, bool extend) {
    if (index >= shownCells()) return;
    commitPending();
    if (index >= shownCells()) return;
    if (extend && !selection_.empty()) {
        selection_ = calibration::cellRectangle(selectionAnchor_, index, std::max<std::size_t>(1, xCount_));
    } else {
        selection_ = { index };
        selectionAnchor_ = index;
    }
    selectionCursor_ = index;
    focusCell(index);
    updateToolState();
}

bool EcuTunerComponent::keyPressed(const juce::KeyPress& key) {
    // Docked and at rest, the arrows are the gears: nothing is taken here.
    return docked_ ? takeKey(key) : handleKey(key);
}

bool EcuTunerComponent::mapKey(const juce::KeyPress& key) {
    const auto mods = key.getModifiers();
    const auto code = key.getKeyCode();
    if (mods.isAltDown()) return false;
    if (mods.isCtrlDown() || mods.isCommandDown())
        return code == 'C' || code == 'V' || code == 'A' || code == 'Z' || code == 'Y'
            || code == 'c' || code == 'v' || code == 'a' || code == 'z' || code == 'y';
    if (numberCharacter(key.getTextCharacter())) return true;
    // The digit row without Shift on a French keyboard types & or (: still
    // the map's keys (kept out of the cell), not a change of time scale.
    if (code > 0 && code < 128 && numberCharacter(static_cast<juce::juce_wchar>(code))) return true;
    for (const auto own : { juce::KeyPress::leftKey, juce::KeyPress::rightKey, juce::KeyPress::upKey,
                            juce::KeyPress::downKey, juce::KeyPress::tabKey, juce::KeyPress::returnKey,
                            juce::KeyPress::escapeKey, juce::KeyPress::pageUpKey, juce::KeyPress::pageDownKey,
                            juce::KeyPress::homeKey, juce::KeyPress::endKey, juce::KeyPress::deleteKey,
                            juce::KeyPress::backspaceKey, juce::KeyPress::numberPadDecimalPoint,
                            juce::KeyPress::numberPadSubtract })
        if (code == own) return true;
    return code >= juce::KeyPress::numberPad0 && code <= juce::KeyPress::numberPad9;
}

void EcuTunerComponent::setDocked(bool docked) {
    docked_ = docked;
    holdsKeys_ = false;
    placementButton_.setButtonText(docked ? "Detach" : "Dock");
    placementButton_.setTooltip(docked ? "The ECU tuner in its own window, for a second screen."
                                       : "The ECU tuner back in the main window, under the engine.");
    // Docked, a click on a button leaves the keyboard to the map or to the
    // engine: focused, Space and Enter would press it again.
    for (auto* child : getChildren())
        if (dynamic_cast<juce::Button*>(child) != nullptr) child->setWantsKeyboardFocus(!docked);
    tabs_.setKeyboardNavigable(!docked);
    updateToolState();
    resized();
}

void EcuTunerComponent::focusOfChildComponentChanged(FocusChangeType) {
    if (!docked_) return;
    auto* focused = juce::Component::getCurrentlyFocusedComponent();
    if (holdsKeys_ || focused == nullptr || !isParentOf(focused)
        || dynamic_cast<juce::TextEditor*>(focused) == nullptr) return;
    holdsKeys_ = true;
    updateToolState();
}

void EcuTunerComponent::releaseKeys() {
    if (!docked_) return;
    commitPending();
    if (holdsKeys_) {
        holdsKeys_ = false;
        updateToolState();
    }
    if (hasKeyboardFocus(true) && onKeysReleased) onKeysReleased();
}

void EcuTunerComponent::escapeDocked() {
    auto typed = blockTyping_.has_value();
    blockTyping_.reset();
    for (std::size_t index = 0; index < valueEditors_.size() && index < committedTexts_.size(); ++index) {
        if (valueEditors_[index]->getText() == committedTexts_[index]) continue;
        typed = true;
        valueEditors_[index]->setText(committedTexts_[index], false);
        if (valueEditors_[index]->hasKeyboardFocus(true)) valueEditors_[index]->selectAll();
    }
    if (!typed) releaseKeys();
}

bool EcuTunerComponent::takeKey(const juce::KeyPress& key) {
    if (!holdsKeys() || !mapKey(key)) return false;
    if (handleKey(key)) return true;
    if (!numberCharacter(key.getTextCharacter()) || sessionLocked_ || selection_.empty()) return true;
    if (!cellsShown()) {
        // The curves and the surface alone show no cell to type in: the
        // number goes in the field beside Set (Enter sets it).
        amountField_.setText({}, false);
        if (amountField_.isShowing()) amountField_.grabKeyboardFocus();
        (void)amountField_.keyPressed(key);
        return true;
    }
    if (std::find(selection_.begin(), selection_.end(), selectionCursor_) == selection_.end())
        selectionCursor_ = selection_.back();
    const auto cell = selectionCursor_;
    if (cell >= valueEditors_.size()) return true;
    // The first digit replaces the value; the next ones follow it.
    const auto begun = cell < committedTexts_.size() && valueEditors_[cell]->getText() != committedTexts_[cell];
    if (!begun) {
        focusCell(cell);
        if (cell >= valueEditors_.size()) return true;
        valueEditors_[cell]->selectAll();
    }
    if (!cellKeyPressed(key, cell)) (void)valueEditors_[cell]->keyPressed(key);
    return true;
}

bool EcuTunerComponent::routeTyped(const juce::KeyPress& key) {
    const auto character = key.getTextCharacter();
    const auto mods = key.getModifiers();
    if (!docked_ || character < ' ' || character == 127 || mods.isCtrlDown() || mods.isCommandDown()
        || mods.isAltDown()) return false;
    if (mapKey(key)) return !numberCharacter(character);
    // A copy: the call may destroy the tuner.
    if (const auto forward = onEngineKey) (void)forward(key);
    return true;
}

bool EcuTunerComponent::engineKeyState(bool isKeyDown) const {
    if (!docked_) return false;
    const auto forward = onEngineKeyState;
    return forward && forward(isKeyDown);
}

bool EcuTunerComponent::CellKeys::keyStateChanged(bool isKeyDown, juce::Component*) {
    return owner_.engineKeyState(isKeyDown);
}

bool EcuTunerComponent::AmountKeys::keyStateChanged(bool isKeyDown, juce::Component*) {
    return owner_.engineKeyState(isKeyDown);
}

bool EcuTunerComponent::AmountKeys::keyPressed(const juce::KeyPress& key, juce::Component*) {
    if (owner_.routeTyped(key)) return true;
    if (!owner_.docked_ || key.getKeyCode() != juce::KeyPress::escapeKey) return false;
    owner_.releaseKeys();
    return true;
}

bool EcuTunerComponent::handleKey(const juce::KeyPress& key) {
    if (valueEditors_.empty()) return false;
    const auto mods = key.getModifiers();
    const auto code = key.getKeyCode();
    const auto columns = std::max<std::size_t>(1, xCount_);
    // The rows folded away take no key.
    const auto cells = shownCells();
    const auto rows = std::max<std::size_t>(1, cells / columns);
    if (mods.isCommandDown() || mods.isCtrlDown()) {
        const auto letter = code > 0 && code < 128
            ? static_cast<char>(std::toupper(static_cast<unsigned char>(code))) : '\0';
        switch (letter) {
            case 'C': copySelection(); return true;
            case 'V': pasteText(readClipboard ? readClipboard() : juce::String {}); return true;
            case 'A':
                commitPending();
                selection_.clear();
                for (std::size_t index = 0; index < cells; ++index) selection_.push_back(index);
                selectionAnchor_ = 0;
                selectionCursor_ = cells - 1;
                updateToolState();
                return true;
            case 'Z': commitPending(); stepHistory(!mods.isShiftDown()); return true;
            case 'Y': commitPending(); stepHistory(false); return true;
            default: return false;
        }
    }
    if (mods.isAltDown()) return false;
    const auto from = selection_.empty() ? std::size_t { 0 } : std::min(selectionCursor_, cells - 1);
    const auto x = from % columns;
    const auto y = from / columns;
    const auto extend = mods.isShiftDown();
    if (code == juce::KeyPress::leftKey) { moveSelectionTo(y * columns + (x > 0 ? x - 1 : 0), extend); return true; }
    if (code == juce::KeyPress::rightKey) {
        moveSelectionTo(y * columns + std::min(x + 1, columns - 1), extend);
        return true;
    }
    if (code == juce::KeyPress::upKey) { moveSelectionTo((y > 0 ? y - 1 : 0) * columns + x, extend); return true; }
    if (code == juce::KeyPress::downKey) {
        moveSelectionTo(std::min(y + 1, rows - 1) * columns + x, extend);
        return true;
    }
    if (code == juce::KeyPress::tabKey) {
        // Along the row, on to the next (or back to the previous) at its end.
        const auto next = extend ? (from > 0 ? from - 1 : 0) : std::min(from + 1, cells - 1);
        moveSelectionTo(next, false);
        return true;
    }
    if (code == juce::KeyPress::pageUpKey || code == juce::KeyPress::pageDownKey) {
        commitPending();
        const auto* entry = draft_.find(toolEntryId());
        const auto step = entry != nullptr ? calibration::cellStep(calibration::metadataOf(*entry)) : 0.0;
        applyTool(calibration::CellOperation::add, code == juce::KeyPress::pageUpKey ? step : -step);
        focusCell(selectionCursor_);
        return true;
    }
    if (code == juce::KeyPress::escapeKey) {
        if (docked_) {
            escapeDocked();
            return true;
        }
        blockTyping_.reset();
        for (std::size_t index = 0; index < valueEditors_.size() && index < committedTexts_.size(); ++index)
            if (valueEditors_[index]->getText() != committedTexts_[index])
                valueEditors_[index]->setText(committedTexts_[index], false);
        return true;
    }
    return false;
}

juce::String EcuTunerComponent::copySelection() {
    if (selection_.empty()) return {};
    commitPending();
    calibration::CellBlock block;
    auto precision = 0;
    if (!cellIds_.empty()) {
        // A group page: the selected rows' values, one a line, from the first
        // selected row to the last.
        const auto [first, last] = std::minmax_element(selection_.begin(), selection_.end());
        block.columns = 1;
        for (auto row = *first; row <= *last && row < cellIds_.size(); ++row) {
            const auto* entry = draft_.find(cellIds_[row]);
            const auto* scalar = entry != nullptr ? std::get_if<calibration::ScalarCalibration>(entry) : nullptr;
            block.values.push_back(scalar != nullptr ? scalar->value * displayScaleOf(cellIds_[row]) : 0.0);
            if (entry != nullptr) precision = std::max(precision, calibration::metadataOf(*entry).displayPrecision);
            ++block.rows;
        }
    } else {
        const auto id = selectedCalibrationId().toStdString();
        const auto* entry = draft_.find(id);
        if (entry == nullptr) return {};
        block = calibration::copyCells(*entry, selection_);
        for (auto& value : block.values) value *= displayScaleOf(id);
        precision = calibration::metadataOf(*entry).displayPrecision;
    }
    if (block.empty()) return {};
    const auto text = utf8(calibration::cellBlockToText(block, precision));
    if (writeClipboard) writeClipboard(text);
    statusLabel_.setText(juce::String(static_cast<int>(block.columns)) + " x " + juce::String(static_cast<int>(block.rows))
        + utf8(" cells copied"), juce::dontSendNotification);
    return text;
}

bool EcuTunerComponent::pasteText(const juce::String& text) {
    if (sessionLocked_ || selection_.empty()) return false;
    const auto block = calibration::cellBlockFromText(text.toStdString());
    if (block.empty()) {
        statusLabel_.setText("Nothing to paste: the clipboard holds no block of numbers.", juce::dontSendNotification);
        return false;
    }
    commitPending();
    const auto topLeft = selectionTopLeft();
    if (!cellIds_.empty()) {
        // A group page: the block's first column, one value a row, from the
        // top selected row down.
        auto any = false;
        for (std::size_t row = 0; row < block.rows && topLeft + row < cellIds_.size(); ++row) {
            const auto id = cellIds_[topLeft + row];
            const auto* current = draft_.find(id);
            if (current == nullptr) continue;
            auto edited = *current;
            if (!calibration::applyCellOperation(edited, { 0 }, calibration::CellOperation::set,
                                                 block.values[row * block.columns] / displayScaleOf(id)))
                continue;
            const auto previous = *current;
            if (!publishEdit(std::move(edited), previous)) return any;
            any = true;
        }
        if (any) rebuildCells();
        return any;
    }
    const auto id = selectedCalibrationId().toStdString();
    const auto* current = draft_.find(id);
    if (current == nullptr) return false;
    auto stored = block;
    for (auto& value : stored.values) value /= displayScaleOf(id);
    auto edited = *current;
    const auto fill = stored.values.size() == 1 && selection_.size() > 1;
    const auto changed = fill
        ? calibration::applyCellOperation(edited, selection_, calibration::CellOperation::set, stored.values.front())
        : calibration::pasteCells(edited, topLeft, stored);
    if (!changed) return false;
    const auto previous = *current;
    if (!publishEdit(std::move(edited), previous)) return false;
    if (!fill) {
        // The pasted block, clipped at the edges, becomes the selection.
        const auto columns = std::max<std::size_t>(1, xCount_);
        const auto rows = valueEditors_.size() / columns;
        const auto right = std::min(topLeft % columns + block.columns, columns) - 1;
        const auto bottom = std::min(topLeft / columns + block.rows, rows) - 1;
        // Pasted over rows folded away too: they are shown.
        if (bottom >= shownRows_) setAllRowsShown(true);
        selection_ = calibration::cellRectangle(topLeft, bottom * columns + right, columns);
        selectionAnchor_ = topLeft;
        selectionCursor_ = bottom * columns + right;
    }
    refreshValues();
    return true;
}

std::optional<juce::Point<float>> EcuTunerComponent::traceAt(double rpm, double load) const {
    if (gridArea_.isEmpty() || xCount_ == 0 || shownRows_ == 0) return std::nullopt;
    const auto* entry = draft_.find(selectedCalibrationId().toStdString());
    if (entry == nullptr) return std::nullopt;
    const auto cell = calibration::operatingCell(*entry, rpm, load);
    if (!cell) return std::nullopt;
    const auto width = static_cast<double>(gridArea_.getWidth()) / static_cast<double>(xCount_);
    const auto height = static_cast<double>(gridArea_.getHeight()) / static_cast<double>(shownRows_);
    return juce::Point<float>(static_cast<float>(gridArea_.getX() + (cell->column + 0.5) * width),
                              static_cast<float>(gridArea_.getY()
                                                 + (std::min(cell->row, static_cast<double>(shownRows_ - 1)) + 0.5) * height));
}

std::optional<juce::Point<float>> EcuTunerComponent::tracePosition() const {
    if (!traceShown_ || trace_.empty()) return std::nullopt;
    return traceAt(trace_.back().first, trace_.back().second);
}

void EcuTunerComponent::setTraceShown(bool shown) {
    traceShown_ = shown;
    repaint();
}

void EcuTunerComponent::paintOverChildren(juce::Graphics& graphics) {
    // The curves and the surface draw their own selection and trace.
    if (!cellsShown()) return;
    const auto cells = shownCells();
    // Docked, a selection the keyboard has left is drawn faded.
    graphics.setColour(docked_ && !holdsKeys_ ? ui::colours::label : ui::colours::intake);
    for (const auto index : selection_)
        if (index < cells)
            graphics.drawRect(valueEditors_[index]->getBounds().expanded(compact() ? 1 : 2), 2);
    if (!differences_.empty() && differences_.size() == valueEditors_.size()) {
        // Each cell's difference from the reference, in its corner.
        graphics.setFont(juce::FontOptions(10.0F));
        const auto shown = std::pow(10.0, -differencePrecision_) / 2.0;
        for (std::size_t index = 0; index < std::min(cells, differences_.size()); ++index) {
            const auto delta = differences_[index];
            if (!std::isfinite(delta) || std::abs(delta) < shown) continue;
            const auto area = valueEditors_[index]->getBounds().reduced(4, 2);
            graphics.setColour(juce::Colours::white.withAlpha(0.85F));
            graphics.drawText((delta > 0.0 ? "+" : "") + number(delta, differencePrecision_), area,
                              juce::Justification::bottomRight, false);
        }
    }
    if (!traceShown_ || trace_.empty()) return;
    // The last seconds of the operating point, fading with age, and where
    // it is now: read where the ECU reads the map, between the cells. Both go
    // round the numbers: on the dyno they stand on the very cell being tuned.
    const auto marked = traceArea();
    for (std::size_t index = 0; index < cells; ++index) {
        const auto& editor = *valueEditors_[index];
        if (!marked.intersects(editor.getBounds())) continue;
        for (const auto& text : editor.getTextBounds({ 0, editor.getTotalNumChars() }))
            graphics.excludeClipRegion(text + editor.getPosition());
    }
    std::optional<juce::Point<float>> previous;
    for (std::size_t index = 0; index < trace_.size(); ++index) {
        const auto point = traceAt(trace_[index].first, trace_[index].second);
        if (!point) return;
        if (previous) {
            const auto age = static_cast<float>(index + 1) / static_cast<float>(trace_.size());
            graphics.setColour(ui::colours::accent.withAlpha(0.15F + 0.75F * age));
            graphics.drawLine({ *previous, *point }, 2.0F);
        }
        previous = point;
    }
    const auto now = juce::Rectangle<float>(24.0F, 24.0F).withCentre(*previous);
    graphics.setColour(juce::Colours::white);
    graphics.drawEllipse(now, 3.5F);
    graphics.setColour(ui::colours::accent);
    graphics.drawEllipse(now, 2.0F);
}

void EcuTunerComponent::showIssues(const calibration::PublishResult& result,
                                   const juce::String& title) {
    juce::String message;
    for (const auto& issue : result.issues) {
        if (message.isNotEmpty()) message << "\n";
        message << utf8(issue.path) << ": " << utf8(issue.message);
    }
    if (message.isEmpty()) message = "The transaction was not published.";
    if (showWarning) showWarning(title, message);
}

void EcuTunerComponent::setTableCompletion(calibration::DraftCompletion complete) {
    completeTables_ = complete;
    hotReloader_->setCompletion(std::move(complete));
}

void EcuTunerComponent::chooseCalibrationToLoad() {
    if (sessionLocked_) return;
    fileChooser_ = std::make_unique<juce::FileChooser>("Load an ECU calibration",
                                                       juce::File {}, "*.ecu.json;*.json");
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode
        | juce::FileBrowserComponent::canSelectFiles, [safe](const juce::FileChooser& chooser) {
        if (!safe) return;
        const auto file = chooser.getResult();
        if (file.existsAsFile() && file.getSize() <= 2 * 1024 * 1024) {
            const auto text = file.loadFileAsString();
            const auto json = text.toStdString();
            const auto result = calibration::publishJson(*safe->store_,
                json,
                { {}, file.getFullPathName().toStdString() }, safe->completeTables_);
            if (result.published) {
                safe->hotReloader_->watch(watchedPath(file));
                safe->reloadFromSnapshot();
                // A loaded file is the new original to compare with.
                safe->original_ = safe->draft_;
                if (safe->referenceName_ == "original") safe->compareWithOriginal();
            } else safe->showIssues(result, "ECU load rejected");
        } else if (file != juce::File {}) {
            ui::showMessage(safe.getComponent(), juce::MessageBoxIconType::WarningIcon,
                "ECU load failed", "File missing or larger than 2 MiB.");
        }
        safe->fileChooser_.reset();
    });
}

void EcuTunerComponent::chooseCalibrationToSave() {
    fileChooser_ = std::make_unique<juce::FileChooser>("Save the ECU calibration",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile("EngineLab.ecu.json"), "*.ecu.json;*.json");
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode
        | juce::FileBrowserComponent::warnAboutOverwriting, [safe](const juce::FileChooser& chooser) {
        if (!safe) return;
        auto file = chooser.getResult();
        if (file != juce::File {}) {
            if (!file.hasFileExtension("json")) file = file.withFileExtension("ecu.json");
            const auto encoded = calibration::CalibrationJson::serialize(*safe->store_->snapshot());
            if (!file.replaceWithText(juce::String::fromUTF8(encoded.data(), static_cast<int>(encoded.size()))))
                ui::showMessage(safe.getComponent(), juce::MessageBoxIconType::WarningIcon,
                    "ECU save failed", "The file could not be written.");
            else {
                safe->hotReloader_->watch(watchedPath(file));
                safe->reloadFromSnapshot();
            }
        }
        safe->fileChooser_.reset();
    });
}

void EcuTunerComponent::compareWithOriginal() {
    reference_ = original_;
    referenceName_ = "original";
    compareButton_.setButtonText("vs original");
    rebuildCells();
}

bool EcuTunerComponent::compareWithJson(const std::string& json, const juce::String& name) {
    auto parsed = calibration::CalibrationJson::parse(json);
    if (!parsed) {
        juce::String message;
        for (const auto& issue : parsed.issues()) message << utf8(issue.path) << ": " << utf8(issue.message) << "\n";
        if (showWarning) showWarning("Not a calibration to compare with", message.trimEnd());
        return false;
    }
    reference_ = parsed.takeValue();
    referenceName_ = name;
    compareButton_.setButtonText("vs " + name);
    rebuildCells();
    return true;
}

void EcuTunerComponent::stopComparing() {
    reference_.reset();
    referenceName_.clear();
    compareButton_.setButtonText("Compare");
    rebuildCells();
}

std::optional<double> EcuTunerComponent::cellDifference(std::size_t index) const {
    if (index >= differences_.size() || !std::isfinite(differences_[index])) return std::nullopt;
    return differences_[index];
}

void EcuTunerComponent::updateDifferences() {
    differences_.clear();
    differencePrecision_ = 2;
    comparisonSummary_.clear();
    if (!reference_ || valueEditors_.empty()) return;
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    if (!cellIds_.empty()) {
        // A group page: each row against the reference's same setting.
        for (const auto& id : cellIds_) {
            const auto* current = draft_.find(id);
            const auto* other = reference_->find(id);
            const auto difference = current != nullptr && other != nullptr
                ? calibration::differenceFrom(*current, *other) : std::nullopt;
            differences_.push_back(difference && difference->size() == 1 ? difference->front() * displayScaleOf(id) : nan);
            if (current != nullptr)
                differencePrecision_ = std::max(differencePrecision_, calibration::metadataOf(*current).displayPrecision);
        }
    } else {
        const auto id = selectedCalibrationId().toStdString();
        const auto* current = draft_.find(id);
        const auto* other = reference_->find(id);
        if (current == nullptr) return;
        differencePrecision_ = calibration::metadataOf(*current).displayPrecision;
        const auto difference = other != nullptr ? calibration::differenceFrom(*current, *other) : std::nullopt;
        if (!difference || difference->size() != valueEditors_.size()) {
            comparisonSummary_ = "Compared with " + referenceName_ + ": it has no such map.";
            descriptionLabel_.setText(comparisonSummary_, juce::dontSendNotification);
            return;
        }
        for (const auto value : *difference) differences_.push_back(value * displayScaleOf(id));
    }
    // Tint: warm above the reference, cool below, grey where equal.
    const auto shown = std::pow(10.0, -differencePrecision_) / 2.0;
    auto largest = 0.0;
    auto low = 0.0;
    auto high = 0.0;
    auto differing = 0;
    for (const auto value : differences_) {
        if (!std::isfinite(value)) continue;
        largest = std::max(largest, std::abs(value));
        low = std::min(low, value);
        high = std::max(high, value);
        if (std::abs(value) >= shown) ++differing;
    }
    for (std::size_t index = 0; index < differences_.size(); ++index) {
        const auto value = differences_[index];
        auto colour = ui::colours::well;
        if (std::isfinite(value) && std::abs(value) >= shown && largest > 0.0) {
            const auto amount = static_cast<float>(std::clamp(std::abs(value) / largest, 0.0, 1.0));
            colour = juce::Colour::fromHSV(value > 0.0 ? 0.03F : 0.60F, 0.35F + 0.4F * amount, 0.30F + 0.25F * amount, 1.0F);
        }
        valueEditors_[index]->setColour(juce::TextEditor::backgroundColourId, colour);
    }
    comparisonSummary_ = "Compared with " + referenceName_ + ": " + juce::String(differing) + " of "
        + juce::String(static_cast<int>(differences_.size())) + " cells differ"
        + (differing > 0 ? utf8(", from ") + number(low, differencePrecision_) + " to +"
                               + number(high, differencePrecision_) : juce::String {})
        + ".";
    descriptionLabel_.setText(comparisonSummary_, juce::dontSendNotification);
}

void EcuTunerComponent::showCompareMenu() {
    juce::PopupMenu menu;
    menu.addItem(1, "With the original (as first opened, or as last loaded)", true, referenceName_ == "original");
    menu.addItem(2, "With a calibration file...");
    menu.addItem(3, "Stop comparing", reference_.has_value());
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&compareButton_), [safe](int choice) {
        if (!safe) return;
        if (choice == 1) safe->compareWithOriginal();
        if (choice == 2) safe->chooseReferenceFile();
        if (choice == 3) safe->stopComparing();
    });
}

void EcuTunerComponent::chooseReferenceFile() {
    fileChooser_ = std::make_unique<juce::FileChooser>("Compare with a calibration file", juce::File {},
                                                       "*.ecu.json;*.json");
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode
        | juce::FileBrowserComponent::canSelectFiles, [safe](const juce::FileChooser& chooser) {
        if (!safe) return;
        const auto file = chooser.getResult();
        if (file.existsAsFile() && file.getSize() <= 2 * 1024 * 1024)
            safe->compareWithJson(file.loadFileAsString().toStdString(), file.getFileName());
        else if (file != juce::File {} && safe->showWarning)
            safe->showWarning("Comparison failed", "File missing or larger than 2 MiB.");
        safe->fileChooser_.reset();
    });
}

void EcuTunerComponent::setAxisEditKeepsValues(bool keep) {
    axisEditKeepsValues_ = keep;
}

bool EcuTunerComponent::commitBreakpoint(bool yAxis, std::size_t index, const juce::String& text) {
    if (rebuilding_) return false;
    const auto id = selectedCalibrationId().toStdString();
    const auto* current = draft_.find(id);
    if (current == nullptr || !cellIds_.empty()) return false;
    const auto restore = [&] { refreshValues(); };
    if (sessionLocked_) {
        restore();
        return false;
    }
    double value = 0.0;
    if (!parseFinite(text.replaceCharacter(',', '.'), value)) {
        if (showWarning) showWarning("Breakpoint not moved", "Type a number.");
        restore();
        return false;
    }
    commitPending();
    current = draft_.find(id);
    if (current == nullptr) return false;
    auto edited = *current;
    std::string error;
    const auto mode = axisEditKeepsValues_ ? calibration::AxisEdit::keepValues : calibration::AxisEdit::reinterpolate;
    if (!calibration::setBreakpoint(edited, yAxis ? calibration::AxisSide::y : calibration::AxisSide::x, index,
                                    value, mode, error)) {
        if (!error.empty() && showWarning) showWarning("Breakpoint not moved", utf8(error));
        restore();
        return false;
    }
    const auto previous = *current;
    if (!publishEdit(std::move(edited), previous)) return false;
    refreshValues();
    return true;
}

juce::String EcuTunerComponent::exportCsv() const {
    if (!cellIds_.empty()) return {};
    const auto id = selectedCalibrationId().toStdString();
    const auto* entry = draft_.find(id);
    return entry != nullptr ? utf8(calibration::entryToCsv(*entry, displayScaleOf(id))) : juce::String {};
}

bool EcuTunerComponent::importCsv(const juce::String& csv) {
    if (sessionLocked_ || !cellIds_.empty()) return false;
    commitPending();
    const auto id = selectedCalibrationId().toStdString();
    const auto* current = draft_.find(id);
    if (current == nullptr) return false;
    auto edited = *current;
    std::string error;
    if (!calibration::entryFromCsv(edited, csv.toStdString(), displayScaleOf(id), error)) {
        if (showWarning) showWarning("CSV not read", utf8(error));
        return false;
    }
    const auto previous = *current;
    if (!publishEdit(std::move(edited), previous)) return false;
    refreshValues();
    statusLabel_.setText("Revision " + juce::String(baseRevision_) + utf8("  ·  CSV read into ") + utf8(id),
                         juce::dontSendNotification);
    return true;
}

void EcuTunerComponent::addCsvItems(juce::PopupMenu& menu) const {
    const auto table = cellIds_.empty() && !exportCsv().isEmpty();
    menu.addItem(1, "Export this map as CSV...", table);
    menu.addItem(2, "Import a CSV into this map...", table && !sessionLocked_);
}

void EcuTunerComponent::showMoreMenu() {
    const auto map = mapPage();
    juce::PopupMenu menu;
    menu.addItem(3, "Load tables...", !sessionLocked_);
    menu.addItem(4, "Save tables...");
    menu.addItem(5, "Reload", !sessionLocked_);
    menu.addSeparator();
    addCsvItems(menu);
    menu.addSeparator();
    // Unticked, the map is read again at the new breakpoint: the engine runs
    // as before.
    menu.addItem(6, "A moved breakpoint keeps the cells' values", map, axisEditKeepsValues_);
    menu.addItem(7, "Show the operating point's trace", map, traceShown_);
    if (vtecOffered_ || antiLagOffered_) menu.addSeparator();
    if (antiLagOffered_)
        menu.addItem(8, "Anti-lag", !sessionLocked_, antiLagButton_.getButtonText() == "Anti-lag on");
    if (vtecOffered_) {
        const auto fitted = draft_.find(calibration::keys::vtecEnabled) != nullptr;
        menu.addItem(9, fitted ? "VTEC" : "Fit VTEC cams", !sessionLocked_, vtecButton_.getButtonText() == "VTEC on");
    }
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&moreButton_), [safe](int choice) {
        if (!safe) return;
        switch (choice) {
            case 1: safe->chooseCsvToExport(); break;
            case 2: safe->chooseCsvToImport(); break;
            case 3: safe->chooseCalibrationToLoad(); break;
            case 4: safe->chooseCalibrationToSave(); break;
            case 5: safe->reloadFromSnapshot(); break;
            case 6: safe->setAxisEditKeepsValues(!safe->axisEditKeepsValues_); break;
            case 7: safe->setTraceShown(!safe->traceShown_); break;
            case 8: safe->pressAntiLagButton(); break;
            case 9: safe->pressVtecButton(); break;
            default: break;
        }
    });
}

void EcuTunerComponent::chooseCsvToExport() {
    const auto csv = exportCsv();
    if (csv.isEmpty()) return;
    fileChooser_ = std::make_unique<juce::FileChooser>("Export the map as CSV",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile(selectedCalibrationId() + ".csv"), "*.csv");
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode
        | juce::FileBrowserComponent::warnAboutOverwriting, [safe, csv](const juce::FileChooser& chooser) {
        if (!safe) return;
        auto file = chooser.getResult();
        if (file != juce::File {}) {
            if (!file.hasFileExtension("csv")) file = file.withFileExtension("csv");
            if (!file.replaceWithText(csv) && safe->showWarning)
                safe->showWarning("CSV export failed", "The file could not be written.");
        }
        safe->fileChooser_.reset();
    });
}

void EcuTunerComponent::chooseCsvToImport() {
    if (sessionLocked_) return;
    fileChooser_ = std::make_unique<juce::FileChooser>("Import a CSV into the map", juce::File {}, "*.csv;*.txt");
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode
        | juce::FileBrowserComponent::canSelectFiles, [safe](const juce::FileChooser& chooser) {
        if (!safe) return;
        const auto file = chooser.getResult();
        if (file.existsAsFile() && file.getSize() <= 2 * 1024 * 1024) safe->importCsv(file.loadFileAsString());
        else if (file != juce::File {} && safe->showWarning)
            safe->showWarning("CSV import failed", "File missing or larger than 2 MiB.");
        safe->fileChooser_.reset();
    });
}

void EcuTunerComponent::timerCallback() {
    updateAppliedText(false);
    if (sessionLocked_) return;
    const auto reload = hotReloader_->poll();
    if (reload.changed) {
        if (reload.published()) reloadFromSnapshot();
        else if (!reload.error.empty())
            ui::showMessage(this, juce::MessageBoxIconType::WarningIcon,
                "ECU hot reload rejected", utf8(reload.error));
    } else if (store_->snapshot()->revision() != baseRevision_
               && std::none_of(valueEditors_.begin(), valueEditors_.end(), [](const auto& editor) {
                   return editor->hasKeyboardFocus(false);
               })) {
        reloadFromSnapshot();
    }
}

void EcuTunerComponent::paint(juce::Graphics& graphics) {
    const auto place = metrics();
    graphics.fillAll(ui::colours::panel);
    graphics.setColour(ui::colours::line);
    graphics.drawHorizontalLine(place.viewTop, static_cast<float>(place.margin),
                                static_cast<float>(getWidth() - place.margin));
    graphics.setColour(ui::colours::label);
    graphics.setFont(11.0F);
    const auto point = ui::fixed(operatingRpm_, 0) + utf8(" rpm  ·  ") + juce::String(operatingLoad_ * 100.0, 1) + " %";
    const auto corner = mapPage() && cellsShown() && !yLabels_.empty();
    if (corner)
        graphics.drawText("Load / rpm", place.margin, place.columnLabelsY, place.gridLeft - place.margin,
                          place.columnLabelsHeight, juce::Justification::centredLeft);
    graphics.drawText(point, operatingTextArea(), juce::Justification::centredRight);
}

bool EcuTunerComponent::compact() const noexcept {
    // The window's own smallest content is larger: it keeps its form.
    return docked_ && (getHeight() < 490 || getWidth() < 700);
}

EcuTunerComponent::Metrics EcuTunerComponent::metrics() const noexcept {
    if (!compact()) return { 12, 116, 20, 88, 108, 138, 116, 120, 76, 46, 112, 26 };
    // The description takes a row of its own where the maps leave one; the
    // line above it takes its place otherwise.
    const auto top = getHeight() >= 380 ? 75 : 57;
    return { 6, top, 16, 44, 54, top + 17, top, top + 4, 52, 40, 140, 18 };
}

void EcuTunerComponent::layOutSwitches(juce::Rectangle<int>& row, int needed) {
    const auto place = [&](juce::Component& button, bool offered) {
        constexpr auto width = 108;
        const auto fits = offered && row.getWidth() - width - 6 >= needed;
        button.setVisible(fits);
        if (!fits) return;
        button.setBounds(row.removeFromRight(width));
        row.removeFromRight(6);
    };
    place(vtecButton_, vtecOffered_);
    place(antiLagButton_, antiLagOffered_);
}

void EcuTunerComponent::layOutHeader() {
    layOutTabs({ 12, 6, getWidth() - 24, 32 });
    auto row = juce::Rectangle<int>(12, 44, getWidth() - 24, 26);
    // The buttons from the left take 494 px.
    layOutSwitches(row, 494);
    const auto fromLeft = [&row](juce::Component& component, int width, int gap) {
        if (!component.isVisible()) return;
        component.setBounds(row.removeFromLeft(width));
        row.removeFromLeft(gap);
    };
    fromLeft(loadButton_, 60, 6);
    fromLeft(saveButton_, 60, 6);
    fromLeft(moreButton_, 60, 16);
    fromLeft(compareButton_, 104, 6);
    fromLeft(viewButton_, 104, 6);
    fromLeft(rowsButton_, 72, 0);
    // What the ECU does with the map, then what the map is.
    appliedRow_ = { 8, 74, getWidth() - 8 - 166, 20 };
    placeAppliedLine();
    descriptionLabel_.setVisible(true);
    descriptionLabel_.setBounds(8, 95, getWidth() - 20, 18);
}

void EcuTunerComponent::layOutCompactHeader() {
    auto top = juce::Rectangle<int>(6, 3, getWidth() - 12, 26);
    if (placementButton_.isVisible()) {
        placementButton_.setBounds(top.removeFromRight(62).reduced(0, 1));
        top.removeFromRight(6);
    }
    layOutTabs(top);
    // The line on the map keeps 360 px; the switches are in the menu where
    // it would have less.
    auto row = juce::Rectangle<int>(6, 32, getWidth() - 12, 22);
    const auto fromRight = [&row](juce::Component& component, int width) {
        if (!component.isVisible()) return;
        component.setBounds(row.removeFromRight(width));
        row.removeFromRight(4);
    };
    fromRight(moreButton_, 52);
    fromRight(compareButton_, 76);
    fromRight(viewButton_, 92);
    fromRight(rowsButton_, 68);
    layOutSwitches(row, 360);
    appliedRow_ = row.withLeft(2);
    placeAppliedLine();
    descriptionLabel_.setVisible(metrics().viewTop > 57);
    descriptionLabel_.setBounds(2, 55, getWidth() - 8, 18);
}

void EcuTunerComponent::layOutTools() {
    auto status = juce::Rectangle<int>(12, getHeight() - 34, getWidth() - 24, 24);
    if (placementButton_.isVisible()) {
        placementButton_.setBounds(status.removeFromRight(72));
        status.removeFromRight(8);
    }
    statusLabel_.setBounds(status.withHeight(22));
    // The tool row fits the window's narrowest content (680 px) exactly;
    // the selection's line goes beside the status when it has no room left.
    auto tools = juce::Rectangle<int>(12, getHeight() - 68, getWidth() - 24, 28);
    for (auto* button : { &stepDownButton_, &stepUpButton_, &percentDownButton_, &percentUpButton_ }) {
        button->setBounds(tools.removeFromLeft(button == &stepDownButton_ || button == &stepUpButton_ ? 38 : 52));
        tools.removeFromLeft(4);
    }
    tools.removeFromLeft(4);
    smoothButton_.setBounds(tools.removeFromLeft(68)); tools.removeFromLeft(4);
    interpolateButton_.setBounds(tools.removeFromLeft(92)); tools.removeFromLeft(10);
    amountBox_.setBounds(tools.removeFromLeft(64)); tools.removeFromLeft(4);
    setButton_.setBounds(tools.removeFromLeft(42)); tools.removeFromLeft(4);
    addButton_.setBounds(tools.removeFromLeft(42)); tools.removeFromLeft(4);
    scaleButton_.setBounds(tools.removeFromLeft(36)); tools.removeFromLeft(10);
    undoButton_.setBounds(tools.removeFromLeft(46)); tools.removeFromLeft(4);
    redoButton_.setBounds(tools.removeFromLeft(46)); tools.removeFromLeft(12);
    if (tools.getWidth() >= 220) {
        selectionLabel_.setBounds(tools);
    } else {
        auto line = statusLabel_.getBounds();
        statusLabel_.setBounds(line.removeFromLeft(line.getWidth() / 2));
        selectionLabel_.setBounds(line);
    }
}

void EcuTunerComponent::layOutCompactTools() {
    auto tools = juce::Rectangle<int>(6, getHeight() - 48, getWidth() - 12, 24);
    const auto place = [&tools](juce::Component& component, int width, int gap) {
        component.setBounds(tools.removeFromLeft(width));
        tools.removeFromLeft(gap);
    };
    place(stepDownButton_, 32, 4);
    place(stepUpButton_, 32, 4);
    place(percentDownButton_, 48, 4);
    place(percentUpButton_, 48, 8);
    place(smoothButton_, 62, 4);
    place(interpolateButton_, 84, 8);
    place(amountBox_, 56, 4);
    place(setButton_, 38, 4);
    place(addButton_, 38, 4);
    place(scaleButton_, 32, 8);
    place(undoButton_, 46, 4);
    place(redoButton_, 46, 0);
    // The operating point takes the line's right end (paint).
    auto line = juce::Rectangle<int>(6, getHeight() - 22, getWidth() - 12 - 130, 18);
    statusLabel_.setBounds(line.removeFromLeft(line.getWidth() * 2 / 5));
    selectionLabel_.setBounds(line);
}

void EcuTunerComponent::resized() {
    const auto narrow = compact();
    const auto place = metrics();
    for (auto* button : { &loadButton_, &saveButton_ }) button->setVisible(!narrow);
    moreButton_.setVisible(true);
    placementButton_.setVisible(onPlacement != nullptr);
    viewButton_.setVisible(mapPage());
    rowsButton_.setVisible(mapPage() && unreachedRows() > 0);
    if (narrow) {
        layOutCompactHeader();
        layOutCompactTools();
    } else {
        layOutHeader();
        layOutTools();
    }
    amountField_.setBounds(amountBox_.getLocalBounds());
    // The drawn map: in the cells' place, or beside them where they keep
    // 46 px each and it has 240.
    const auto whole = juce::Rectangle<int>(place.margin, place.viewTop, std::max(0, getWidth() - 2 * place.margin),
                                            std::max(0, getHeight() - place.viewTop - place.bottom));
    auto cellsRight = getWidth() - place.margin - 6;
    auto drawn = juce::Rectangle<int> {};
    const auto curvePage = mapPage() && yLabels_.empty();
    if (mapPage() && !cellsShown()) {
        drawn = whole;
    } else if (mapPage() && view_ == EcuMapViewMode::tableAndSurface) {
        const auto narrowest = place.gridLeft + static_cast<int>(xCount_) * 46;
        const auto room = cellsRight - narrowest - 10;
        if (curvePage) drawn = whole.withTop(place.gridTop + 44);
        else if (room >= 240) drawn = whole.withLeft(whole.getRight() - std::clamp(getWidth() * 38 / 100, 240, room));
        if (!curvePage && !drawn.isEmpty()) cellsRight = drawn.getX() - 10;
    }

    gridArea_ = {};
    if (!cellIds_.empty()) {
        // A group page: one row per setting, its name then its value, between
        // the description and the tool row. Rows that do not fit at 30 px go
        // on in a second column, and only then get shorter, so no value runs
        // under the tools (audit UA-02).
        const auto available = std::max(1, getHeight() - place.bottom - place.groupTop);
        const auto count = static_cast<int>(std::max<std::size_t>(1, valueEditors_.size()));
        const auto columns = count * 30 > available && getWidth() >= (narrow ? 600 : 680) ? 2 : 1;
        const auto perColumn = (count + columns - 1) / columns;
        const auto rowHeight = std::clamp(available / perColumn, narrow ? place.minimumRowHeight : 22, 40);
        const auto columnWidth = (getWidth() - 2 * place.margin - (columns - 1) * 16) / columns;
        const auto valueWidth = narrow ? 96 : 140;
        const auto labelWidth = std::clamp(columnWidth - valueWidth - 8, 120, 460);
        const auto inset = narrow ? 1 : 2;
        for (std::size_t row = 0; row < valueEditors_.size(); ++row) {
            const auto column = static_cast<int>(row) / perColumn;
            const auto x = place.margin + column * (columnWidth + 16);
            const auto y = place.groupTop + (static_cast<int>(row) % perColumn) * rowHeight;
            if (row < rowLabels_.size()) rowLabels_[row]->setBounds(x, y, labelWidth, rowHeight);
            valueEditors_[row]->setBounds(x + labelWidth + 8, y + inset, valueWidth, rowHeight - 2 * inset);
        }
        mapView_.setBounds({});
        updateViewVisibility();
        return;
    }
    const auto availableWidth = std::max(100, cellsRight - place.gridLeft);
    const auto cellWidth = std::clamp(availableWidth / static_cast<int>(std::max<std::size_t>(1, xCount_)),
                                      place.minimumCellWidth, place.maximumCellWidth);
    // Between the axis labels and the tool row: the ten load rows fit the
    // window's minimum height, and the docked tuner's.
    const auto beside = !curvePage && cellsShown() && !drawn.isEmpty();
    const auto cellHeight = curvePage && !drawn.isEmpty() ? 36
        : std::clamp((getHeight() - place.gridTop - place.bottom)
              / static_cast<int>(std::max<std::size_t>(1, shownRows_)), place.minimumRowHeight, 54);
    const auto gridWidth = cellWidth * static_cast<int>(xCount_);
    const auto originX = place.gridLeft + (beside ? 0 : std::max(0, (availableWidth - gridWidth) / 2));
    // Beside cells at their widest, the relief takes what they leave.
    if (beside) drawn.setLeft(std::min(drawn.getX(), originX + gridWidth + 10));
    const auto originY = place.gridTop;
    const auto inset = narrow ? 1 : 2;
    gridArea_ = { originX, originY, gridWidth, cellHeight * static_cast<int>(std::max<std::size_t>(1, shownRows_)) };
    for (std::size_t x = 0; x < xLabels_.size(); ++x)
        xLabels_[x]->setBounds(originX + static_cast<int>(x) * cellWidth, place.columnLabelsY, cellWidth,
                               place.columnLabelsHeight);
    for (std::size_t y = 0; y < yLabels_.size(); ++y)
        yLabels_[y]->setBounds(place.margin, originY + static_cast<int>(y) * cellHeight, place.rowLabelsWidth,
                               cellHeight);
    for (std::size_t index = 0; index < valueEditors_.size(); ++index) {
        const auto x = index % std::max<std::size_t>(1, xCount_);
        const auto y = index / std::max<std::size_t>(1, xCount_);
        valueEditors_[index]->setBounds(originX + static_cast<int>(x) * cellWidth + inset,
            originY + static_cast<int>(y) * cellHeight + inset, cellWidth - 2 * inset, cellHeight - 2 * inset);
    }
    mapView_.setBounds(drawn);
    updateViewVisibility();
}

void EcuTunerComponent::setView(EcuMapViewMode mode) {
    view_ = mode;
    viewButton_.setButtonText(mode == EcuMapViewMode::table ? "Table"
                              : mode == EcuMapViewMode::curves ? "Curves"
                              : mode == EcuMapViewMode::surface ? "3-D" : "Table + 3-D");
    resized();
    repaint();
}

void EcuTunerComponent::updateViewVisibility() {
    // A table or a curve has views; a page of single values is its rows.
    mapView_.setVisible(mapPage() && !mapView_.getBounds().isEmpty());
    const auto cells = cellsShown() ? shownCells() : 0;
    for (std::size_t index = 0; index < valueEditors_.size(); ++index) valueEditors_[index]->setVisible(index < cells);
    for (auto& label : xLabels_) label->setVisible(cellsShown());
    for (std::size_t row = 0; row < yLabels_.size(); ++row) yLabels_[row]->setVisible(cellsShown() && row < shownRows_);
}

void EcuTunerComponent::showViewMenu() {
    juce::PopupMenu menu;
    const auto item = [&](int id, const char* text, EcuMapViewMode mode) { menu.addItem(id, text, true, view_ == mode); };
    item(4, "Table + 3-D (the surface beside the cells, where the width allows)", EcuMapViewMode::tableAndSurface);
    item(1, "Table (the cells alone)", EcuMapViewMode::table);
    item(2, "Curves (one line a load, against speed)", EcuMapViewMode::curves);
    item(3, "3-D (the surface alone; drag to turn, double-click to reset)", EcuMapViewMode::surface);
    auto safe = juce::Component::SafePointer<EcuTunerComponent>(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&viewButton_), [safe](int choice) {
        if (!safe || choice == 0) return;
        safe->setView(choice == 1 ? EcuMapViewMode::table
                      : choice == 2 ? EcuMapViewMode::curves
                      : choice == 3 ? EcuMapViewMode::surface : EcuMapViewMode::tableAndSurface);
    });
}

bool EcuMapView::asSurface(const Data& data) const {
    return !data.curve && (owner_.view_ == EcuMapViewMode::surface || owner_.view_ == EcuMapViewMode::tableAndSurface);
}

bool EcuMapView::collect(Data& data) const {
    const auto& tuner = owner_;
    if (!tuner.cellIds_.empty()) return false;
    const auto id = tuner.selectedCalibrationId().toStdString();
    const auto* entry = tuner.draft_.find(id);
    if (entry == nullptr) return false;
    const auto scale = tuner.displayScaleOf(id);
    data.precision = calibration::metadataOf(*entry).displayPrecision;
    if (const auto* curve = std::get_if<calibration::CalibrationCurve1D>(entry)) {
        data.curve = true;
        data.xs = curve->axis.breakpoints;
        data.ys = { 0.0 };
        data.values = curve->values;
    } else if (const auto* table = std::get_if<calibration::CalibrationTable2D>(entry)) {
        data.xs = table->xAxis.breakpoints;
        data.ys = table->yAxis.breakpoints;
        data.values = table->values;
    } else {
        return false;
    }
    data.columns = data.xs.size();
    data.rows = data.ys.size();
    if (data.columns == 0 || data.rows == 0 || data.values.size() != data.columns * data.rows) return false;
    for (auto& value : data.values) value *= scale;
    data.reference.assign(data.values.size(), std::numeric_limits<double>::quiet_NaN());
    if (tuner.differences_.size() == data.values.size())
        for (std::size_t index = 0; index < data.values.size(); ++index)
            data.reference[index] = data.values[index] - tuner.differences_[index];
    data.colourMinimum = *std::min_element(data.values.begin(), data.values.end());
    data.colourMaximum = *std::max_element(data.values.begin(), data.values.end());
    if (!data.curve && owner_.shownRows_ > 0 && owner_.shownRows_ < data.rows) {
        // The rows folded away in the table are not drawn either.
        data.rows = owner_.shownRows_;
        data.ys.resize(data.rows);
        data.values.resize(data.rows * data.columns);
        data.reference.resize(data.values.size());
    }
    data.minimum = *std::min_element(data.values.begin(), data.values.end());
    data.maximum = *std::max_element(data.values.begin(), data.values.end());
    for (const auto value : data.reference)
        if (std::isfinite(value)) {
            data.minimum = std::min(data.minimum, value);
            data.maximum = std::max(data.maximum, value);
        }
    if (data.maximum - data.minimum < 1.0e-9) {
        data.minimum -= 1.0;
        data.maximum += 1.0;
    }
    if (tuner.traceShown_) {
        data.operating = calibration::operatingCell(*entry, tuner.operatingRpm_, tuner.operatingLoad_);
        if (data.operating) {
            // The map read where the ECU reads it: bilinear between the cells.
            const auto at = [&](std::size_t column, std::size_t row) {
                return data.values[std::min(row, data.rows - 1) * data.columns + std::min(column, data.columns - 1)];
            };
            const auto column = static_cast<std::size_t>(data.operating->column);
            const auto row = static_cast<std::size_t>(data.operating->row);
            const auto u = data.operating->column - static_cast<double>(column);
            const auto v = data.operating->row - static_cast<double>(row);
            data.operatingValue = std::lerp(std::lerp(at(column, row), at(column + 1, row), u),
                                            std::lerp(at(column, row + 1), at(column + 1, row + 1), u), v);
        }
    }
    return true;
}

juce::Rectangle<float> EcuMapView::plotArea(bool surface) const {
    auto area = getLocalBounds().toFloat();
    if (surface) {
        area.reduce(28.0F, 0.0F);
        area.removeFromTop(8.0F);
        area.removeFromBottom(34.0F);
        return area;
    }
    area.removeFromLeft(58.0F);
    area.removeFromRight(60.0F);
    area.removeFromTop(12.0F);
    area.removeFromBottom(30.0F);
    return area;
}

juce::Point<float> EcuMapView::curvePoint(const Data& data, double x, double value) const {
    const auto area = plotArea(false);
    const auto xSpan = std::max(1.0e-9, data.xs.back() - data.xs.front());
    const auto ySpan = data.maximum - data.minimum;
    const auto low = data.minimum - 0.05 * ySpan;
    const auto high = data.maximum + 0.05 * ySpan;
    return { area.getX() + static_cast<float>((x - data.xs.front()) / xSpan) * area.getWidth(),
             area.getBottom() - static_cast<float>((value - low) / (high - low)) * area.getHeight() };
}

namespace {

/** A grid position on the unit square and its height, turned and tilted:
 *  x across the screen, y down it, and the depth (larger: nearer). */
struct Projected final {
    double x { 0.0 };
    double y { 0.0 };
    double depth { 0.0 };
};

[[nodiscard]] Projected project(double u, double v, double w, double yaw, double pitch) {
    const auto x = u - 0.5;
    const auto y = v - 0.5;
    const auto z = w * 0.55;
    const auto turnedX = x * std::cos(yaw) - y * std::sin(yaw);
    const auto turnedY = x * std::sin(yaw) + y * std::cos(yaw);
    return { turnedX, turnedY * std::sin(pitch) - z * std::cos(pitch), turnedY };
}

} // namespace

juce::Point<float> EcuMapView::surfacePoint(const Data& data, double column, double row, double value) const {
    const auto u = data.columns > 1 ? column / static_cast<double>(data.columns - 1) : 0.5;
    const auto v = data.rows > 1 ? row / static_cast<double>(data.rows - 1) : 0.5;
    const auto w = (value - data.minimum) / (data.maximum - data.minimum);
    // The box the surface lives in sets the scale, so the drawing does not
    // jump when a value changes.
    auto left = 1.0e9, right = -1.0e9, top = 1.0e9, bottom = -1.0e9;
    for (const auto cu : { 0.0, 1.0 })
        for (const auto cv : { 0.0, 1.0 })
            for (const auto cw : { 0.0, 1.0 }) {
                const auto corner = project(cu, cv, cw, yaw_, pitch_);
                left = std::min(left, corner.x);
                right = std::max(right, corner.x);
                top = std::min(top, corner.y);
                bottom = std::max(bottom, corner.y);
            }
    const auto area = plotArea(true);
    const auto scale = std::min(static_cast<double>(area.getWidth()) / std::max(1.0e-9, right - left),
                                static_cast<double>(area.getHeight()) / std::max(1.0e-9, bottom - top));
    const auto point = project(u, v, w, yaw_, pitch_);
    return { static_cast<float>(area.getCentreX() + (point.x - (left + right) / 2.0) * scale),
             static_cast<float>(area.getCentreY() + (point.y - (top + bottom) / 2.0) * scale) };
}

float EcuMapView::surfaceDepth(const Data& data, double column, double row) const {
    const auto u = data.columns > 1 ? column / static_cast<double>(data.columns - 1) : 0.5;
    const auto v = data.rows > 1 ? row / static_cast<double>(data.rows - 1) : 0.5;
    return static_cast<float>(project(u, v, 0.0, yaw_, pitch_).depth);
}

std::optional<juce::Point<float>> EcuMapView::pointOf(std::size_t index) const {
    Data data;
    if (!isVisible() || !collect(data) || index >= data.values.size()) return std::nullopt;
    return pointOf(data, index);
}

juce::Point<float> EcuMapView::pointOf(const Data& data, std::size_t index) const {
    const auto column = index % data.columns;
    const auto row = index / data.columns;
    if (asSurface(data))
        return surfacePoint(data, static_cast<double>(column), static_cast<double>(row), data.values[index]);
    return curvePoint(data, data.xs[column], data.values[index]);
}

std::optional<std::size_t> EcuMapView::cellNear(juce::Point<float> position) const {
    Data data;
    if (!isVisible() || !collect(data)) return std::nullopt;
    std::optional<std::size_t> nearest;
    auto distance = 40.0F;
    for (std::size_t index = 0; index < data.values.size(); ++index) {
        const auto away = pointOf(data, index).getDistanceFrom(position);
        if (away >= distance) continue;
        distance = away;
        nearest = index;
    }
    return nearest;
}

std::optional<juce::Point<float>> EcuMapView::operatingPoint() const {
    Data data;
    if (!isVisible() || !collect(data) || !data.operating) return std::nullopt;
    if (asSurface(data))
        return surfacePoint(data, data.operating->column, data.operating->row, data.operatingValue);
    const auto column = static_cast<std::size_t>(data.operating->column);
    const auto next = std::min(column + 1, data.columns - 1);
    const auto x = std::lerp(data.xs[column], data.xs[next], data.operating->column - static_cast<double>(column));
    return curvePoint(data, x, data.operatingValue);
}

void EcuMapView::setOrientation(double yaw, double pitch) {
    yaw_ = yaw;
    pitch_ = std::clamp(pitch, 0.12, 1.45);
    repaint();
}

void EcuMapView::mouseDown(const juce::MouseEvent&) {
    dragYaw_ = yaw_;
    dragPitch_ = pitch_;
}

void EcuMapView::mouseDrag(const juce::MouseEvent& event) {
    Data data;
    // A click's own small movement does not turn it.
    if (!event.mouseWasDraggedSinceMouseDown() || !collect(data) || !asSurface(data)) return;
    setOrientation(dragYaw_ + event.getDistanceFromDragStartX() * 0.01,
                   dragPitch_ + event.getDistanceFromDragStartY() * 0.01);
}

void EcuMapView::mouseUp(const juce::MouseEvent& event) {
    if (event.mouseWasDraggedSinceMouseDown()) return;
    const auto cell = cellNear(event.position);
    if (!cell) return;
    // As a click on the cell itself: the keyboard goes to it too.
    owner_.commitPending();
    owner_.clickCell(*cell, event.mods);
    owner_.focusCell(*cell);
}

void EcuMapView::mouseDoubleClick(const juce::MouseEvent&) { setOrientation(0.65, 0.62); }

EcuMapView::EcuMapView(EcuTunerComponent& owner) : owner_(owner) { setOpaque(true); }

bool EcuMapView::Still::sameAs(const Still& other) const {
    // A reference's gaps are NaN, equal to nothing: compared apart.
    const auto alike = [](double a, double b) { return a == b || (std::isnan(a) && std::isnan(b)); };
    return surface == other.surface && bounds == other.bounds && scale == other.scale && yaw == other.yaw
        && pitch == other.pitch && colourMinimum == other.colourMinimum && colourMaximum == other.colourMaximum
        && xs == other.xs && ys == other.ys && values == other.values && selection == other.selection
        && std::equal(reference.begin(), reference.end(), other.reference.begin(), other.reference.end(), alike);
}

void EcuMapView::paint(juce::Graphics& graphics) {
    Data data;
    if (!collect(data)) {
        graphics.fillAll(ui::colours::well);
        return;
    }
    const auto surface = asSurface(data);
    const auto scale = static_cast<double>(graphics.getInternalContext().getPhysicalPixelScaleFactor());
    Still still { data.xs, data.ys, data.values, data.reference, owner_.selection_,
                  data.colourMinimum, data.colourMaximum, yaw_, pitch_, scale, getLocalBounds(), surface };
    if (!drawing_.isValid() || !still.sameAs(still_)) {
        still_ = std::move(still);
        drawing_ = juce::Image(juce::Image::RGB, std::max(1, juce::roundToInt(getWidth() * scale)),
                               std::max(1, juce::roundToInt(getHeight() * scale)), false);
        juce::Graphics kept(drawing_);
        kept.addTransform(juce::AffineTransform::scale(static_cast<float>(scale)));
        kept.fillAll(ui::colours::well);
        kept.setColour(ui::colours::line);
        kept.drawRect(getLocalBounds(), 1);
        if (surface) paintSurface(kept, data);
        else paintCurves(kept, data);
    }
    graphics.drawImage(drawing_, getLocalBounds().toFloat());
    const auto now = operatingPoint();
    if (!now) return;
    if (!surface) {
        const auto area = plotArea(false);
        graphics.setColour(ui::colours::accent.withAlpha(0.35F));
        graphics.drawVerticalLine(static_cast<int>(now->x), area.getY(), area.getBottom());
    }
    const auto dot = juce::Rectangle<float>(11.0F, 11.0F).withCentre(*now);
    graphics.setColour(ui::colours::accent);
    graphics.fillEllipse(dot);
    graphics.setColour(juce::Colours::white);
    graphics.drawEllipse(dot, 2.0F);
}

void EcuMapView::paintCurves(juce::Graphics& graphics, const Data& data) const {
    const auto area = plotArea(false);
    graphics.setFont(juce::FontOptions(11.0F));
    // The value axis: five ticks over the map's range.
    const auto ySpan = data.maximum - data.minimum;
    for (int tick = 0; tick <= 4; ++tick) {
        const auto value = data.minimum + ySpan * tick / 4.0;
        const auto y = curvePoint(data, data.xs.front(), value).y;
        graphics.setColour(ui::colours::line);
        graphics.drawHorizontalLine(static_cast<int>(y), area.getX(), area.getRight());
        graphics.setColour(ui::colours::label);
        graphics.drawText(number(value, data.precision), juce::Rectangle<float>(4.0F, y - 8.0F, 50.0F, 16.0F),
                          juce::Justification::centredRight);
    }
    // The speed axis: a tick a breakpoint, labelled where they do not crowd.
    auto lastLabel = -1.0e9F;
    for (const auto breakpoint : data.xs) {
        const auto x = curvePoint(data, breakpoint, data.minimum).x;
        graphics.setColour(ui::colours::line.withAlpha(0.6F));
        graphics.drawVerticalLine(static_cast<int>(x), area.getY(), area.getBottom());
        if (x - lastLabel < 44.0F) continue;
        lastLabel = x;
        graphics.setColour(ui::colours::label);
        graphics.drawText(number(breakpoint, 0), juce::Rectangle<float>(x - 30.0F, area.getBottom() + 6.0F, 60.0F, 16.0F),
                          juce::Justification::centred);
    }
    const auto selected = [&](std::size_t index) {
        return std::find(owner_.selection_.begin(), owner_.selection_.end(), index) != owner_.selection_.end();
    };
    for (std::size_t row = 0; row < data.rows; ++row) {
        // Low load cool, high load warm.
        const auto amount = data.rows > 1 ? static_cast<float>(row) / static_cast<float>(data.rows - 1) : 0.0F;
        const auto colour = data.curve ? ui::colours::accent : juce::Colour::fromHSV(0.60F - 0.58F * amount, 0.62F, 0.92F, 1.0F);
        juce::Path line;
        juce::Path reference;
        auto referenceStarted = false;
        for (std::size_t column = 0; column < data.columns; ++column) {
            const auto index = row * data.columns + column;
            const auto point = curvePoint(data, data.xs[column], data.values[index]);
            if (column == 0) line.startNewSubPath(point);
            else line.lineTo(point);
            if (std::isfinite(data.reference[index])) {
                const auto was = curvePoint(data, data.xs[column], data.reference[index]);
                if (!referenceStarted) reference.startNewSubPath(was);
                else reference.lineTo(was);
                referenceStarted = true;
            }
        }
        if (referenceStarted) {
            juce::Path dashed;
            const std::array<float, 2> dashes { 4.0F, 3.0F };
            juce::PathStrokeType(1.0F).createDashedStroke(dashed, reference, dashes.data(), 2);
            graphics.setColour(colour.withAlpha(0.45F));
            graphics.fillPath(dashed);
        }
        graphics.setColour(colour);
        graphics.strokePath(line, juce::PathStrokeType(1.8F));
        for (std::size_t column = 0; column < data.columns; ++column) {
            const auto index = row * data.columns + column;
            const auto point = curvePoint(data, data.xs[column], data.values[index]);
            const auto size = selected(index) ? 8.0F : 4.0F;
            graphics.setColour(selected(index) ? ui::colours::intake : colour);
            graphics.fillEllipse(juce::Rectangle<float>(size, size).withCentre(point));
        }
        if (!data.curve) {
            const auto end = curvePoint(data, data.xs.back(), data.values[row * data.columns + data.columns - 1]);
            graphics.setColour(colour);
            graphics.drawText(number(data.ys[row], 2), juce::Rectangle<float>(end.x + 6.0F, end.y - 7.0F, 48.0F, 14.0F),
                              juce::Justification::centredLeft);
        }
    }
    graphics.setColour(ui::colours::muted);
    graphics.drawText(data.curve ? juce::String("one value a breakpoint") : juce::String("one line a load (right)"),
                      juce::Rectangle<float>(area.getX(), 0.0F, area.getWidth(), 12.0F), juce::Justification::centredLeft);
}

void EcuMapView::paintSurface(juce::Graphics& graphics, const Data& data) const {
    // Painter's order: the far quads first.
    struct Quad final {
        std::size_t column;
        std::size_t row;
        float depth;
    };
    std::vector<Quad> quads;
    for (std::size_t row = 0; row + 1 < data.rows; ++row)
        for (std::size_t column = 0; column + 1 < data.columns; ++column)
            quads.push_back({ column, row, surfaceDepth(data, static_cast<double>(column) + 0.5,
                                                         static_cast<double>(row) + 0.5) });
    std::sort(quads.begin(), quads.end(), [](const Quad& a, const Quad& b) { return a.depth < b.depth; });
    const auto value = [&](std::size_t column, std::size_t row) { return data.values[row * data.columns + column]; };
    const auto at = [&](std::size_t column, std::size_t row) {
        return surfacePoint(data, static_cast<double>(column), static_cast<double>(row), value(column, row));
    };
    // The floor's outline, under the surface.
    graphics.setColour(ui::colours::line);
    juce::Path floor;
    floor.startNewSubPath(surfacePoint(data, 0.0, 0.0, data.minimum));
    floor.lineTo(surfacePoint(data, static_cast<double>(data.columns - 1), 0.0, data.minimum));
    floor.lineTo(surfacePoint(data, static_cast<double>(data.columns - 1), static_cast<double>(data.rows - 1), data.minimum));
    floor.lineTo(surfacePoint(data, 0.0, static_cast<double>(data.rows - 1), data.minimum));
    floor.closeSubPath();
    graphics.strokePath(floor, juce::PathStrokeType(1.0F));
    // The axes' ends, on the floor: the surface hides one it covers.
    graphics.setFont(juce::FontOptions(11.0F));
    graphics.setColour(ui::colours::label);
    const auto label = [&](double column, double row, const juce::String& text) {
        const auto point = surfacePoint(data, column, row, data.minimum);
        const auto place = juce::Rectangle<float>(point.x - 40.0F, point.y + 2.0F, 80.0F, 14.0F)
                               .constrainedWithin(getLocalBounds().toFloat().reduced(2.0F));
        graphics.drawText(text, place, juce::Justification::centred);
    };
    const auto lastColumn = static_cast<double>(data.columns - 1);
    const auto lastRow = static_cast<double>(data.rows - 1);
    label(0.0, 0.0, number(data.xs.front(), 0) + " rpm, " + number(data.ys.front(), 2));
    label(lastColumn, 0.0, number(data.xs.back(), 0) + " rpm");
    label(0.0, lastRow, "load " + number(data.ys.back(), 2));
    for (const auto& quad : quads) {
        juce::Path face;
        face.startNewSubPath(at(quad.column, quad.row));
        face.lineTo(at(quad.column + 1, quad.row));
        face.lineTo(at(quad.column + 1, quad.row + 1));
        face.lineTo(at(quad.column, quad.row + 1));
        face.closeSubPath();
        const auto mean = (value(quad.column, quad.row) + value(quad.column + 1, quad.row)
                           + value(quad.column, quad.row + 1) + value(quad.column + 1, quad.row + 1)) / 4.0;
        graphics.setColour(cellColour(mean, data.colourMinimum, data.colourMaximum).brighter(0.25F));
        graphics.fillPath(face);
        graphics.setColour(juce::Colours::black.withAlpha(0.45F));
        graphics.strokePath(face, juce::PathStrokeType(0.8F));
    }
    for (const auto index : owner_.selection_) {
        if (index >= data.values.size()) continue;
        const auto point = at(index % data.columns, index / data.columns);
        graphics.setColour(ui::colours::intake);
        graphics.fillEllipse(juce::Rectangle<float>(7.0F, 7.0F).withCentre(point));
    }
    graphics.setColour(ui::colours::muted);
    graphics.drawText("click: select, drag: turn" + (getWidth() < 300 ? juce::String {} : "   "
                          + number(data.minimum, data.precision) + " to " + number(data.maximum, data.precision)),
                      getLocalBounds().toFloat().removeFromBottom(16.0F).reduced(8.0F, 0.0F),
                      juce::Justification::centredRight);
}

EcuTunerWindow::EcuTunerWindow()
    : juce::DocumentWindow(utf8("EngineLab - ECU tuner"), ui::colours::panel,
                           juce::DocumentWindow::closeButton, true) {
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(720, 520, 1'400, 900);
    ui::centreWithinScreen(*this, 980, 620);
}

EcuTunerWindow::~EcuTunerWindow() { clearContentComponent(); }

void EcuTunerWindow::closeButtonPressed() { setVisible(false); }

void EcuTunerWindow::show(EcuTunerComponent& tuner) {
    // The window keeps its size: the tuner takes it.
    setContentNonOwned(&tuner, false);
    tuner.setVisible(true);
    setVisible(true);
    toFront(true);
}

void EcuTunerWindow::release() {
    setVisible(false);
    clearContentComponent();
}

} // namespace enginelab
