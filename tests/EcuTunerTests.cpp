// The ECU tuner's map editor, built for real on a catalogue engine's tables:
// the keyboard, copy and paste, "set to", CSV, axes, the operating point's
// trace, the comparison and the views. No window is shown; every edit goes
// through the same live store as the app's.
// ENGINELAB_SNAPSHOT_DIR, when set, receives a PNG of each screen checked.

#include <enginelab/app/EcuTunerWindow.hpp>
#include <enginelab/calibration/CalibrationEditing.hpp>
#include <enginelab/calibration/CalibrationJson.hpp>
#include <enginelab/calibration/CalibrationStore.hpp>
#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

namespace {

namespace calibration = enginelab::calibration;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void snapshot(juce::Component& component, const char* name) {
    const auto directory = juce::SystemStats::getEnvironmentVariable("ENGINELAB_SNAPSHOT_DIR", {});
    if (directory.isEmpty()) return;
    const auto image = component.createComponentSnapshot(component.getLocalBounds(), true, 1.0F);
    juce::File file = juce::File(directory).getChildFile(name);
    (void)file.deleteFile();
    juce::FileOutputStream stream(file);
    juce::PNGImageFormat png;
    require(stream.openedOk() && png.writeImageToStream(image, stream), "a snapshot is written");
}

[[nodiscard]] juce::KeyPress key(int code, juce::ModifierKeys mods = {}) { return juce::KeyPress(code, mods, 0); }
[[nodiscard]] juce::KeyPress ctrl(char letter) {
    return juce::KeyPress(letter, juce::ModifierKeys::commandModifier, 0);
}

/** The published AFR table now. */
[[nodiscard]] calibration::CalibrationTable2D afrTable(const calibration::CalibrationStore& store) {
    const auto published = store.snapshot();
    const auto* entry = published->find(calibration::keys::targetAirFuelRatio);
    require(entry != nullptr && std::holds_alternative<calibration::CalibrationTable2D>(*entry),
            "the engine has a target AFR table");
    return std::get<calibration::CalibrationTable2D>(*entry);
}

[[nodiscard]] bool near(double a, double b, double tolerance = 1.0e-9) { return std::abs(a - b) <= tolerance; }

struct Bench final {
    std::shared_ptr<calibration::CalibrationStore> store = std::make_shared<calibration::CalibrationStore>();
    std::unique_ptr<enginelab::EcuTunerComponent> tuner;
    juce::String clipboard;
    juce::String warning;

