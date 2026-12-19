// The main window's own components, built for real (audit lot 7): the key
// map's conflicts and reserved chords, the top bar at the narrowest window,
// the telemetry tab's height with VTEC, the readout strip at its narrowest.
// ENGINELAB_SNAPSHOT_DIR, when set, receives a PNG of each layout checked.

#include <enginelab/app/AccuracySheetWindow.hpp>
#include <enginelab/app/ActionMap.hpp>
#include <enginelab/app/DashboardModel.hpp>
#include <enginelab/app/ReadoutStrip.hpp>
#include <enginelab/app/SidePanel.hpp>
#include <enginelab/app/Theme.hpp>
#include <enginelab/app/TopBar.hpp>
#include <enginelab/app/TopMenus.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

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

[[nodiscard]] juce::KeyPress parsed(const char* description) {
    return juce::KeyPress::createFromDescription(description);
}

void checkActionMap() {
    using enginelab::ActionMap;
    using enginelab::AppAction;
    ActionMap map { ActionMap::DefaultsOnly {} };
    juce::String error;
    // UA-03: an unmodified binding also answers its key with Shift held, so a
    // Shift binding of the same key is the same event.
    require(!map.fromJson(R"({ "pause": "shift + Q" })", error) && error.contains("Conflict"),
            "Shift+Q conflicts with the throttle's Q");
    require(map.fromJson(R"({ "pause": "ctrl + Q" })", error), "Ctrl+Q does not conflict with Q");
    // UA-04: the save chords are the main component's before any action.
    ActionMap fresh { ActionMap::DefaultsOnly {} };
    for (const auto* chord : { R"({ "pause": "ctrl + S" })", R"({ "pause": "ctrl + shift + S" })" })
        require(!fresh.fromJson(chord, error) && error.contains("Reserved"), "a save chord is reserved");
    require(fresh.fromJson(R"({ "pause": "alt + S" })", error), "Alt+S is free");
    // UA-07: the menu and the engine picker have chords of their own, which
    // no held control reads.
    ActionMap defaults { ActionMap::DefaultsOnly {} };
    const auto menu = juce::KeyPress('M', juce::ModifierKeys::commandModifier, 0);
    require(defaults.matches(AppAction::moreMenu, menu), "Ctrl+M opens the menu");
    require(!defaults.matches(AppAction::layerUp, menu), "Ctrl+M is not the layer step");
    require(defaults.matches(AppAction::layerUp, juce::KeyPress('M', {}, 'm')), "M still steps the layer");
    require(defaults.matches(AppAction::engineMenu, juce::KeyPress('P', juce::ModifierKeys::commandModifier, 0)),
            "Ctrl+P opens the engine picker");
    ActionMap roundTrip { ActionMap::DefaultsOnly {} };
    require(roundTrip.fromJson(defaults.toJson(), error), "the defaults read back: " + error.toStdString());
    require(parsed("ctrl + M").isValid(), "a chord's description parses");
}

// The keyboard of 0.13.0, the interface before "Test cell": a new interface
// may move a command, never its key. tests/data/ui/default-keybindings.json
// is that reference; ENGINELAB_SNAPSHOT_DIR receives today's map beside it.
void checkKeymapUnchanged() {
    const enginelab::ActionMap defaults { enginelab::ActionMap::DefaultsOnly {} };
    const auto json = defaults.toJson();
    const auto directory = juce::SystemStats::getEnvironmentVariable("ENGINELAB_SNAPSHOT_DIR", {});
    if (directory.isNotEmpty())
        (void)juce::File(directory).getChildFile("default-keybindings.json").replaceWithText(json);
    const auto reference = juce::File(ENGINELAB_CATALOG_ROOT).getChildFile("tests/data/ui/default-keybindings.json");
    require(reference.existsAsFile(), "the reference key map exists");
    const auto normalised = [](juce::String text) { return text.removeCharacters("\r").trim(); };
    require(normalised(reference.loadFileAsString()) == normalised(json),
            "every default key is the one of 0.13.0 (tests/data/ui/default-keybindings.json)");
}

