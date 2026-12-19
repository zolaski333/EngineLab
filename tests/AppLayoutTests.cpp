// The main window's own components, built for real (audit lot 7): the key
// map's conflicts and reserved chords, the top bar at the narrowest window,
// the telemetry tab's height with VTEC, the readout strip at its narrowest,
// the datalog viewer's layout and its reading of a long log.
// ENGINELAB_SNAPSHOT_DIR, when set, receives a PNG of each layout checked.

#include <enginelab/app/ActionMap.hpp>
#include <enginelab/app/DashboardModel.hpp>
#include <enginelab/app/DataLogViewerWindow.hpp>
#include <enginelab/app/ReadoutStrip.hpp>
#include <enginelab/app/SidePanel.hpp>
#include <enginelab/app/Theme.hpp>
#include <enginelab/app/TopBar.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/runtime/DataLogReader.hpp>
#include <enginelab/runtime/DataLogger.hpp>

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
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
    const auto plain = enginelab::ui::uiFont(14.0F).findSuitableFontForText("Torque");
    require(plain.getTypefacePtr() != nullptr && plain.getTypefacePtr()->getName().startsWith("Barlow"),
            "Latin text stays in Barlow Semi Condensed");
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

// The datalog viewer: its geometry at the smallest and larger windows, with
// none, some and every channel plotted; the real component on a logger's
// CSV (default channels, the cursor's readout, a malformed file's report);
// and a long log read on the loader thread while the message thread goes on,
// with the paint of the whole log timed (printed, not asserted).
void checkDataLogViewer() {
    using namespace enginelab::ui;
    const auto inside = [](juce::Rectangle<int> outer, juce::Rectangle<int> inner) {
        return !inner.isEmpty() && outer.contains(inner);
    };
    constexpr int channels = 19;
    for (const auto& size : { juce::Point<int>(dataLogViewerMinimumWidth, dataLogViewerMinimumHeight),
                              juce::Point<int>(1'100, 640), juce::Point<int>(1'920, 1'080) }) {
        const juce::Rectangle<int> bounds(0, 0, size.x, size.y);
        for (const auto selected : { 0, 1, 3, channels }) {
            const auto where = " at " + std::to_string(size.x) + " x " + std::to_string(size.y) + ", "
                + std::to_string(selected) + " plotted";
            const auto layout = layoutDataLogViewer(bounds, channels, selected);
            const std::vector<juce::Rectangle<int>> parts { layout.openButton, layout.lastButton, layout.fitButton,
                                                            layout.fileLabel, layout.channelList, layout.plot,
                                                            layout.readout };
            for (std::size_t a = 0; a < parts.size(); ++a) {
                require(inside(bounds, parts[a]), "a viewer part is on screen" + where);
                for (std::size_t b = a + 1; b < parts.size(); ++b)
                    require(!parts[a].intersects(parts[b]), "two viewer parts do not overlap" + where);
            }
            require(layout.fileLabel.getWidth() >= 200, "the file's summary has room" + where);
            require(layout.plot.getWidth() >= 2 * layout.channelList.getWidth(), "the plot is the widest part" + where);
            require(inside(layout.plot, layout.timeAxis) && layout.timeAxis.getBottom() == layout.plot.getBottom(),
                    "the time axis is the plot's bottom" + where);
            require(static_cast<int>(layout.channelRows.size()) == channels, "one row a channel" + where);
            for (std::size_t row = 0; row < layout.channelRows.size(); ++row) {
                const auto& r = layout.channelRows[row];
                require(r.getX() == 0 && r.getWidth() == layout.channelList.getWidth()
                            && r.getHeight() == dataLogChannelRowHeight
                            && r.getY() == static_cast<int>(row) * dataLogChannelRowHeight,
                        "the channel rows stack in the list" + where);
            }
            require(static_cast<int>(layout.lanes.size()) == selected, "one lane a plotted channel" + where);
            for (std::size_t lane = 0; lane < layout.lanes.size(); ++lane) {
                const auto& l = layout.lanes[lane];
                require(inside(layout.plot, l) && !l.intersects(layout.timeAxis), "a lane is in the plot" + where);
                require(l.getHeight() >= 12, "a lane is at least 12 px high" + where);
                if (lane > 0) require(l.getY() > layout.lanes[lane - 1].getBottom(), "lanes stack apart" + where);
            }
            if (selected > 0) {
                require(layout.lanes.front().getY() == layout.plot.getY()
                            && layout.lanes.back().getBottom() == layout.timeAxis.getY(),
                        "the lanes fill the plot" + where);
                const auto [shortest, tallest] = std::minmax_element(
                    layout.lanes.begin(), layout.lanes.end(),
                    [](const auto& a, const auto& b) { return a.getHeight() < b.getHeight(); });
                require(tallest->getHeight() - shortest->getHeight() <= 1, "the lanes share the height" + where);
            }
        }
    }

    // The component, on a logger's CSV.
    std::string csv = enginelab::DataLogger::header() + '\n';
    for (int row = 0; row < 500; ++row) {
        enginelab::EngineState state;
        state.rpm = 1'000.0 + 10.0 * row;
        state.throttle = 0.5;
        state.torqueNm = 120.0;
        csv += enginelab::DataLogger::row(state, 0.02 * row) + '\n';
    }
    csv += "12.0,oops\n"; // a cut row
    std::istringstream stream(csv);
    auto logged = std::make_shared<enginelab::DataLog>(enginelab::parseDataLog(stream));
    require(logged->ok() && logged->rows() == 500, "the viewer's log parses");
    DataLogViewer viewer;
    viewer.setSize(dataLogViewerMinimumWidth, dataLogViewerMinimumHeight);
    viewer.setLog(logged, juce::File::getCurrentWorkingDirectory().getChildFile("test-log.csv"));
    require(viewer.selection().size() == static_cast<std::size_t>(channels), "a box a channel");
    require(std::count(viewer.selection().begin(), viewer.selection().end(), true) == 3,
            "rpm, throttle and torque are plotted first");
    require(viewer.layout().lanes.size() == 3, "three lanes");
    require(viewer.statusText().contains("500 rows") && viewer.statusText().contains("1 row skipped")
                && viewer.statusText().contains("line 502"),
            "the summary counts the rows and names the bad line: " + viewer.statusText().toStdString());
    for (int channel = 0; channel < channels; ++channel) {
        auto& button = viewer.channelButton(channel);
        require(button.isVisible() && button.getWidth() > 100 && button.getHeight() > 0, "a channel's box is shown");
    }
    viewer.setSelected(channels - 1, true);
    require(viewer.layout().lanes.size() == 4, "ticking a channel adds its lane");
    viewer.setSelected(0, false);
    require(viewer.layout().lanes.size() == 3, "unticking a channel takes its lane away");
    viewer.setCursorSeconds(2.009);
    const auto readout = viewer.readoutText();
    require(readout.contains("t 2.000 s") && readout.contains("limits none"),
            "the cursor reads the nearest row and the limits: " + readout.toStdString());
    viewer.setWindow({ 4.0, 5.0 });
    require(std::abs(viewer.window().start - 4.0) < 1.0e-9 && std::abs(viewer.window().span() - 1.0) < 1.0e-9,
            "a window inside the log is kept");
    viewer.setWindow({ 9.0, 19.0 });
    require(viewer.window().end <= logged->endSeconds() + 1.0e-9, "a window past the log's end is brought back");
    snapshot(viewer, "datalog-viewer-760.png");

    // A file that is no log: refused, with its reason shown.
    std::istringstream bad("1,2,3\n4,5,6\n");
    viewer.setLog(std::make_shared<enginelab::DataLog>(enginelab::parseDataLog(bad)), juce::File());
    require(viewer.statusText().contains("not a header"), "a refused file says why: " + viewer.statusText().toStdString());
    require(viewer.layout().lanes.empty(), "a refused file plots nothing");

    // A long log: one hour at the logger's 50 rows a second, read off the
    // message thread.
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("enginelab-viewer-long.csv");
    {
        (void)file.deleteFile();
        juce::FileOutputStream out(file);
        require(out.openedOk(), "the long log is written");
        out << enginelab::DataLogger::header().c_str() << "\n";
        enginelab::EngineState state;
        for (int row = 0; row < 180'000; ++row) {
            state.rpm = 3'000.0 + 2'500.0 * std::sin(row * 0.002);
            state.throttle = 0.5 + 0.5 * std::sin(row * 0.0007);
            state.torqueNm = 150.0 + 40.0 * std::cos(row * 0.003);
            out << enginelab::DataLogger::row(state, 0.02 * row).c_str() << "\n";
        }
    }
    viewer.setSize(1'100, 640);
    using clock = std::chrono::steady_clock;
    const auto opened = clock::now();
    viewer.open(file);
    const auto openMs = std::chrono::duration<double, std::milli>(clock::now() - opened).count();
    require(viewer.loading(), "open() returns while the log is still being read");
    while (viewer.loading() && clock::now() - opened < std::chrono::seconds(60))
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto readSeconds = std::chrono::duration<double>(clock::now() - opened).count();
    require(!viewer.loading(), "the long log is read within a minute");
    const auto handed = clock::now();
    viewer.collectLoaded();
    const auto handOverMs = std::chrono::duration<double, std::milli>(clock::now() - handed).count();
    require(viewer.log() != nullptr && viewer.log()->rows() == 180'000, "the long log is shown whole");
    juce::Image canvas(juce::Image::ARGB, viewer.getWidth(), viewer.getHeight(), true);
    double paintThree = 1.0e9;
    double paintAll = 1.0e9;
    for (int repeat = 0; repeat < 5; ++repeat) {
        juce::Graphics g(canvas);
        const auto start = clock::now();
        viewer.paintEntireComponent(g, false);
        paintThree = std::min(paintThree, std::chrono::duration<double, std::milli>(clock::now() - start).count());
    }
    for (int channel = 0; channel < channels; ++channel) viewer.setSelected(channel, true);
    for (int repeat = 0; repeat < 5; ++repeat) {
        juce::Graphics g(canvas);
        const auto start = clock::now();
        viewer.paintEntireComponent(g, false);
        paintAll = std::min(paintAll, std::chrono::duration<double, std::milli>(clock::now() - start).count());
    }
    snapshot(viewer, "datalog-viewer-long.png");
    std::cout << "Datalog viewer, 1 h log (180,000 rows, " << file.getSize() / 1'000'000 << " MB): open() "
              << openMs << " ms, read " << readSeconds << " s on the loader thread, hand-over " << handOverMs
              << " ms, whole-log paint " << paintThree << " ms (3 lanes) / " << paintAll
              << " ms (19 lanes), min of 5\n";
    (void)file.deleteFile();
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
    checkDataLogViewer();
    std::cout << "App layout: theme, key map, top bar, telemetry, readouts and datalog viewer PASS\n";
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    return 0;
}