    explicit Bench(const enginelab::EngineConfig& config) {
        require(store->publish(calibration::makeDefaultEcuCalibration(config), { 0, "engine-default" }).published,
                "the default calibration publishes");
        tuner = std::make_unique<enginelab::EcuTunerComponent>(store);
        tuner->setSize(980, 620);
        tuner->writeClipboard = [this](const juce::String& text) { clipboard = text; };
        tuner->readClipboard = [this] { return clipboard; };
        tuner->showWarning = [this](const juce::String& title, const juce::String& message) {
            warning = title + ": " + message;
        };
        tuner->showPage(std::string(calibration::keys::targetAirFuelRatio));
        require(tuner->shownPageId() == juce::String(std::string(calibration::keys::targetAirFuelRatio)),
                "the tuner shows the AFR table");
    }
};

void checkKeyboardAndClipboard(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto columns = original.xAxis.breakpoints.size();
    require(columns >= 4 && original.yAxis.breakpoints.size() >= 4, "the AFR table is at least 4 x 4");

    // The arrows move the selected cell; Shift extends the block.
    tuner.selectCell(0);
    require(tuner.handleKey(key(juce::KeyPress::rightKey)) && tuner.selectedCells() == std::vector<std::size_t> { 1 },
            "Right moves to the next column");
    require(tuner.handleKey(key(juce::KeyPress::downKey)) && tuner.selectedCells() == std::vector<std::size_t> { 1 + columns },
            "Down moves to the next row");
    tuner.handleKey(key(juce::KeyPress::upKey));
    tuner.handleKey(key(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier));
    tuner.handleKey(key(juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier));
    require(tuner.selectedCells() == std::vector<std::size_t> { 1, 2, 1 + columns, 2 + columns },
            "Shift and the arrows select a 2 x 2 block");
    tuner.handleKey(key(juce::KeyPress::leftKey));
    require(tuner.selectedCells() == std::vector<std::size_t> { 1 + columns }, "an arrow alone collapses the block");
    tuner.selectCell(0);
    tuner.handleKey(key(juce::KeyPress::leftKey));
    tuner.handleKey(key(juce::KeyPress::upKey));
    require(tuner.selectedCells() == std::vector<std::size_t> { 0 }, "the arrows stop at the edges");
    tuner.handleKey(key(juce::KeyPress::tabKey));
    require(tuner.selectedCells() == std::vector<std::size_t> { 1 }, "Tab moves along the row");

    // Ctrl+C then Ctrl+V: a 2 x 2 block copied to the bottom-right corner.
    tuner.selectCell(0);
    tuner.handleKey(key(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier));
    tuner.handleKey(key(juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier));
    require(tuner.handleKey(ctrl('C')), "Ctrl+C is taken");
    const auto lines = juce::StringArray::fromLines(bench.clipboard.trimEnd());
    require(lines.size() == 2 && juce::StringArray::fromTokens(lines[0], "\t", "").size() == 2,
            "the clipboard holds the 2 x 2 block, tabs and newlines: " + bench.clipboard.toStdString());
    const auto rows = original.yAxis.breakpoints.size();
    const auto corner = (rows - 2) * columns + columns - 2;
    tuner.selectCell(corner);
    require(tuner.handleKey(ctrl('V')), "Ctrl+V is taken");
    auto pasted = afrTable(*bench.store);
    const auto digits = std::pow(10.0, original.metadata.displayPrecision);
    const auto shown = [&](std::size_t index) { return std::round(original.values[index] * digits) / digits; };
    require(near(pasted.values[corner], shown(0), 1.0e-6) && near(pasted.values[corner + 1], shown(1), 1.0e-6)
                && near(pasted.values[corner + columns], shown(columns), 1.0e-6)
                && near(pasted.values[corner + columns + 1], shown(columns + 1), 1.0e-6),
            "the block lands at the selected cell, live in the store");
    require(tuner.selectedCells().size() == 4, "the pasted block becomes the selection");
    require(tuner.cellText(corner) == tuner.cellText(0), "the cells show the pasted values");
    require(tuner.handleKey(ctrl('Z')) && afrTable(*bench.store).values == original.values,
            "Ctrl+Z takes the whole paste back in one step");
    require(tuner.handleKey(ctrl('Y')) && afrTable(*bench.store).values == pasted.values, "Ctrl+Y puts it back");

    // A spreadsheet's text (a French one's 13,2), and one value filling a
    // selection.
    tuner.selectCell(0);
    require(tuner.pasteText("13,2;12,8\n12,5;12,1\n"), "a French spreadsheet's block pastes");
    pasted = afrTable(*bench.store);
    require(near(pasted.values[0], 13.2) && near(pasted.values[1], 12.8) && near(pasted.values[columns], 12.5)
                && near(pasted.values[columns + 1], 12.1), "its decimal commas read as points");
    require(tuner.handleKey(ctrl('A')) && tuner.selectedCells().size() == columns * rows, "Ctrl+A selects every cell");
    require(tuner.pasteText("14.1"), "one value pastes on a selection");
    const auto filled = afrTable(*bench.store).values;
    require(std::all_of(filled.begin(), filled.end(), [](double value) { return near(value, 14.1); }),
            "one value pasted fills the whole selection");
    require(!tuner.pasteText("not a number"), "text that is not a block of numbers changes nothing");

    // Page Up steps the selection by one step (0.1 on a two-decimal map).
    tuner.selectCell(0);
    require(tuner.handleKey(key(juce::KeyPress::pageUpKey)) && near(afrTable(*bench.store).values[0], 14.2, 1.0e-9),
            "Page Up steps the selected cell up");

    // A locked tuner (a dyno run) pastes nothing.
    tuner.setSessionLocked(true);
    const auto locked = afrTable(*bench.store).values;
    tuner.selectCell(0);
    require(!tuner.pasteText("12.0") && afrTable(*bench.store).values == locked, "a locked tuner pastes nothing");
    snapshot(tuner, "ecu-tuner-keyboard.png");
}

template <typename T>
[[nodiscard]] T* child(juce::Component& parent, const std::function<bool(T&)>& match) {
    for (auto* component : parent.getChildren())
        if (auto* typed = dynamic_cast<T*>(component); typed != nullptr && match(*typed)) return typed;
    return nullptr;
}

[[nodiscard]] juce::TextButton& button(juce::Component& parent, const juce::String& text) {
    auto* found = child<juce::TextButton>(parent, [&](juce::TextButton& candidate) {
        return candidate.getButtonText() == text;
    });
    require(found != nullptr, "the tuner has a " + text.toStdString() + " button");
    return *found;
}

void checkSetTo(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto columns = original.xAxis.breakpoints.size();
    auto* amount = &tuner.amountField();
    require(amount->isShowing() || amount->getParentComponent() != nullptr, "the tool row has an amount field");
    tuner.selectCell(0);
    tuner.handleKey(key(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier));
    tuner.handleKey(key(juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier));
    const std::vector<std::size_t> block { 0, 1, columns, columns + 1 };
    const auto blockIs = [&](double expected) {
        const auto values = afrTable(*bench.store).values;
        return std::all_of(block.begin(), block.end(), [&](std::size_t index) { return near(values[index], expected); });
    };
    amount->setText("13", false);
    button(tuner, "Set").onClick();
    require(blockIs(13.0), "Set sets every selected cell to the number");
    require(near(afrTable(*bench.store).values[2], original.values[2]), "a cell outside the selection keeps its value");
    amount->setText("0,5", false);
    button(tuner, "Add").onClick();
    require(blockIs(13.5), "Add adds the number (a decimal comma reads)");
    amount->setText("-10", false);
    button(tuner, "%").onClick();
    require(blockIs(13.5 * 0.9), "% scales by the number in percent");
    amount->setText("12.25", false);
    amount->onReturnKey();
    require(blockIs(12.25), "Enter in the field sets the selection");
    amount->setText("abc", false);
    button(tuner, "Set").onClick();
    require(blockIs(12.25), "a field that is not a number changes nothing");
    amount->setText("99", false);
    button(tuner, "Set").onClick();
    require(blockIs(original.metadata.hardLimits.maximum.value_or(99.0)), "Set clamps to the map's hard limits");
    require(tuner.handleKey(ctrl('Z')) && blockIs(12.25), "Set is one undo step");

    // On methanol the map reads in methanol AFR: Set takes that number.
    constexpr double methanol = 6.47;
    tuner.setFuel("Methanol M100", methanol, false);
    tuner.selectCell(0);
    amount->setText("5.8", false);
    button(tuner, "Set").onClick();
    const auto scale = methanol / calibration::ecuLimits::petrolStoichiometricAirFuelRatio;
    require(near(afrTable(*bench.store).values[0], 5.8 / scale), "Set on methanol stores petrol AFR");
    require(tuner.cellText(0) == "5.80", "and the cell reads the methanol AFR typed");

    tuner.setSessionLocked(true);
    amount->setText("11", false);
    button(tuner, "Set").onClick();
    require(near(afrTable(*bench.store).values[0], 5.8 / scale), "a locked tuner sets nothing");
    tuner.setSessionLocked(false);
    tuner.setSize(720 - 16, 520 - 30);
    for (const auto* name : { "Set", "Add", "%", "Undo", "Redo" }) {
        const juce::String text { name };
        const auto& tool = button(tuner, text);
        require(tool.getRight() <= tuner.getWidth() - 12, std::string("at the narrowest window ") + name + " fits");
    }
    snapshot(tuner, "ecu-tuner-set-to.png");
}

/** The cells' own fields, in the map's order. */
[[nodiscard]] std::vector<juce::TextEditor*> cellFields(juce::Component& tuner) {
    std::vector<juce::TextEditor*> fields;
    for (auto* component : tuner.getChildren())
        if (auto* field = dynamic_cast<juce::TextEditor*>(component)) fields.push_back(field);
    return fields;
}

/** Types `text` in cell `index` as the keyboard does: each key seen by the
 *  tuner first, the number then in the field (not taken yet). */
void typeInCell(enginelab::EcuTunerComponent& tuner, std::size_t index, const juce::String& text) {
    for (auto letter = text.getCharPointer(); !letter.isEmpty(); ++letter)
        require(!tuner.cellKeyPressed(juce::KeyPress(static_cast<int>(*letter), {}, *letter), index),
                "a digit goes on to the cell's field");
    cellFields(tuner)[index]->setText(text, false);
}

void checkTypingOverABlock(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto columns = original.xAxis.breakpoints.size();
    const std::vector<std::size_t> block { 0, 1, columns, columns + 1 };
    const auto selectBlock = [&] {
        tuner.selectCell(0);
        tuner.handleKey(key(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier));
        tuner.handleKey(key(juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier));
        require(tuner.selectedCells() == block, "a 2 x 2 block is selected");
    };
    const auto blockIs = [&](double expected) {
        const auto values = afrTable(*bench.store).values;
        return std::all_of(block.begin(), block.end(), [&](std::size_t index) { return near(values[index], expected); });
    };
    const auto restIs = [&](const std::vector<double>& expected) {
        const auto values = afrTable(*bench.store).values;
        for (std::size_t index = 0; index < values.size(); ++index)
            if (std::find(block.begin(), block.end(), index) == block.end() && !near(values[index], expected[index]))
                return false;
        return true;
    };
    const auto corner = columns + 1;

    // Enter: the number typed in one cell of the block goes into all of it.
    selectBlock();
    typeInCell(tuner, corner, "13.4");
    require(afrTable(*bench.store).values == original.values, "nothing is taken while the number is typed");
    cellFields(tuner)[corner]->onReturnKey();
    require(blockIs(13.4) && restIs(original.values), "Enter sets the whole block to the number typed, and nothing else");
    require(tuner.cellText(0) == tuner.cellText(corner), "every cell of the block shows it");
    require(tuner.selectedCells() == block, "the block stays selected for the next number");
    require(tuner.handleKey(ctrl('Z')) && afrTable(*bench.store).values == original.values, "it is one undo step");

    // The number the cell already shows, typed over a block: the others take
    // it. A decimal comma reads.
    selectBlock();
    typeInCell(tuner, corner, tuner.cellText(corner).replaceCharacter('.', ','));
    cellFields(tuner)[corner]->onReturnKey();
    require(blockIs(tuner.cellText(corner).getDoubleValue()), "the number the cell shows fills the block too");
    tuner.handleKey(ctrl('Z'));

    // A click elsewhere takes the number too: the field reports its focus
    // lost after the click has moved the selection, and the block typed over
    // is the one that was selected then.
    selectBlock();
    typeInCell(tuner, corner, "12.9");
    tuner.selectCell(5 * columns);
    cellFields(tuner)[corner]->onFocusLost();
    require(blockIs(12.9) && restIs(original.values), "leaving the cell sets the block that was selected, not the new one");
    tuner.handleKey(ctrl('Z'));

    // Escape forgets it; one cell alone takes its number alone.
    selectBlock();
    typeInCell(tuner, corner, "12.5");
    tuner.handleKey(key(juce::KeyPress::escapeKey));
    cellFields(tuner)[corner]->onFocusLost();
    require(afrTable(*bench.store).values == original.values, "Escape drops the number typed");
    tuner.selectCell(0);
    typeInCell(tuner, 0, "12.5");
    cellFields(tuner)[0]->onReturnKey();
    const auto alone = afrTable(*bench.store).values;
    require(near(alone[0], 12.5) && near(alone[1], original.values[1]), "one selected cell takes its number alone");
    tuner.handleKey(ctrl('Z'));

    // Not a number, or out of the map's limits: refused, nothing changed.
    selectBlock();
    typeInCell(tuner, corner, "1-2");
    cellFields(tuner)[corner]->onReturnKey();
    require(bench.warning.isNotEmpty() && afrTable(*bench.store).values == original.values,
            "what is not a number is refused");
    bench.warning.clear();
    selectBlock();
    typeInCell(tuner, corner, "99");
    cellFields(tuner)[corner]->onReturnKey();
    require(bench.warning.isNotEmpty() && afrTable(*bench.store).values == original.values,
            "a number out of the map's limits is refused for the whole block");

    // Locked by a dyno run: nothing.
    selectBlock();
    tuner.setSessionLocked(true);
    typeInCell(tuner, corner, "13.0");
    cellFields(tuner)[corner]->onReturnKey();
    require(afrTable(*bench.store).values == original.values, "a locked tuner takes no typed number");
    tuner.setSessionLocked(false);

    // A page of single values: its rows are different settings, the number
    // typed goes into its own row alone.
    const auto snapshotNow = bench.store->snapshot();
    const auto pages = enginelab::EcuTunerComponent::pagesOf(*snapshotNow);
    const auto group = std::find_if(pages.begin(), pages.end(),
                                    [](const auto& page) { return page.group() && page.members.size() >= 2; });
    require(group != pages.end(), "the engine has a page of single values");
    tuner.showPage(group->members.front());
    tuner.handleKey(ctrl('A'));
    const auto other = tuner.cellText(1);
    const auto first = tuner.cellText(0);
    typeInCell(tuner, 0, first == "1" ? "2" : "1");
    cellFields(tuner)[0]->onFocusLost();
    require(tuner.cellText(1) == other, "a number typed on a page of single values stays in its row");
}

void checkDragging(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto columns = original.xAxis.breakpoints.size();
    const auto rows = original.yAxis.breakpoints.size();
    auto fields = cellFields(tuner);
    require(fields.size() == columns * rows, "one field a cell");
    // The mouse as JUCE reports it: to the cell the button went down on,
    // wherever the pointer is now.
    const auto mouse = [&](std::size_t down, juce::Point<int> at, juce::ModifierKeys mods = {}) {
        auto* field = fields[down];
        const auto position = field->getLocalPoint(&tuner, at).toFloat();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), position,
                                mods.withFlags(juce::ModifierKeys::leftButtonModifier), 1.0F, 0.0F, 0.0F, 0.0F, 0.0F,
                                field, field, juce::Time::getCurrentTime(), position, juce::Time::getCurrentTime(), 1, true);
    };
    const auto centre = [&](std::size_t index) { return fields[index]->getBounds().getCentre(); };
    const auto from = columns + 1;
    const auto to = 3 * columns + 3;
    tuner.mouseDown(mouse(from, centre(from)));
    require(tuner.selectedCells() == std::vector<std::size_t> { from }, "the button down selects its cell");
    tuner.mouseDrag(mouse(from, centre(from) + juce::Point<int>(3, 2)));
    require(tuner.selectedCells().size() == 1, "moving inside the cell changes nothing");
    tuner.mouseDrag(mouse(from, centre(to)));
    require(tuner.selectedCells() == calibration::cellRectangle(from, to, columns), "dragging selects the block spanned");
    tuner.mouseDrag(mouse(from, centre(columns)));
    require(tuner.selectedCells() == calibration::cellRectangle(from, columns, columns), "it follows the pointer back");
    tuner.mouseDrag(mouse(from, { 5'000, 5'000 }));
    require(tuner.selectedCells() == calibration::cellRectangle(from, columns * rows - 1, columns),
            "past the edge it stops at the map's last cell");
    tuner.mouseUp(mouse(from, { 5'000, 5'000 }));
    tuner.mouseDrag(mouse(from, centre(0)));
    require(tuner.selectedCells() == calibration::cellRectangle(from, columns * rows - 1, columns),
            "the button up ends it");

    // Typed at once: the block takes the number.
    const auto corner = columns * rows - 1;
    typeInCell(tuner, corner, "12.8");
    fields[corner]->onReturnKey();
    const auto values = afrTable(*bench.store).values;
    const auto dragged = calibration::cellRectangle(from, corner, columns);
    require(std::all_of(dragged.begin(), dragged.end(), [&](std::size_t index) { return near(values[index], 12.8); })
                && near(values[0], original.values[0]),
            "the block dragged takes the number typed");

    // A click in the number being typed corrects it: the block still takes
    // it.
    typeInCell(tuner, corner, "12.1");
    tuner.mouseDown(mouse(corner, centre(corner)));
    tuner.mouseUp(mouse(corner, centre(corner)));
    require(tuner.selectedCells() == dragged, "a click in the number being typed keeps the block");
    fields[corner]->onFocusLost();
    const auto corrected = afrTable(*bench.store).values;
    require(std::all_of(dragged.begin(), dragged.end(), [&](std::size_t index) { return near(corrected[index], 12.1); }),
            "and the whole block takes the number corrected");
    // A cell left as it was shows no text selected.
    fields[0]->setHighlightedRegion({ 0, 2 });
    fields[0]->onFocusLost();
    require(fields[0]->getHighlightedRegion().isEmpty(), "a cell left shows no text selected");

    // Shift-click still selects the block to the cell, which a number typed
    // then fills.
    tuner.mouseDown(mouse(0, centre(0)));
    tuner.mouseUp(mouse(0, centre(0)));
    tuner.mouseDown(mouse(from, centre(from), juce::ModifierKeys::shiftModifier));
    tuner.mouseUp(mouse(from, centre(from), juce::ModifierKeys::shiftModifier));
    require(tuner.selectedCells() == calibration::cellRectangle(0, from, columns), "Shift-click selects the block");
    typeInCell(tuner, from, "13.3");
    fields[from]->onReturnKey();
    require(near(afrTable(*bench.store).values[0], 13.3) && near(afrTable(*bench.store).values[from], 13.3),
            "and the block takes the number typed");

    // Ctrl-click still adds and removes one cell, and drags nothing.
    tuner.mouseDown(mouse(0, centre(0)));
    tuner.mouseUp(mouse(0, centre(0)));
    tuner.mouseDown(mouse(2, centre(2), juce::ModifierKeys::ctrlModifier));
    tuner.mouseDrag(mouse(2, centre(to), juce::ModifierKeys::ctrlModifier));
    tuner.mouseUp(mouse(2, centre(to), juce::ModifierKeys::ctrlModifier));
    require(tuner.selectedCells() == std::vector<std::size_t> { 0, 2 }, "Ctrl-click adds one cell");
    tuner.mouseDown(mouse(2, centre(2), juce::ModifierKeys::ctrlModifier));
    tuner.mouseUp(mouse(2, centre(2), juce::ModifierKeys::ctrlModifier));
    require(tuner.selectedCells() == std::vector<std::size_t> { 0 }, "and takes it off");
    tuner.handleKey(key(juce::KeyPress::rightKey));
    require(tuner.selectedCells() == std::vector<std::size_t> { 1 }, "the arrows then move from the cell left selected");
}