// The "Test cell" theme: every text colour readable on every panel fill
// (WCAG 2.1 1.4.3, 4.5:1), and the characters the text fonts lack drawn by
// the embedded fallbacks, not by a system font or an empty box.
// Issue #10: at 200 % Windows scale the 1,280 x 720 minimum window was cut
// off. A work area too small for the largest window minimum (1,280 wide, the
// Audio workshop's 800 high) and the system's title bar shrinks the desktop.
void checkScreenFit() {
    using enginelab::ui::desktopScaleToFit;
    const auto fits = [](juce::Rectangle<int> area) {
        const auto scale = static_cast<double>(desktopScaleToFit(area));
        return enginelab::ui::smallestFittedWidth * scale + 16.0 <= area.getWidth() + 0.01
            && enginelab::ui::smallestFittedHeight * scale + 40.0 <= area.getHeight() + 0.01;
    };
    require(desktopScaleToFit({ 0, 0, 1'920, 1'040 }) == 1.0F, "a 1080p screen at 100 % keeps the full size");
    require(desktopScaleToFit({ 0, 0, 2'560, 1'400 }) == 1.0F, "a large screen is never enlarged");
    for (const auto area : { juce::Rectangle<int>(0, 0, 1'280, 680),   // 1080p at 150 %
                             juce::Rectangle<int>(0, 0, 1'280, 672),   // 1440p at 200 %
                             juce::Rectangle<int>(0, 0, 1'366, 728),   // 768p laptop at 100 %
                             juce::Rectangle<int>(0, 0, 960, 500) })   // 1080p at 200 %
        require(desktopScaleToFit(area) < 1.0F && fits(area),
                "a small or scaled screen holds the largest window minimum with its title bar");
    require(desktopScaleToFit({ 0, 0, 1'280, 680 }) == 0.80F, "1080p at 150 % runs at 0.80");
    require(desktopScaleToFit({ 0, 0, 200, 150 }) == 0.5F, "the scale stops at one half");
    require(desktopScaleToFit({}) == 1.0F, "no display reads no shrink");
}

void checkTheme() {
    namespace colours = enginelab::ui::colours;
    using enginelab::ui::contrastRatio;
    require(std::abs(contrastRatio(juce::Colours::black, juce::Colours::white) - 21.0) < 1.0e-9,
            "the contrast ratio is WCAG's (black on white is 21:1)");
    const std::pair<const char*, juce::Colour> texts[] = {
        { "text", colours::text }, { "muted", colours::muted }, { "label", colours::label },
        { "accent", colours::accent }, { "ok", colours::ok }, { "critical", colours::critical },
        { "intake", colours::intake }, { "pressureLow", colours::pressureLow } };
    const std::pair<const char*, juce::Colour> fills[] = {
        { "background", colours::background }, { "chrome", colours::chrome }, { "panel", colours::panel },
        { "panelRaised", colours::panelRaised }, { "well", colours::well }, { "selection", colours::selection },
        { "okFill", colours::okFill }, { "warnFill", colours::warnFill }, { "criticalFill", colours::criticalFill } };
    for (const auto& [textName, textColour] : texts)
        for (const auto& [fillName, fillColour] : fills)
            require(contrastRatio(textColour, fillColour) >= 4.5,
                    std::string(textName) + " on " + fillName + " reaches 4.5:1");
    // Ink on a lit lamp or an inverted control.
    for (const auto lit : { colours::text, colours::accent, colours::ok, colours::critical })
        require(contrastRatio(colours::ink, lit) >= 4.5, "ink on a lit lamp reaches 4.5:1");

    const auto lambda = enginelab::ui::utf8("\xce\xbb");
    const auto sans = enginelab::ui::uiFont(14.0F).findSuitableFontForText(lambda);
    const auto mono = enginelab::ui::monoFont(14.0F).findSuitableFontForText(lambda);
    require(sans.getTypefacePtr() != nullptr && sans.getTypefacePtr()->getName().startsWith("Inter"),
            "a lambda in interface text is drawn by the embedded Inter");
    require(mono.getTypefacePtr() != nullptr && mono.getTypefacePtr()->getName().startsWith("JetBrains"),
            "a lambda in a figure is drawn by the embedded JetBrains Mono");
    // JUCE's text cache compares two equal fonts field by field, the fallback
    // names character by character, at each lookup of every drawText.
    require(std::string_view(enginelab::ui::symbolsSans).size() <= 4
                && std::string_view(enginelab::ui::symbolsMono).size() <= 4,
            "the fallback typeface names stay short");
    const auto plain = enginelab::ui::uiFont(14.0F).findSuitableFontForText("Torque");
    require(plain.getTypefacePtr() != nullptr && plain.getTypefacePtr()->getName().startsWith("Barlow"),
            "Latin text stays in Barlow Semi Condensed");

    // The thin space grouping a figure's thousands is in neither mono font:
    // the system's fallback draws it, from one typeface asked once (a new one
    // at each shaping cost the message thread 3-10 ms/s), and as JUCE's own
    // fallback to the system draws it: the same font, the same width.
    const auto thinSpace = juce::String::charToString(static_cast<juce::juce_wchar>(0x2009));
    const auto first = enginelab::ui::monoFont(34.0F).findSuitableFontForText(thinSpace);
    const auto second = enginelab::ui::monoFont(34.0F).findSuitableFontForText(thinSpace);
    require(first.getTypefacePtr() != nullptr && first.getTypefacePtr() == second.getTypefacePtr(),
            "a figure's thin space is drawn from one system typeface, not a new one each time");
    auto systemOnly = enginelab::ui::monoFont(34.0F);
    systemOnly.setPreferredFallbackFamilies({ enginelab::ui::symbolsMono });
    const auto system = systemOnly.findSuitableFontForText(thinSpace);
    require(system.getTypefacePtr() != nullptr
                && system.getTypefacePtr()->getName() == first.getTypefacePtr()->getName()
                && system.getTypefacePtr()->getStyle() == first.getTypefacePtr()->getStyle(),
            "the thin space comes from the typeface the system's fallback gives");
    const auto speed = enginelab::ui::groupedInteger(10'500.0);
    require(juce::GlyphArrangement::getStringWidth(enginelab::ui::monoFont(34.0F), speed)
                == juce::GlyphArrangement::getStringWidth(systemOnly, speed),
            "a grouped figure is as wide as with the system's own fallback");
}

// Every command the top bar of 0.13.0 offered (tests/data/ui/commands.txt,
// "top bar") is in one of the Test cell menus, and only once.
void checkMenusCoverCommands() {
    using enginelab::ui::TopMenu;
    const auto inventory = juce::File(ENGINELAB_CATALOG_ROOT).getChildFile("tests/data/ui/commands.txt");
    require(inventory.existsAsFile(), "the command inventory exists");
    juce::StringArray listed;
    for (const auto menu : { TopMenu::design, TopMenu::tune, TopMenu::test, TopMenu::listen, TopMenu::more })
        for (const auto& entry : enginelab::ui::menuEntries(menu, {})) {
            require(!listed.contains(entry.id), "a command is in one menu only: " + entry.id.toStdString());
            listed.add(entry.id);
        }
    juce::StringArray lines;
    lines.addLines(inventory.loadFileAsString());
    auto topBarCommands = 0;
    for (const auto& line : lines) {
        if (line.trim().isEmpty() || line.trimStart().startsWithChar('#')) continue;
        const auto id = line.upToFirstOccurrenceOf("|", false, false).trim();
        const auto where = line.fromFirstOccurrenceOf("|", false, false).trim();
        if (!where.startsWith("top bar") || id == "engine.pick") continue;
        ++topBarCommands;
        require(listed.contains(id), "the command " + id.toStdString() + " of the 0.13.0 top bar is in a menu");
    }
    require(topBarCommands >= 20, "the inventory lists the top bar's commands");
}

void checkTopBar() {
    enginelab::ui::TopBar bar;
    // 1024 is a 1280 px window at 125 %.
    for (const auto width : { 1024, 1280, 1440, 1920, 2560 }) {
        bar.setBounds(0, 0, width, enginelab::ui::TopBar::height);
        std::vector<juce::Component*> parts;
        for (auto* child : bar.getChildren())
            if (child->isVisible()) parts.push_back(child);
        require(parts.size() == 6, "the plate and the five menus are always shown");
        for (std::size_t a = 0; a < parts.size(); ++a) {
            require(bar.getLocalBounds().contains(parts[a]->getBounds()), "a menu stays in the bar");
            require(!parts[a]->getBounds().intersects(bar.lampsArea()),
                    "at " + std::to_string(width) + " px the lamps leave the menus and the plate alone");
            for (std::size_t b = a + 1; b < parts.size(); ++b)
                require(!parts[a]->getBounds().intersects(parts[b]->getBounds()),
                        "at " + std::to_string(width) + " px two menus do not overlap (audit APP-09)");
        }
        if (width >= 1440) require(bar.shownLampCount() == 11, "a wide bar shows every lamp");
        require(bar.shownLampCount() >= 6, "even a short bar keeps the essential lamps");
        if (width == 1280) snapshot(bar, "topbar-1280.png");
    }
}

void checkTelemetry(const enginelab::EngineCatalogLoadResult& catalog) {
    const auto ls3 = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [](const auto& entry) { return entry.config.name.find("LS3") != std::string::npos; });
    require(ls3 != catalog.entries.end(), "catalog has the LS3");
    auto plain = ls3->config;
    auto vtec = ls3->config;
    require(!enginelab::vtecCamsFitted(plain) && enginelab::fitVtecCams(vtec), "VTEC cams fit the LS3");
    // A model holds a whole EngineState and render snapshot: on the heap.
    const auto plainModel = std::make_unique<enginelab::DashboardModel>(plain);
    const auto vtecModel = std::make_unique<enginelab::DashboardModel>(vtec);
    enginelab::ui::TelemetryPanel plainPanel(*plainModel);
    enginelab::ui::TelemetryPanel vtecPanel(*vtecModel);
    // APP-07: the VTEC row is one 24 px row more, and the buttons beside the
    // fuel-injection heading move down with it.
    require(vtecPanel.preferredHeight() - plainPanel.preferredHeight() == 24,
            "the VTEC row adds its height to the telemetry tab");
    plainPanel.setSize(380, plainPanel.preferredHeight());
    vtecPanel.setSize(380, vtecPanel.preferredHeight());
    std::vector<int> plainY, vtecY;
    for (auto* child : plainPanel.getChildren()) plainY.push_back(child->getY());
    for (auto* child : vtecPanel.getChildren()) vtecY.push_back(child->getY());
    require(plainY.size() == vtecY.size() && !plainY.empty(), "both panels have their buttons");
    for (std::size_t k = 0; k < plainY.size(); ++k)
        require(vtecY[k] - plainY[k] == 24, "the fuel-injection buttons follow the VTEC row");
    snapshot(vtecPanel, "telemetry-vtec.png");
}

void checkReadouts(const enginelab::EngineCatalogLoadResult& catalog) {
    const auto model = std::make_unique<enginelab::DashboardModel>(catalog.entries.front().config);
    model->state.rpm = 3250.0;
    model->state.cycleAveragedTorqueNm = 180.0;
    model->state.cycleAveragedPowerKw = 62.0;
    model->state.exhaustTemperatureC = 722.0;
    enginelab::ui::ReadoutStrip strip(*model);
    // An empty history draws no sparkline; a short one starts on the right.
    strip.setSize(652, enginelab::ui::ReadoutStrip::height);
    snapshot(strip, "readouts-empty.png");
    for (auto index = 0; index < 120; ++index) {
        auto sample = model->state;
        const auto rise = static_cast<double>(index) / 119.0;
        sample.cycleAveragedTorqueNm = 40.0 + 140.0 * rise;
        sample.cycleAveragedPowerKw = 8.0 + 54.0 * rise * rise;
        sample.manifoldPressureKpa = 35.0 + 60.0 * rise;
        sample.airFuelRatioValid = index % 40 != 0;
        sample.airFuelRatio = 14.7 - 2.0 * rise;
        sample.exhaustTemperatureC = 450.0 + 270.0 * rise;
        sample.coolantTemperatureC = 89.0;
        model->telemetry.push(sample);
    }
    snapshot(strip, "readouts-652.png");
    strip.setSize(1100, enginelab::ui::ReadoutStrip::height);
    snapshot(strip, "readouts-1100.png");
}


// Test > Accuracy sheet (assets/accuracy-sheet.csv, scripts/accuracy-sheet.ps1):
// every catalogue engine is on it; each maker figure is one of the sourced
// points of tests/reference-data, never invented, and an engine those files do
// not name shows "no maker figure"; the gaps the file prints are its own
// figures'; the window lays every engine out.
void checkAccuracySheet(const enginelab::EngineCatalogLoadResult& catalog) {
    using enginelab::AccuracyFigure;
    const auto root = juce::File(ENGINELAB_CATALOG_ROOT);
    const auto sheet = enginelab::loadAccuracySheet(enginelab::accuracySheetFile(root));
    require(sheet.error.isEmpty(), "the accuracy sheet reads: " + sheet.error.toStdString());
    require(sheet.engines.size() == catalog.entries.size(), "the accuracy sheet lists every catalogue engine once");

    struct Point final {
        juce::String filter, metric;
        double rpm {}, value {};
        juce::String source;
    };
    std::vector<Point> points;
    for (const auto* name : { "catalog-manufacturer-points.csv", "accuracy-sheet-points.csv" }) {
        const auto file = root.getChildFile("tests/reference-data").getChildFile(name);
        require(file.existsAsFile(), std::string("the maker points exist: ") + name);
        juce::StringArray lines;
        lines.addLines(file.loadFileAsString());
        for (auto index = 1; index < lines.size(); ++index) {
            if (lines[index].trim().isEmpty() || lines[index].startsWithChar('#')) continue;
            const auto fields = enginelab::splitCsvLine(lines[index]);
            require(fields.size() == 6, "a maker point has six fields");
            points.push_back({ fields[0], fields[1], fields[2].getDoubleValue(), fields[3].getDoubleValue(), fields[5] });
        }
    }
    auto withMaker = 0;
    for (const auto& entry : catalog.entries) {
        const auto name = juce::String::fromUTF8(entry.config.name.c_str());
        const auto found = std::find_if(sheet.engines.begin(), sheet.engines.end(),
                                        [&name](const auto& engine) { return engine.name == name; });
        require(found != sheet.engines.end(), "the accuracy sheet has " + entry.config.name);
        const std::pair<const char*, const AccuracyFigure*> figures[] {
            { "power_kw", &found->power }, { "torque_nm", &found->torque } };
        for (const auto& pair : figures) {
            const auto* metric = pair.first;
            const auto* figure = pair.second;
            const auto point = std::find_if(points.begin(), points.end(), [&](const Point& candidate) {
                return candidate.metric == metric && name.containsIgnoreCase(candidate.filter);
            });
            const auto what = entry.config.name + " " + metric;
            require(figure->simulatedPeak > 0.0 && figure->simulatedPeakRpm > 0.0, what + " has a simulated peak");
            if (point == points.end()) {
                require(!figure->maker && figure->source == "no maker figure" && !figure->atMakerRpm,
                        what + " has no sourced point, so no maker figure");
                require(enginelab::describeGap(enginelab::gapPercent(figure->simulatedPeak, figure->maker))
                            == "no maker figure", what + " reads \"no maker figure\"");
                continue;
            }
            ++withMaker;
            require(figure->maker && std::abs(*figure->maker - point->value) < 0.05
                        && std::abs(figure->makerRpm - point->rpm) < 0.5 && figure->source == point->source,
                    what + " shows its sourced maker point, not another figure");
            require(figure->atMakerRpm.has_value() && figure->hold.isNotEmpty(),
                    what + " has the figure held at its maker's speed");
        }
    }
    require(withMaker >= 28, "the 14 sourced engines show their makers' power and torque");
    // The file's own gap columns agree with its figures (rounded to 0.1 %).
    juce::StringArray lines;
    lines.addLines(enginelab::accuracySheetFile(root).loadFileAsString());
    juce::StringArray header;
    for (const auto& line : lines) {
        if (line.trim().isEmpty() || line.startsWithChar('#')) continue;
        const auto fields = enginelab::splitCsvLine(line);
        if (header.isEmpty()) {
            header = fields;
            continue;
        }
        const auto value = [&](const char* column) { return fields[header.indexOf(column)]; };
        if (value("maker_value").isEmpty()) continue;
        const auto maker = value("maker_value").getDoubleValue();
        const auto peakGap = (value("sim_peak").getDoubleValue() - maker) / maker * 100.0;
        const auto heldGap = (value("sim_at_maker_rpm").getDoubleValue() - maker) / maker * 100.0;
        require(std::abs(peakGap - value("peak_gap_percent").getDoubleValue()) < 0.051
                    && std::abs(heldGap - value("gap_at_maker_rpm_percent").getDoubleValue()) < 0.051,
                "the sheet's gaps are its own figures' (" + value("engine").toStdString() + ")");
    }

    const auto test = enginelab::ui::menuEntries(enginelab::ui::TopMenu::test, {});
    require(std::any_of(test.begin(), test.end(), [](const auto& entry) { return entry.id == "window.accuracy"; }),
            "the Test menu opens the accuracy sheet");
    enginelab::AccuracySheetWindow window(sheet, juce::String::fromUTF8(catalog.entries.front().config.name.c_str()));
    auto& table = window.table();
    require(table.getHeight() >= static_cast<int>(sheet.engines.size()) * 80,
            "the accuracy sheet's table holds a block for every engine");
    require(table.getWidth() >= 900, "the accuracy sheet's columns fit the table");
    snapshot(table, "accuracy-sheet.png");
}

} // namespace

int main() {
    juce::ScopedJuceInitialiser_GUI initialiseGui;
    enginelab::ui::LookAndFeel lookAndFeel;
    juce::LookAndFeel::setDefaultLookAndFeel(&lookAndFeel);
    checkTheme();
    checkScreenFit();
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(!catalog.entries.empty(), "catalog loads");
    checkActionMap();
    checkKeymapUnchanged();
    checkMenusCoverCommands();
    checkTopBar();
    checkTelemetry(catalog);
    checkReadouts(catalog);
    checkAccuracySheet(catalog);
    std::cout << "App layout: theme, key map, top bar, telemetry, readouts and accuracy sheet PASS\n";
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    return 0;
}