void checkCsv(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto csv = tuner.exportCsv();
    require(csv.toStdString() == calibration::entryToCsv(original), "the CSV is the shown map's");
    const auto lines = juce::StringArray::fromLines(csv.trimEnd());
    require(static_cast<std::size_t>(lines.size()) == original.yAxis.breakpoints.size() + 1
                && lines[0].startsWith(juce::String(std::string(calibration::keys::targetAirFuelRatio)) + ","),
            "one row of X breakpoints under the map's id, one row a load");

    // A spreadsheet's edit read back: a moved breakpoint and a new value.
    auto edited = original;
    edited.xAxis.breakpoints[1] = (edited.xAxis.breakpoints[0] + edited.xAxis.breakpoints[1]) / 2.0;
    edited.values[0] = 12.34;
    require(tuner.importCsv(calibration::entryToCsv(edited)), "a CSV of the map's size is read");
    const auto read = afrTable(*bench.store);
    require(read.values == edited.values && read.xAxis.breakpoints == edited.xAxis.breakpoints,
            "its breakpoints and values are live in the store");
    require(tuner.cellText(0) == "12.34", "the cells show them");
    require(tuner.handleKey(ctrl('Z')) && afrTable(*bench.store).values == original.values
                && afrTable(*bench.store).xAxis.breakpoints == original.xAxis.breakpoints,
            "one undo takes the whole CSV back");

    const auto before = afrTable(*bench.store).values;
    require(!tuner.importCsv("fuel.target_afr,1000,2000\n0.5,13,13\n") && bench.warning.contains("rows")
                && afrTable(*bench.store).values == before,
            "a CSV of another size is refused, says why and changes nothing: " + bench.warning.toStdString());

    // Methanol: written and read in methanol AFR.
    constexpr double methanol = 6.47;
    const auto scale = methanol / calibration::ecuLimits::petrolStoichiometricAirFuelRatio;
    tuner.setFuel("Methanol M100", methanol, false);
    require(tuner.exportCsv().toStdString() == calibration::entryToCsv(original, scale), "a methanol map's CSV reads in methanol AFR");
    require(tuner.importCsv(tuner.exportCsv()), "and reads back");
    const auto roundTrip = afrTable(*bench.store);
    for (std::size_t index = 0; index < roundTrip.values.size(); ++index)
        require(near(roundTrip.values[index], original.values[index], 1.0e-9), "through the same scale");
    tuner.setSessionLocked(true);
    require(!tuner.importCsv(calibration::entryToCsv(edited)), "a locked tuner reads no CSV");
}

[[nodiscard]] juce::Label& axisLabel(juce::Component& tuner, const juce::String& id) {
    auto* found = child<juce::Label>(tuner, [&](juce::Label& label) { return label.getComponentID() == id; });
    require(found != nullptr, "the grid has the breakpoint " + id.toStdString());
    return *found;
}

void checkAxes(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto& xs = original.xAxis.breakpoints;
    require(!tuner.axisEditKeepsValues(), "a moved breakpoint re-interpolates by default");

    // A double-clicked speed typed between its neighbours: the map is read
    // at the new speed, the other columns exact.
    auto& speed = axisLabel(tuner, "x-breakpoint-1");
    require(speed.isEditableOnDoubleClick(), "a breakpoint is edited with a double-click");
    const auto moved = std::round((xs[0] + xs[1]) / 2.0);
    speed.setText(juce::String(moved, 0), juce::sendNotificationSync);
    auto expected = calibration::CalibrationEntry(original);
    std::string error;
    require(calibration::setBreakpoint(expected, calibration::AxisSide::x, 1, moved, calibration::AxisEdit::reinterpolate,
                                       error), "the reference edit applies");
    auto now = afrTable(*bench.store);
    require(now.xAxis.breakpoints[1] == moved && now.values == std::get<calibration::CalibrationTable2D>(expected).values,
            "the store holds the new speed and the re-interpolated cells");
    require(now.values[0] == original.values[0] && now.values[2] == original.values[2], "the unmoved columns are exact");
    require(speed.getText() == juce::String(moved, 0), "the axis shows the new speed");

    // Keep values: the cells stay, the load moves.
    tuner.setAxisEditKeepsValues(true);
    const auto ys = original.yAxis.breakpoints;
    const auto load = (ys[1] + ys[2]) / 2.0;
    axisLabel(tuner, "y-breakpoint-1").setText(juce::String(load, 3), juce::sendNotificationSync);
    const auto kept = afrTable(*bench.store);
    require(kept.values == now.values && std::abs(kept.yAxis.breakpoints[1] - load) < 1.0e-9,
            "keeping the values moves only the load");
    require(tuner.handleKey(ctrl('Z')) && afrTable(*bench.store).yAxis.breakpoints == ys, "an axis edit is one undo step");

    // Refused: past a neighbour, or not a number; the axis reads as before.
    // (The undo rebuilt the grid: the label is a new one.)
    auto& again = axisLabel(tuner, "x-breakpoint-1");
    bench.warning.clear();
    again.setText(juce::String(xs[2] + 100.0, 0), juce::sendNotificationSync);
    require(bench.warning.contains("between its neighbours") && afrTable(*bench.store).xAxis.breakpoints[1] == moved
                && again.getText() == juce::String(moved, 0),
            "a speed past its neighbour is refused and the label restored: " + bench.warning.toStdString());
    bench.warning.clear();
    again.setText("fast", juce::sendNotificationSync);
    require(bench.warning.isNotEmpty() && afrTable(*bench.store).xAxis.breakpoints[1] == moved, "a word is refused");

    tuner.setSessionLocked(true);
    require(!again.isEditableOnDoubleClick() && !tuner.commitBreakpoint(false, 1, juce::String(xs[1], 0)),
            "a locked tuner's axes are read-only");
    snapshot(tuner, "ecu-tuner-axes.png");
}

[[nodiscard]] juce::TextEditor& cell(juce::Component& tuner, std::size_t index) {
    std::vector<juce::TextEditor*> cells;
    for (auto* component : tuner.getChildren())
        if (auto* editor = dynamic_cast<juce::TextEditor*>(component); editor != nullptr && editor->getName() != "amount")
            cells.push_back(editor);
    require(index < cells.size(), "the grid has the cell");
    return *cells[index];
}

void checkTrace(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto table = afrTable(*bench.store);
    const auto& xs = table.xAxis.breakpoints;
    const auto& ys = table.yAxis.breakpoints;
    const auto columns = xs.size();
    require(tuner.traceShown() && tuner.traceLength() == 0 && !tuner.tracePosition(), "no trace before the engine runs");

    // On a breakpoint the dot is on its cell's centre.
    tuner.setOperatingPoint(xs[2], ys[1]);
    const auto onCell = tuner.tracePosition();
    const auto centre = cell(tuner, columns + 2).getBounds().toFloat().getCentre();
    require(onCell && onCell->getDistanceFrom(centre) < 2.5F, "on a breakpoint the dot is on its cell");
    // Halfway between two speeds, halfway between their cells.
    tuner.setOperatingPoint((xs[2] + xs[3]) / 2.0, ys[1]);
    const auto between = tuner.tracePosition();
    const auto next = cell(tuner, columns + 3).getBounds().toFloat().getCentre();
    require(between && std::abs(between->x - (centre.x + next.x) / 2.0F) < 2.5F && std::abs(between->y - centre.y) < 2.5F,
            "between two speeds the dot is between their cells, where the ECU reads the map");
    require(tuner.traceLength() == 2, "each move is kept");
    snapshot(tuner, "ecu-tuner-trace.png");
    for (int step = 0; step < 200; ++step)
        tuner.setOperatingPoint(xs.front() + (xs.back() - xs.front()) * step / 200.0, ys[step % ys.size()]);
    require(tuner.traceLength() == 90, "the trace holds the last 90 moves");
    tuner.setOperatingPoint(xs.back() * 3.0, ys.back() * 3.0);
    require(tuner.tracePosition() && tuner.gridArea().toFloat().contains(*tuner.tracePosition()),
            "past the map's ends the dot stays on its edge, as the ECU reads it clamped");
    tuner.setTraceShown(false);
    require(!tuner.tracePosition(), "hidden, it is drawn nowhere");
    tuner.setTraceShown(true);
    require(tuner.tracePosition().has_value(), "and shown again it is");
}

void checkComparison(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto cells = original.values.size();
    require(!tuner.comparing() && !tuner.cellDifference(0), "no comparison until asked");
    // The file as saved before the edits, to compare with later.
    const auto saved = calibration::CalibrationJson::serialize(*bench.store->snapshot());

    tuner.compareWithOriginal();
    require(tuner.comparing() && button(tuner, "vs original").isVisible(), "comparing with the original");
    require(tuner.cellDifference(0) == 0.0 && tuner.comparisonSummary().contains("0 of"),
            "an unedited map equals its original: " + tuner.comparisonSummary().toStdString());
    tuner.selectCell(0);
    tuner.pasteText("13.0");
    const auto delta = 13.0 - original.values[0];
    require(tuner.cellDifference(0) && near(*tuner.cellDifference(0), delta, 1.0e-9), "an edited cell shows its difference");
    require(tuner.cellDifference(1) == 0.0, "an untouched cell shows none");
    require(tuner.comparisonSummary().contains("1 of " + juce::String(static_cast<int>(cells))),
            "the line counts the cells that differ: " + tuner.comparisonSummary().toStdString());
    require(cell(tuner, 0).findColour(juce::TextEditor::backgroundColourId)
                != cell(tuner, 1).findColour(juce::TextEditor::backgroundColourId),
            "the edited cell is tinted");
    snapshot(tuner, "ecu-tuner-compare.png");

    // A moved breakpoint (re-interpolated) still compares equal where the
    // engine runs.
    tuner.commitBreakpoint(false, 1, juce::String(std::round((original.xAxis.breakpoints[0]
                                                               + original.xAxis.breakpoints[1]) / 2.0), 0));
    // (Row 1: row 0's moved cell reads the edited cell 0 beside it.)
    const auto rowOne = original.xAxis.breakpoints.size() + 1;
    require(tuner.cellDifference(rowOne) && std::abs(*tuner.cellDifference(rowOne)) < 1.0e-9,
            "a re-interpolated column compares at its own breakpoint, equal");

    // With a file: the tables saved before the edit.
    require(tuner.compareWithJson(saved, "before.ecu.json") && button(tuner, "vs before.ecu.json").isVisible(),
            "comparing with a calibration file");
    require(tuner.cellDifference(0) && near(*tuner.cellDifference(0), delta, 1.0e-9), "the file's map is the reference");
    bench.warning.clear();
    require(!tuner.compareWithJson("{ not json", "broken.json") && bench.warning.isNotEmpty()
                && tuner.comparisonSummary().contains("before.ecu.json"),
            "a file that is not a calibration is refused, the comparison kept");
    tuner.stopComparing();
    require(!tuner.comparing() && !tuner.cellDifference(0) && button(tuner, "Compare").isVisible(), "Stop comparing");
}

void checkViews(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto table = afrTable(*bench.store);
    const auto columns = table.xAxis.breakpoints.size();
    const auto rows = table.yAxis.breakpoints.size();
    require(tuner.view() == enginelab::EcuMapViewMode::tableAndSurface && tuner.mapView().isVisible()
                && cell(tuner, 0).isVisible() && button(tuner, "Table + 3-D").isVisible(),
            "the cells and their surface first");
    require(tuner.gridArea().getRight() < tuner.mapView().getX() && tuner.mapView().getWidth() >= 240
                && tuner.mapView().getRight() <= tuner.getWidth(), "the surface is beside the cells");
    tuner.setOperatingPoint(table.xAxis.breakpoints[2], table.yAxis.breakpoints[1]);
    require(tuner.tracePosition() && tuner.mapView().operatingPoint(), "the operating point is on both");

    // Curves: one line a load against speed, read off the same values.
    tuner.setView(enginelab::EcuMapViewMode::curves);
    auto& view = tuner.mapView();
    require(view.isVisible() && !cell(tuner, 0).isVisible() && view.getHeight() > 200,
            "the curves replace the cells");
    const auto first = view.pointOf(0);
    const auto second = view.pointOf(1);
    require(first && second && second->x > first->x, "speed runs left to right");
    // Two cells of one column with different values: the larger is higher.
    auto higher = std::size_t { 0 };
    auto lower = std::size_t { 0 };
    for (std::size_t column = 0; column < columns && higher == lower; ++column)
        for (std::size_t row = 1; row < rows; ++row) {
            const auto a = column;
            const auto b = row * columns + column;
            if (table.values[a] == table.values[b]) continue;
            higher = table.values[a] > table.values[b] ? a : b;
            lower = table.values[a] > table.values[b] ? b : a;
            break;
        }
    require(higher != lower, "the AFR map varies with load");
    require(view.pointOf(higher)->y < view.pointOf(lower)->y && std::abs(view.pointOf(higher)->x - view.pointOf(lower)->x) < 0.5F,
            "a larger value is drawn higher, at the same speed");
    const auto now = view.operatingPoint();
    const auto onCell = view.pointOf(columns + 2);
    require(now && onCell && now->getDistanceFrom(*onCell) < 1.0F, "the operating point sits on its line");
    snapshot(tuner, "ecu-tuner-curves.png");

    // Surface: a raised cell rises on screen and stays above its place.
    tuner.setView(enginelab::EcuMapViewMode::surface);
    require(view.isVisible() && button(tuner, "3-D").isVisible() && !cell(tuner, 0).isVisible(), "the surface alone");
    const auto target = columns + 2;
    const auto before = view.pointOf(target);
    tuner.selectCell(target);
    require(tuner.pasteText(juce::String(table.values[target] + 1.5, 2)), "a cell edited from the surface view's selection");
    const auto after = view.pointOf(target);
    require(before && after && after->y < before->y - 1.0F && std::abs(after->x - before->x) < 0.5F,
            "the raised cell rises straight up on the surface");
    require(view.operatingPoint() && view.getLocalBounds().toFloat().contains(*view.operatingPoint()),
            "the operating point is on the surface");
    snapshot(tuner, "ecu-tuner-surface.png");
    view.setOrientation(1.4, 0.9);
    require(view.pointOf(target) && view.pointOf(target)->getDistanceFrom(*after) > 1.0F, "turning the surface moves it");
    snapshot(tuner, "ecu-tuner-surface-turned.png");

    tuner.setView(enginelab::EcuMapViewMode::table);
    require(!view.isVisible() && cell(tuner, 0).isVisible(), "back to the cells");
}

/** A click on the drawn map, as JUCE reports it. */
void clickMap(enginelab::EcuMapView& view, juce::Point<float> at, juce::ModifierKeys mods = {}) {
    const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), at,
                                 mods.withFlags(juce::ModifierKeys::leftButtonModifier), 1.0F, 0.0F, 0.0F, 0.0F, 0.0F,
                                 &view, &view, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false);
    view.mouseDown(event);
    view.mouseUp(event);
}

/** How many pixels two pictures of the same size do not share. */
int pixelsApart(const juce::Image& a, const juce::Image& b) {
    require(a.getBounds() == b.getBounds(), "two pictures of one size");
    int apart = 0;
    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
            if (a.getPixelAt(x, y) != b.getPixelAt(x, y)) ++apart;
    return apart;
}

// The surface's drawing is kept between two moves of the operating point, and
// made again when anything it shows changes.
void checkKeptDrawing(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    auto& view = tuner.mapView();
    const auto picture = [&] { return view.createComponentSnapshot(view.getLocalBounds(), true, 1.0F); };
    auto last = picture();
    require(pixelsApart(last, picture()) == 0, "nothing moved, the same picture");
    const auto changed = [&](const std::string& what) {
        const auto now = picture();
        const auto apart = pixelsApart(last, now);
        last = now;
        require(apart > 20, what + " shows on the surface: " + std::to_string(apart) + " pixels");
    };
    // Away from the cell edited: the dot stands on the map's value.
    tuner.setOperatingPoint(6'600.0, 0.05);
    changed("the operating point");
    tuner.selectCell(2 * afrTable(*bench.store).xAxis.breakpoints.size() + 3);
    changed("a selection");
    require(tuner.pasteText("11.2"), "the cell is edited");
    changed("an edit");
    view.setOrientation(0.9, 0.9);
    changed("a turn");
    tuner.setLoadCeiling([](const calibration::CalibrationDraft&) { return 1.02; });
    changed("folding the rows");
}

// The engine right on a cell: its mark shows, and its number is read as if
// the mark was not there.
void checkNumberUnderMark(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto table = afrTable(*bench.store);
    for (const auto docked : { false, true }) {
        tuner.setDocked(docked);
        tuner.setSize(docked ? 812 : 980, docked ? 339 : 620);
        tuner.setOperatingPoint(table.xAxis.breakpoints[1], table.yAxis.breakpoints[2]);
        tuner.setOperatingPoint(table.xAxis.breakpoints[3], table.yAxis.breakpoints[2]);
        const auto& field = cell(tuner, 2 * table.xAxis.breakpoints.size() + 3);
        const auto number = field.getTextBounds({ 0, field.getTotalNumChars() }).getBounds() + field.getPosition();
        const auto picture = [&](bool marked, juce::Rectangle<int> area) {
            tuner.setTraceShown(marked);
            return tuner.createComponentSnapshot(area, true, 1.0F);
        };
        require(number.getWidth() > 10 && number.getHeight() > 8, "the cell shows a number");
        require(pixelsApart(picture(false, number), picture(true, number)) == 0, "the number stays readable");
        require(pixelsApart(picture(false, field.getBounds()), picture(true, field.getBounds())) > 40,
                "and the mark shows round it");
    }
    snapshot(tuner, "ecu-mark-812x339.png");
}

/** What a component asks to have drawn again. */
class RedrawnArea final : public juce::CachedComponentImage {
public:
    explicit RedrawnArea(juce::RectangleList<int>& area) : area_(area) {}
    void paint(juce::Graphics&) override {}
    bool invalidateAll() override { return true; }
    bool invalidate(const juce::Rectangle<int>& area) override { area_.add(area); return true; }
    void releaseResources() override {}

private:
    juce::RectangleList<int>& area_;
};

// The engine leaves a cell for another: both outlines are drawn again (a
// piece of the old one stayed on the screen), and not the whole tuner.
void checkOutlineRedrawn(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto table = afrTable(*bench.store);
    const auto& xs = table.xAxis.breakpoints;
    const auto& ys = table.yAxis.breakpoints;
    tuner.setVisible(true);
    tuner.setTraceShown(false);
    tuner.setOperatingPoint(xs[2], ys[1]);
    juce::RectangleList<int> redrawn;
    tuner.setCachedComponentImage(new RedrawnArea(redrawn));
    tuner.setOperatingPoint(xs[4], ys[3]);
    tuner.setCachedComponentImage(nullptr);
    require(redrawn.containsRectangle(cell(tuner, xs.size() + 2).getBounds()), "the cell left is drawn again");
    require(redrawn.containsRectangle(cell(tuner, 3 * xs.size() + 4).getBounds()), "and the cell reached");
    require(!redrawn.containsRectangle(cell(tuner, 0).getBounds()), "and no other cell");
}

// The surface beside the cells holds the same selection: a click on it
// selects the nearest cell, Shift the block to it.
void checkRelief(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    auto& view = tuner.mapView();
    const auto columns = afrTable(*bench.store).xAxis.breakpoints.size();
    // Seen from high enough that no cell hides another.
    view.setOrientation(0.4, 1.3);
    for (const auto index : { std::size_t { 0 }, columns + 3, 4 * columns + 6 }) {
        const auto at = view.pointOf(index);
        require(at.has_value(), "the surface draws the cell");
        clickMap(view, *at);
        require(tuner.selectedCells() == std::vector<std::size_t> { index }, "a click on the surface selects its cell");
    }
    clickMap(view, *view.pointOf(columns + 1));
    clickMap(view, *view.pointOf(3 * columns + 4), juce::ModifierKeys::shiftModifier);
    require(tuner.selectedCells() == calibration::cellRectangle(columns + 1, 3 * columns + 4, columns),
            "Shift-click on the surface selects the block");
    require(tuner.pasteText("12.7") && near(afrTable(*bench.store).values[2 * columns + 2], 12.7),
            "and the block is the one edited");
    const auto before = tuner.selectedCells();
    clickMap(view, { 1.0F, 1.0F });
    require(tuner.selectedCells() == before, "a click away from the surface changes nothing");
    snapshot(tuner, "ecu-tuner-relief.png");

    // Too narrow for both: the cells alone, whole.
    tuner.setDocked(true);
    tuner.setSize(652, 308);
    require(!view.isVisible() && cell(tuner, 0).isVisible(), "a narrow tuner keeps its cells and drops the surface");
    tuner.setSize(812, 339);
    require(view.isVisible() && tuner.gridArea().getRight() < view.getX(), "an ordinary docked one has both");
}

// The tabs: one a theme, the spark first; every entry on one of them.
void checkPages(const enginelab::EngineConfig& config) {
    Bench bench(config);
    const auto snapshotNow = bench.store->snapshot();
    const auto pages = enginelab::EcuTunerComponent::pagesOf(*snapshotNow);
    std::size_t members = 0;
    for (const auto& page : pages) {
        members += page.members.size();
        require(!page.tab.empty() && !page.title.empty(), "every page has a tab's name and a title");
    }
    require(members == snapshotNow->entries().size(), "every entry is on one page: " + config.name);
    enginelab::EcuTunerComponent fresh(bench.store);
    require(pages.front().tab == (config.fuel == enginelab::FuelType::diesel ? "Injection" : "Spark"),
            "the first tab is the ignition's: " + config.name);
    require(fresh.shownPageId() == juce::String(std::string(calibration::keys::ignitionAdvance)),
            "the tuner opens on the spark map: " + config.name + " " + fresh.shownPageId().toStdString());
    require(!cellFields(fresh).empty(), "and shows cells");
    const auto limits = std::find_if(pages.begin(), pages.end(), [](const auto& page) { return page.tab == "Limits"; });
    require(limits != pages.end() && std::find(limits->members.begin(), limits->members.end(),
                                               std::string(calibration::keys::revLimit)) != limits->members.end(),
            "the rev limit is on the Limits tab");
    require(std::none_of(pages.begin(), pages.end(), [](const auto& page) { return page.id.starts_with("idle.")
                                                                                || page.id.starts_with("knock."); }),
            "the idle and the knock control share it");
    // A tab clicked shows its page; the page keeps through a reload, by its id.
    auto& tuner = *bench.tuner;
    tuner.setSize(980, 620);
    for (std::size_t index = 0; index < pages.size(); ++index) {
        tuner.tabs().setSelected(static_cast<int>(index), juce::sendNotificationSync);
        require(tuner.shownPageId().toStdString() == pages[index].id, "a tab shows its page: " + pages[index].id);
        tuner.showPage(pages[index].id);
        require(tuner.shownPageId().toStdString() == pages[index].id, "a page is found by its id");
    }
    require(tuner.tabs().getWidth() >= tuner.tabs().minimumWidth(), "the tabs' names show whole");
}

// Maps this tuner does not know, more than the tabs hold: the known ones keep
// their tabs, the others are in the last tab's menu, still reachable.
void checkManyPages(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto draft = calibration::makeDraft(*bench.store->snapshot());
    for (int index = 0; index < 12; ++index) {
        auto extra = afrTable(*bench.store);
        extra.metadata.id = "custom" + std::to_string(index) + ".map";
        extra.metadata.displayName = "Another long map name " + std::to_string(index);
        draft.set(extra);
    }
    require(bench.store->publish(draft, { bench.store->snapshot()->revision(), "test" }).published, "they publish");
    enginelab::EcuTunerComponent tuner(bench.store);
    tuner.setSize(980, 620);
    const auto pages = enginelab::EcuTunerComponent::pagesOf(*bench.store->snapshot());
    require(pages.front().id == calibration::keys::ignitionAdvance && pages.back().id.starts_with("custom"),
            "the unknown maps come last");
    require(tuner.tabs().getRight() <= tuner.getWidth() && tuner.tabs().minimumWidth() <= tuner.tabs().getWidth(),
            "the tabs stay inside");
    tuner.showPage("custom11.map");
    require(tuner.shownPageId() == "custom11.map" && tuner.tabs().selected() >= 0
                && !cellFields(tuner).empty(), "a map without a tab of its own still shows");
}

// The load rows an engine never reaches are folded: hidden, out of the
// selection's and the keyboard's way, still in the store; and back as soon as
// the engine reaches them.
void checkFolding(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    const auto original = afrTable(*bench.store);
    const auto& loads = original.yAxis.breakpoints;
    const auto columns = original.xAxis.breakpoints.size();
    require(tuner.shownRows() == loads.size(), "every row without a ceiling");
    tuner.setLoadCeiling([&](const calibration::CalibrationDraft& draft) {
        return calibration::highestMapLoad(config, draft);
    });
    const auto shown = tuner.shownRows();
    const auto ceiling = calibration::highestMapLoad(config, calibration::makeDraft(*bench.store->snapshot()));
    require(shown < loads.size() && loads[shown - 1] >= ceiling && loads[shown - 2] < ceiling,
            "the rows go up to the first load over the highest the engine reaches");
    require(cell(tuner, shown * columns - 1).isVisible() && !cell(tuner, shown * columns).isVisible(),
            "the rows past it are hidden");
    require(tuner.gridArea().getHeight() / static_cast<int>(shown) > 32, "and their room goes to the others");
    snapshot(tuner, "ecu-tuner-folded.png");
    tuner.handleKey(ctrl('A'));
    require(tuner.selectedCells().size() == shown * columns, "Ctrl+A takes the cells shown");
    require(tuner.pasteText("13.3"), "one value over them");
    auto values = afrTable(*bench.store).values;
    require(near(values[shown * columns - 1], 13.3) && values[shown * columns] == original.values[shown * columns],
            "the rows folded away keep theirs");
    tuner.handleKey(ctrl('Z'));
    tuner.selectCell((shown - 1) * columns);
    tuner.handleKey(key(juce::KeyPress::downKey));
    require(tuner.selectedCells() == std::vector<std::size_t> { (shown - 1) * columns }, "Down stops at the last row shown");

    // Shown on demand, folded again without what was selected in them.
    button(tuner, "+" + juce::String(static_cast<int>(loads.size() - shown)) + " rows").onClick();
    require(tuner.shownRows() == loads.size() && cell(tuner, loads.size() * columns - 1).isVisible(), "the button shows them");
    tuner.selectCell(loads.size() * columns - 1);
    button(tuner, "Fold rows").onClick();
    require(tuner.shownRows() == shown && tuner.selectedCells().empty(), "and folds them, unselected");

    // A block pasted over them brings them back.
    tuner.selectCell((shown - 1) * columns);
    require(tuner.pasteText("13.1\n13.2\n") && tuner.shownRows() == loads.size(), "a paste into them shows them");
    tuner.handleKey(ctrl('Z'));
    tuner.setAllRowsShown(false);

    // The engine goes there: its rows are back.
    tuner.setOperatingPoint(3'000.0, loads[shown] - 0.01);
    require(tuner.shownRows() == shown + 1 && cell(tuner, shown * columns).isVisible(),
            "a load reached shows its rows");
    require(tuner.tracePosition() && tuner.gridArea().toFloat().contains(*tuner.tracePosition()), "with the dot on them");
}

// The line over the map: what the ECU applies here, for the page shown.
void checkAppliedLine(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    std::string asked;
    tuner.explainApplied = [&](const std::string& id) {
        asked = id;
        return id == calibration::keys::ignitionAdvance ? std::string("Map 28.0, applied 24.0") : std::string {};
    };
    tuner.showPage(std::string(calibration::keys::ignitionAdvance));
    require(asked == calibration::keys::ignitionAdvance && tuner.appliedText() == "Map 28.0, applied 24.0",
            "the line follows the page shown");
    tuner.showPage(std::string(calibration::keys::targetAirFuelRatio));
    require(tuner.appliedText().isEmpty(), "and is empty where there is nothing to say");
    // The narrow form has one line for it and for what the map is.
    tuner.setDocked(true);
    tuner.setSize(812, 339);
    tuner.showPage(std::string(calibration::keys::targetAirFuelRatio));
    require(tuner.appliedText().isNotEmpty(), "there the map's description takes its place");
    tuner.showPage(std::string(calibration::keys::ignitionAdvance));
    require(tuner.appliedText() == "Map 28.0, applied 24.0", "until the ECU applies something");
    tuner.compareWithOriginal();
    require(tuner.appliedText().contains("Compared"), "comparing, the summary is what it says");
}

// On the dyno, what the last edit did stands right of what the ECU applies,
// at every size, and leaves with the run.
void checkDynoLine(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    enginelab::EcuTunerComponent::DynoLine line;
    tuner.explainApplied = [](const std::string&) { return std::string("Map 28.0, applied 24.0: knock control"); };
    tuner.describeDyno = [&] { return line; };
    const auto spark = std::string(calibration::keys::ignitionAdvance);
    const auto applied = [&]() -> const juce::Label& {
        for (auto* child : tuner.getChildren())
            if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->getText() == tuner.appliedText())
                return *label;
        require(false, "the applied value's line is there");
        return tuner.dynoLabel();
    };
    for (const auto& [docked, width, height] : { std::tuple { false, 980, 620 }, std::tuple { true, 812, 339 },
                                                 std::tuple { true, 652, 308 } }) {
        tuner.setDocked(docked);
        tuner.setSize(width, height);
        line = {};
        tuner.showPage(spark);
        const auto alone = applied().getWidth();
        require(!tuner.dynoLabel().isVisible(), "off the dyno the line has its whole place");
        line = { "4000 rpm held, 187.4 Nm, last edit +2.1", juce::Colours::green };
        tuner.showPage(spark);
        require(tuner.dynoLabel().isVisible() && tuner.dynoLabel().getText() == line.text
                    && tuner.dynoLabel().findColour(juce::Label::textColourId) == line.colour,
                "on it, the last edit's gain is shown in its colour");
        require(!tuner.dynoLabel().getBounds().intersects(applied().getBounds()) && applied().getWidth() >= 100,
                "and leaves the applied value readable: " + std::to_string(applied().getWidth()) + " px");
        for (auto* child : tuner.getChildren())
            require(child == &tuner.dynoLabel() || !child->isVisible()
                        || !child->getBounds().intersects(tuner.dynoLabel().getBounds()),
                    "and covers no control at " + std::to_string(width));
        line = {};
        tuner.showPage(spark);
        require(!tuner.dynoLabel().isVisible() && applied().getWidth() == alone, "the run over, it goes");
    }
    line = { "4000 rpm held, 187.4 Nm, last edit +2.1, all edits +3.4", juce::Colours::green };
    tuner.setSize(812, 339);
    tuner.showPage(spark);
    snapshot(tuner, "ecu-dyno-812x339.png");
}

/** What a key typed in a cell's field does: the tuner's listener first, then
 *  the field, then the tuner around it. */
bool pressInCell(enginelab::EcuTunerComponent& tuner, std::size_t index, const juce::KeyPress& pressed) {
    auto* cell = cellFields(tuner).at(index);
    return tuner.cellKeyPressed(pressed, index) || cell->keyPressed(pressed) || tuner.keyPressed(pressed);
}

/** A click on a cell, as JUCE reports it. */
void clickCell(enginelab::EcuTunerComponent& tuner, std::size_t index) {
    auto* field = cellFields(tuner).at(index);
    const auto position = field->getLocalBounds().getCentre().toFloat();
    const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), position,
                                 juce::ModifierKeys::leftButtonModifier, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, field, field,
                                 juce::Time::getCurrentTime(), position, juce::Time::getCurrentTime(), 1, false);
    tuner.mouseDown(event);
    tuner.mouseUp(event);
}

// Docked in the main window: a cell chosen, the map takes the digits and the
// arrows wherever they are pressed, the letters still drive the engine and
// never land in a cell, and Escape gives everything back.
void checkDockedKeys(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    tuner.showPage(std::string(calibration::keys::targetAirFuelRatio));
    juce::String driven;
    auto released = 0;
    tuner.onEngineKey = [&](const juce::KeyPress& pressed) {
        driven << juce::String::charToString(pressed.getTextCharacter());
        return true;
    };
    tuner.onKeysReleased = [&] { ++released; };
    const auto typed = [](char character) {
        return juce::KeyPress(std::toupper(static_cast<unsigned char>(character)), {}, static_cast<juce::juce_wchar>(character));
    };
    const auto up = key(juce::KeyPress::upKey);
    const auto down = key(juce::KeyPress::downKey);

    // In its own window, as before.
    require(!tuner.holdsKeys() && !tuner.takeKey(down), "its own window leaves the main window's keys alone");
    const auto columns = afrTable(*bench.store).xAxis.breakpoints.size();
    tuner.selectCell(0);
    require(pressInCell(tuner, 0, down) && tuner.selectedCells() == std::vector<std::size_t> { columns },
            "in its own window the arrows move the cell");
    require(driven.isEmpty(), "in its own window nothing drives the engine");

    tuner.setDocked(true);
    tuner.setSize(812, 340);
    const auto resting = tuner.selectedCells();
    require(!tuner.takeKey(down) && !tuner.keyPressed(up) && !tuner.takeKey(typed('2')),
            "docked and at rest, the arrows and the digits are the engine's");
    require(tuner.selectedCells() == resting, "at rest nothing moves in the map");

    clickCell(tuner, 1);
    require(tuner.holdsKeys(), "a cell clicked takes the keys");
    require(tuner.takeKey(down) && tuner.selectedCells() == std::vector<std::size_t> { 1 + columns },
            "an arrow pressed elsewhere moves the cell");
    require(!tuner.takeKey(typed('w')) && !tuner.takeKey(key(juce::KeyPress::F2Key)) && !tuner.takeKey(ctrl('S')),
            "a letter, F2 and Ctrl+S stay the main window's");
    require(tuner.takeKey(key(juce::KeyPress::returnKey)), "Enter does not reload the engine");

    // A letter in a cell drives the engine and is not typed; nor is what a
    // French digit row types without Shift.
    const auto before = tuner.cellText(1 + columns);
    require(pressInCell(tuner, 1 + columns, typed('w')) && driven == "w", "a letter typed in a cell drives the engine");
    require(pressInCell(tuner, 1 + columns, juce::KeyPress('1', {}, '&')) && driven == "w",
            "the digit row without Shift neither types nor drives");
    require(tuner.cellText(1 + columns) == before, "no letter lands in the cell");

    // A digit pressed elsewhere is typed into the selection; Escape restores
    // it first, and only then gives the keys back.
    const auto revision = bench.store->snapshot()->revision();
    require(tuner.takeKey(typed('9')) && tuner.cellText(1 + columns) == "9", "a digit pressed elsewhere types in the cell");
    require(tuner.takeKey(key(juce::KeyPress::escapeKey)) && tuner.cellText(1 + columns) == before && tuner.holdsKeys(),
            "Escape restores the number being typed");
    require(bench.store->snapshot()->revision() == revision, "nothing was published");
    require(tuner.takeKey(key(juce::KeyPress::escapeKey)) && !tuner.holdsKeys(), "Escape again gives the keys back");
    require(!tuner.takeKey(key(juce::KeyPress::escapeKey)), "then Escape is the main window's");
    require(!tuner.takeKey(up), "and so are the arrows");

    // The keys given back by a click on the engine: the number typed is taken.
    clickCell(tuner, 0);
    require(tuner.takeKey(typed('1')) && tuner.takeKey(typed('2')), "a number is typed");
    tuner.releaseKeys();
    require(near(afrTable(*bench.store).values[0], 12.0), "a click on the engine takes the number typed");
    require(!tuner.holdsKeys(), "and gives the keys back");

    // The bindings a held key is read by.
    using Tuner = enginelab::EcuTunerComponent;
    require(Tuner::mapKey(key(juce::KeyPress::leftKey)) && Tuner::mapKey(juce::KeyPress('1', {}, '1'))
                && Tuner::mapKey(ctrl('C')), "the brake's arrow, the digits and Ctrl+C are the map's");
    require(!Tuner::mapKey(juce::KeyPress('Q', {}, 'Q')) && !Tuner::mapKey(key(juce::KeyPress::spaceKey))
                && !Tuner::mapKey(juce::KeyPress('=', {}, '=')) && !Tuner::mapKey(ctrl('M')),
            "the throttle, Space, the nitrous and the menus are not");
}

// Docked at its smallest, on each page of an engine: every value in sight,
// none over another control, nothing past the panel's edge.
void checkDockedLayout(const enginelab::EngineConfig& config) {
    Bench bench(config);
    auto& tuner = *bench.tuner;
    tuner.onPlacement = [] {};
    tuner.setVtecFittable(config.cycle != enginelab::EngineCycle::twoStroke);
    tuner.setDocked(true);
    for (const auto& size : { juce::Point<int>(652, 308), juce::Point<int>(812, 339), juce::Point<int>(1'292, 420) }) {
        tuner.setSize(size.x, size.y);
        require(tuner.compact(), "a short docked tuner takes its narrow form");
        for (const auto& page : enginelab::EcuTunerComponent::pagesOf(*bench.store->snapshot())) {
            tuner.showPage(page.members.front());
            const auto where = config.name + ", " + page.id + " at " + std::to_string(size.x) + " x " + std::to_string(size.y);
            std::vector<juce::Component*> shown;
            for (auto* child : tuner.getChildren())
                if (child->isVisible() && dynamic_cast<juce::Label*>(child) == nullptr) shown.push_back(child);
            for (std::size_t a = 0; a < shown.size(); ++a) {
                require(!shown[a]->getBounds().isEmpty() && tuner.getLocalBounds().contains(shown[a]->getBounds()),
                        "every control inside the panel: " + where);
                require(shown[a]->getWidth() >= 30 && shown[a]->getHeight() >= 16, "none too small to read: " + where);
                for (std::size_t b = a + 1; b < shown.size(); ++b)
                    require(!shown[a]->getBounds().intersects(shown[b]->getBounds()), "no control over another: " + where);
            }
        }
    }
    tuner.setSize(812, 684);
    require(!tuner.compact(), "alone in a tall place it takes its window's form");
}

} // namespace

int main() {
    juce::ScopedJuceInitialiser_GUI initialiseGui;
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    const auto ls3 = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [](const auto& entry) { return entry.config.name.find("LS3") != std::string::npos; });
    require(ls3 != catalog.entries.end(), "the catalogue has the LS3");
    checkKeyboardAndClipboard(ls3->config);
    checkSetTo(ls3->config);
    checkTypingOverABlock(ls3->config);
    checkDragging(ls3->config);
    checkCsv(ls3->config);
    checkAxes(ls3->config);
    checkTrace(ls3->config);
    checkComparison(ls3->config);
    checkViews(ls3->config);
    checkRelief(ls3->config);
    checkManyPages(ls3->config);
    checkFolding(ls3->config);
    checkAppliedLine(ls3->config);
    checkKeptDrawing(ls3->config);
    checkDynoLine(ls3->config);
    checkOutlineRedrawn(ls3->config);
    checkNumberUnderMark(ls3->config);
    checkDockedKeys(ls3->config);
    for (const auto& entry : catalog.entries) checkPages(entry.config);
    for (const auto& entry : catalog.entries) checkDockedLayout(entry.config);
    {
        Bench bench(ls3->config);
        bench.tuner->onPlacement = [] {};
        bench.tuner->showPage(std::string(calibration::keys::targetAirFuelRatio));
        bench.tuner->setDocked(true);
        bench.tuner->setSize(652, 308);
        clickCell(*bench.tuner, 10);
        snapshot(*bench.tuner, "ecu-docked-652x308.png");
        bench.tuner->setSize(812, 339);
        snapshot(*bench.tuner, "ecu-docked-812x339.png");
        bench.tuner->setSize(1'292, 420);
        snapshot(*bench.tuner, "ecu-docked-1292x420.png");
    }
    std::cout << "ecu tuner: ok\n";
    return 0;
}
