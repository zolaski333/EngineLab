// The main window's own components, built for real (audit lot 7): the key
// map's conflicts and reserved chords, the top bar at the narrowest window,
// the telemetry tab's height with VTEC, the readout strip at its narrowest,
// the engine plate's line (a rotary counted in rotors),
// the datalog viewer's layout and its reading of a long log.
// ENGINELAB_SNAPSHOT_DIR, when set, receives a PNG of each layout checked.

#include <enginelab/app/AccuracySheetWindow.hpp>
#include <enginelab/app/ActionMap.hpp>
#include <enginelab/app/DashboardModel.hpp>
#include <enginelab/app/DynoPanel.hpp>
#include <enginelab/app/DataLogViewerWindow.hpp>
#include <enginelab/app/HelpWindow.hpp>
#include <enginelab/app/OffByDefaultWindow.hpp>
#include <enginelab/app/ListeningRoomSettings.hpp>
#include <enginelab/app/ReadoutStrip.hpp>
#include <enginelab/app/SidePanel.hpp>
#include <enginelab/app/Theme.hpp>
#include <enginelab/app/TopBar.hpp>
#include <enginelab/app/TopMenus.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/runtime/DataLogReader.hpp>
#include <enginelab/runtime/DataLogger.hpp>
#include <enginelab/foundation/OffByDefaultFeatures.hpp>
#include <enginelab/app/WhySoundWindow.hpp>
#include <enginelab/diagnostics/SoundExplanation.hpp>

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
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

// A heading in capitals is drawn in sentence case, but an acronym keeps its
// capitals: the Equipment window's "VTEC" read "Vtec" (screen tour
// 2026-12-11). Each heading is drawn pixel for pixel as its intended text.
void checkSectionHeadings() {
    const juce::Rectangle<float> area { 0.0F, 0.0F, 240.0F, 24.0F };
    const auto render = [&area](const std::function<void(juce::Graphics&)>& paint) {
        juce::Image image(juce::Image::ARGB, static_cast<int>(area.getWidth()), static_cast<int>(area.getHeight()), true);
        juce::Graphics g(image);
        paint(g);
        return image;
    };
    const auto same = [](const juce::Image& left, const juce::Image& right) {
        for (int y = 0; y < left.getHeight(); ++y)
            for (int x = 0; x < left.getWidth(); ++x)
                if (left.getPixelAt(x, y) != right.getPixelAt(x, y)) return false;
        return true;
    };
    const auto heading = [&](const juce::String& text) {
        return render([&](juce::Graphics& g) { enginelab::ui::drawSectionLabel(g, area, text); });
    };
    const auto plain = [&](const juce::String& text) {
        return render([&](juce::Graphics& g) {
            g.setColour(enginelab::ui::colours::label);
            g.setFont(enginelab::ui::sectionFont());
            g.drawText(text, area, juce::Justification::centredLeft, true);
        });
    };
    require(!same(plain("VTEC"), plain("Vtec")), "the comparison tells capitals apart");
    require(same(heading("VTEC"), plain("VTEC")), "the VTEC heading keeps its capitals");
    require(same(heading("FUEL IN THE TANK"), plain("Fuel in the tank")), "a heading in capitals reads in sentence case");
    require(same(heading("ANTI-LAG"), plain("Anti-lag")), "a hyphenated heading reads in sentence case");
    require(same(heading("Saved runs"), plain("Saved runs")), "a sentence-case heading is drawn as written");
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

// The main window's layouts: the engine alone as before the ECU tuner could
// be docked, the tuner under it, the tuner in its place; every size the
// window takes leaves both their smallest height, and the divider goes where
// it is dragged.
void checkMainLayouts() {
    using enginelab::ui::LayoutSettings;
    using enginelab::ui::MainLayout;
    using enginelab::ui::mainAreas;
    require(LayoutSettings {}.layout == MainLayout::engine, "a new install shows the engine alone");
    for (const auto& window : { juce::Rectangle<int>(1'280, 720), juce::Rectangle<int>(1'440, 860),
                                juce::Rectangle<int>(1'920, 1'017), juce::Rectangle<int>(3'840, 2'160) }) {
        const auto alone = mainAreas(window, MainLayout::engine, 0.5);
        require(alone.ecu.isEmpty() && alone.divider.isEmpty(), "the engine alone shows no tuner");
        const auto only = mainAreas(window, MainLayout::ecu, 0.5);
        require(only.viewport.isEmpty() && only.ecu == alone.viewport, "the tuner alone takes the engine view's place");
        for (const auto share : { 0.0, 0.3, 0.5, 0.8, 1.0 }) {
            const auto both = mainAreas(window, MainLayout::engineAndEcu, share);
            require(both.topBar == alone.topBar && both.status == alone.status && both.controls == alone.controls
                        && both.side == alone.side && both.readouts == alone.readouts,
                    "docking the tuner moves nothing but the engine view");
            require(both.viewport.getHeight() >= enginelab::ui::minimumSharedViewHeight
                        && both.ecu.getHeight() >= enginelab::ui::minimumDockedEcuHeight,
                    "both keep their smallest height");
            require(both.viewport.getY() == alone.viewport.getY() && both.viewport.getBottom() == both.divider.getY()
                        && both.divider.getBottom() == both.ecu.getY()
                        && both.ecu.getBottom() == alone.viewport.getBottom(),
                    "the engine view, the divider and the tuner fill the view's place");
        }
        // Inside the divider's travel, whose ends the two smallest heights set.
        const auto middle = (alone.viewport.getY() + enginelab::ui::minimumSharedViewHeight
                             + alone.viewport.getBottom() - enginelab::ui::minimumDockedEcuHeight
                             - enginelab::ui::layoutDividerHeight) / 2;
        require(std::abs(mainAreas(window, MainLayout::engineAndEcu, enginelab::ui::ecuShareAt(window, middle))
                             .divider.getY() - middle) <= 1,
                "the divider follows the mouse");
        require(mainAreas(window, MainLayout::engineAndEcu, enginelab::ui::ecuShareAt(window, -5'000)).viewport.getHeight()
                    == enginelab::ui::minimumSharedViewHeight, "dragged too far up, it stops");
    }
    LayoutSettings settings;
    settings.layout = MainLayout::engineAndEcu;
    settings.ecuShare = 0.625;
    require(LayoutSettings::fromJson(settings.toJson()) == settings, "the layout survives a save and a load");
    for (const auto* damaged : { "", "[]", "{", R"({"layout": "upside_down", "ecu_share": "much"})" })
        require(LayoutSettings::fromJson(damaged) == LayoutSettings {}, "a damaged file keeps the defaults");
    // The Tune menu ticks the one shown, and offers them during a dyno run.
    enginelab::ui::MenuState state;
    state.layout = MainLayout::ecu;
    state.dynoRunning = true;
    auto ticked = 0;
    for (const auto& entry : enginelab::ui::menuEntries(enginelab::ui::TopMenu::tune, state)) {
        if (!entry.id.startsWith("layout.")) continue;
        require(entry.enabled, "a layout can be chosen during a dyno run");
        ticked += entry.ticked ? 1 : 0;
        require(entry.ticked == (entry.id == "layout.ecu"), "the layout shown is ticked");
    }
    require(ticked == 1, "one layout is ticked");
}

// The listening room: off by default with no file, said so in the More menu;
// its settings survive a save and a load; a damaged or partial file keeps
// the defaults, and a room without a file cannot be on.
void checkListeningRoomSettings() {
    using enginelab::ui::ListeningRoomSettings;
    const ListeningRoomSettings defaults;
    require(!defaults.enabled && defaults.file.isEmpty(), "the listening room is off by default, with no file");
    require(enginelab::ui::listeningRoomLabel(defaults, false) == "Listening room: off", "off says off");
    const auto more = enginelab::ui::menuEntries(enginelab::ui::TopMenu::more, {});
    const auto entry = std::find_if(more.begin(), more.end(),
        [](const auto& item) { return item.id == "settings.listeningRoom"; });
    require(entry != more.end() && entry->subMenu && entry->label == "Listening room: off",
            "the More menu shows the listening room, off");

    ListeningRoomSettings chosen;
    chosen.enabled = true;
    chosen.file = "C:/rooms/small hall.wav";
    chosen.wetMix = 0.5F;
    require(ListeningRoomSettings::fromJson(chosen.toJson()) == chosen, "the settings survive a save and a load");
    require(enginelab::ui::listeningRoomLabel(chosen, true) == "Listening room: small hall.wav, 50 % wet",
            "on says which room and how wet");
    require(enginelab::ui::listeningRoomLabel(chosen, false) == "Listening room: off",
            "a file that did not load leaves the room off");
    require(ListeningRoomSettings::fromJson("{ not json") == defaults, "a damaged file keeps the defaults");
    const auto noFile = ListeningRoomSettings::fromJson(R"({"enabled": true, "wet_mix": 7})");
    require(!noFile.enabled && noFile.wetMix == 1.0F, "no file is off, and the mix is clamped to 0-1");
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

// The telemetry's layout row counts a rotary's rotors, not its faces: the
// 13B read "INLINE  ·  6 cyl" (screen tour 2026-12-11).
void checkLayoutSummary(const enginelab::EngineCatalogLoadResult& catalog) {
    const auto named = [&catalog](const char* name) {
        const auto found = std::find_if(catalog.entries.begin(), catalog.entries.end(),
            [name](const auto& entry) { return entry.config.name.find(name) != std::string::npos; });
        require(found != catalog.entries.end(), std::string("catalog has the ") + name);
        return found->config;
    };
    const auto rotary = enginelab::ui::layoutSummary(named("13B"));
    require(rotary.startsWith("ROTARY") && rotary.endsWith("2 rotors"),
            "the 13B's layout row reads its two rotors, not \"" + rotary.toStdString() + "\"");
    const auto v8 = enginelab::ui::layoutSummary(named("LS3"));
    require(v8.startsWith("V") && v8.endsWith("8 cyl"), "the LS3's layout row reads V, 8 cylinders");

    // A carburetted engine has no injectors to list: a designed one read
    // "Port  ·  4 injectors", with a rail pressure and a duty cycle.
    const auto injected = named("K20");
    auto carburetted = injected;
    require(!carburetted.intakePaths.empty(), "the K20A has an intake path");
    for (auto& path : carburetted.intakePaths) path.geometry.carburettor.enabled = true;
    require(enginelab::ui::fuelSystemSummary(injected).endsWith("4 injectors"), "the K20A lists its injectors");
    require(enginelab::ui::fuelSystemSummary(carburetted) == "Carburettors", "carburettors are named as such");
    const auto injectedModel = std::make_unique<enginelab::DashboardModel>(injected);
    const auto carburettedModel = std::make_unique<enginelab::DashboardModel>(carburetted);
    enginelab::ui::TelemetryPanel injectedPanel(*injectedModel);
    enginelab::ui::TelemetryPanel carburettedPanel(*carburettedModel);
    require(injectedPanel.preferredHeight() - carburettedPanel.preferredHeight() == 2 * 24,
            "a carburetted engine shows no injector flow or duty cycle");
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

// The dyno holding a speed: what the ECU edits did to its torque, in words,
// and the run they leave marked among the others.
void checkHeldTorque(const enginelab::EngineCatalogLoadResult& catalog) {
    const auto model = std::make_unique<enginelab::DashboardModel>(catalog.entries.front().config);
    auto& state = model->state;
    const auto held = [&] { return enginelab::ui::heldTorqueText(state, model->units); };
    state.dynoTargetRpm = 4'000.0;
    require(held().line.isEmpty(), "off the dyno there is nothing to say");
    state.dynoActive = true;
    state.dynoMode = enginelab::DynoMode::continuousRamp;
    require(held().line.isEmpty(), "a sweep takes no edit");
    require(!enginelab::ui::dynoTakesEdits(state, true), "even with a hold asked for the next run");
    state.dynoMode = enginelab::DynoMode::hold;
    require(held().line.contains("measuring the torque"), "a held torque is waited for");
    auto& tuning = state.dynoTuning;
    tuning.torqueSettled = true;
    tuning.torqueNm = 200.0;
    require(held().line.contains("200.0") && !held().line.contains("edit"), "then shown, with no edit to speak of");
    tuning.editCount = 1;
    tuning.gainKnown = true;
    tuning.lastGainNm = tuning.totalGainNm = 2.5;
    require(held().line.contains("last edit +2.5") && !held().line.contains("all edits") && held().direction == 1,
            "one edit has one gain");
    tuning.editCount = 2;
    tuning.lastGainNm = -4.0;
    tuning.totalGainNm = -1.5;
    require(held().line.contains(juce::String::fromUTF8("last edit \xe2\x88\x92" "4.0"))
                && held().line.contains(juce::String::fromUTF8("all edits \xe2\x88\x92" "1.5")) && held().direction == -1,
            "a second one has its own and the sum");
    tuning.lastGainNm = 0.1;
    require(held().direction == 0, "less than the torque wanders is neither gained nor lost");
    tuning.lastGainNm = -4.0;
    enginelab::DynoRun run;
    run.id = 1;
    run.engineName = "Tuned";
    run.status = enginelab::DynoRunStatus::completed;
    enginelab::DynoPoint point;
    point.rpm = 4'000.0;
    point.torqueNm = point.correctedTorqueNm = 196.0;
    point.powerKw = point.correctedPowerKw = 82.1;
    run.points = { point };
    run.peakCorrectedPowerKw = 82.1;
    model->archivedRuns = { run, run };
    model->archivedRuns.back().id = 2;
    model->archivedRuns.back().tuningEditCount = 2;
    enginelab::ui::DynoPanel panel(*model, [] { return false; });
    panel.setSize(360, 700);
    panel.syncRuns();
    snapshot(panel, "dyno-tuning.png");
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
    // Every header field but the time and the limits is a numeric channel.
    const auto header = enginelab::DataLogger::header();
    const auto channels = static_cast<int>(std::count(header.begin(), header.end(), ',')) - 1;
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
              << " ms (" << channels << " lanes), min of 5\n";
    (void)file.deleteFile();
}

// The engine plate counts a rotary in rotors, not in faces: the 13B read
// "Inline-6 · 3 928 cm³ · 121.2 × 56.7 mm", its six faces as cylinders.
void checkEnginePlate(const enginelab::EngineCatalogLoadResult& catalog) {
    const auto find = [&catalog](std::string_view name) {
        const auto entry = std::find_if(catalog.entries.begin(), catalog.entries.end(),
            [name](const auto& candidate) { return candidate.config.name.find(name) != std::string::npos; });
        require(entry != catalog.entries.end(), "catalog has " + std::string(name));
        return entry->config;
    };
    const auto dot = juce::String::fromUTF8("  \xc2\xb7  ");
    const auto thinSpace = juce::String::fromUTF8("\xe2\x80\x89");
    const auto cubic = juce::String::fromUTF8(" cm\xc2\xb3");
    auto rotary = find("13B");
    require(rotary.cycle == enginelab::EngineCycle::rotary && rotary.rotary.rotorCount == 2U,
            "the 13B is a two-rotor rotary");
    // R 105, e 15, b 80 mm: 3 sqrt(3) R e b = 654.7 cc a face, 1,309 cc in all
    // (Mazda's 654 cc is the same figure, rounded down).
    const auto plate = enginelab::ui::engineSpecLine(rotary);
    require(plate == "Rotary, 2 rotors" + dot + "1" + thinSpace + "309" + cubic,
            "the 13B's plate gives rotors and their displacement: " + plate.toStdString());
    rotary.forcedInduction.enabled = true;
    rotary.forcedInduction.type = enginelab::ForcedInductionType::turbocharger;
    require(enginelab::ui::engineSpecLine(rotary).endsWith(dot + "turbo"), "a turbo rotary's plate says turbo");
    const auto k20 = enginelab::ui::engineSpecLine(find("K20"));
    require(k20.startsWith("Inline-4" + dot) && k20.contains(juce::String::fromUTF8("86 \xc3\x97 86 mm")),
            "a piston engine's plate keeps its layout, bore and stroke: " + k20.toStdString());
}

// More > Features off by default: the menu opens it; every listed feature has
// one block, none overlapping, each as tall as its wrapped text; at the
// window's narrowest the text wraps (the table grows) instead of running off
// its right edge.
void checkOffByDefaultWindow() {
    using enginelab::OffByDefaultWindow;
    const auto more = enginelab::ui::menuEntries(enginelab::ui::TopMenu::more, {});
    require(std::any_of(more.begin(), more.end(), [](const auto& entry) { return entry.id == "window.offByDefault"; }),
            "the More menu opens the features off by default");
    OffByDefaultWindow window;
    const auto check = [&window](const char* when) {
        const auto rows = window.rows();
        const auto& table = window.table();
        require(rows.size() == enginelab::offByDefaultFeatures.size(),
                std::string("every off-by-default feature has a block ") + when);
        for (const auto& feature : enginelab::offByDefaultFeatures) {
            const auto name = juce::String::fromUTF8(feature.name.data(), static_cast<int>(feature.name.size()));
            require(std::count_if(rows.begin(), rows.end(), [&name](const auto& row) { return row.name == name; }) == 1,
                    "one block for " + std::string(feature.name));
        }
        for (std::size_t index = 0; index < rows.size(); ++index) {
            const auto& bounds = rows[index].bounds;
            require(table.getLocalBounds().contains(bounds),
                    rows[index].name.toStdString() + "'s block lies inside the table " + when);
            require(rows[index].textHeight >= 4 * 13 && bounds.getHeight() > rows[index].textHeight,
                    rows[index].name.toStdString() + "'s block holds its name and four lines of text " + when);
            if (index > 0)
                require(rows[index - 1].bounds.getBottom() <= bounds.getY(),
                        rows[index].name.toStdString() + "'s block does not overlap the one above " + when);
        }
        require(table.getWidth() <= window.getWidth(), std::string("the table fits the window's width ") + when);
        return table.getHeight();
    };
    window.setSize(1'000, 720);
    const auto wideHeight = check("at 1,000 px");
    snapshot(window.table(), "off-by-default.png");
    window.setSize(OffByDefaultWindow::minimumWidth, 600);
    const auto narrowHeight = check("at the narrowest window");
    require(narrowHeight > wideHeight, "at the narrowest window the text wraps onto more lines");
    snapshot(window.table(), "off-by-default-narrow.png");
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

// Listen > Why this sound: its menu entry, and its statements laid out one
// under the other at every width the window allows, none outside the panel,
// none on another, every estimate marked.
void checkWhySound(const enginelab::EngineCatalogLoadResult& catalog) {
    using enginelab::ui::SoundExplanationView;
    const auto listen = enginelab::ui::menuEntries(enginelab::ui::TopMenu::listen, {});
    require(std::any_of(listen.begin(), listen.end(), [](const auto& entry) { return entry.id == "window.whySound"; }),
            "Listen has Why this sound");
    for (const auto* name : { "LS3", "Big Twin", "13B" }) {
        const auto engine = std::find_if(catalog.entries.begin(), catalog.entries.end(),
            [name](const auto& entry) { return entry.config.name.find(name) != std::string::npos; });
        require(engine != catalog.entries.end(), std::string("catalog has the ") + name);
        auto state = std::make_unique<enginelab::EngineState>();
        state->runningState = enginelab::RunningState::running;
        state->rpm = 3'000.0;
        state->exhaustTemperatureC = 700.0;
        state->throttle = 0.4;
        const auto sections = enginelab::explainSound(enginelab::analyseSoundGeometry(engine->config), *state);
        std::size_t lines = 0, estimates = 0;
        for (const auto& section : sections) {
            lines += section.lines.size();
            for (const auto& line : section.lines) estimates += line.estimate ? 1U : 0U;
        }
        SoundExplanationView view;
        view.setSize(720, 100);
        view.setSections(sections);
        auto previousHeight = 0;
        // 404 is the window's 420 px floor less a scroll bar; 1,200 a wide one.
        for (const auto width : { 1'200, 720, 560, 404 }) {
            const auto rows = view.layoutFor(width);
            require(rows.size() == 1 + sections.size() + lines, "an intro, a heading a section, a row a statement");
            std::size_t marked = 0;
            for (std::size_t index = 0; index < rows.size(); ++index) {
                const auto& row = rows[index];
                const auto where = std::string(name) + " at " + std::to_string(width) + " px, row " + std::to_string(index);
                require(row.bounds.getX() >= SoundExplanationView::margin
                            && row.bounds.getRight() <= width - SoundExplanationView::margin,
                        where + " stays inside the margins");
                require(row.bounds.getHeight() >= 12, where + " has at least one line of text");
                if (row.kind == SoundExplanationView::Row::Kind::line)
                    require(row.bounds.getX() >= SoundExplanationView::margin + SoundExplanationView::markerWidth,
                            where + " leaves the estimate marker its margin");
                if (index > 0) require(row.bounds.getY() >= rows[index - 1].bounds.getBottom(),
                                       where + " starts below the row before");
                marked += row.estimate ? 1U : 0U;
            }
            require(marked == estimates, "every estimate is marked");
            require(view.preferredHeight(width) == rows.back().bounds.getBottom() + SoundExplanationView::margin,
                    "the panel is as tall as its rows");
            require(view.preferredHeight(width) >= previousHeight, "a narrower panel wraps taller, never shorter");
            previousHeight = view.preferredHeight(width);
        }
        view.setSize(560, view.preferredHeight(560));
        const auto laidOut = view.rows();
        view.setSections(sections);
        require(view.rows().size() == laidOut.size() && view.getHeight() == view.preferredHeight(560),
                "the same statements again change nothing");
        if (std::string(name) == "LS3") snapshot(view, "why-this-sound-560.png");
    }
}

} // namespace

// The first start says which keys start an engine, with the user's own; the
// More menu holds the guide, the user's folder and About; the guide shipped
// reads without its Markdown marks.
void checkHelp() {
    using enginelab::ActionMap;
    using enginelab::ui::HelpText;
    ActionMap keys { ActionMap::DefaultsOnly {} };
    const auto lines = enginelab::ui::startHintLines(keys);
    require(lines.size() == 3 && lines[0].startsWith("Press A:") && lines[1].startsWith("Hold S "),
            "the first-start steps name the ignition and the starter");
    juce::String error;
    require(keys.fromJson(R"({ "ignition": "." })", error), "the full stop is free: " + error.toStdString());
    require(enginelab::ui::startHintLines(keys)[0].startsWith("Press .:"), "the steps follow a changed key");
    enginelab::ui::StartHint hint;
    hint.setLines(lines);
    hint.setSize(enginelab::ui::StartHint::width, enginelab::ui::StartHint::height);
    for (const auto& line : lines) {
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText(enginelab::ui::uiFont(14.0F), line, 0.0F, 0.0F);
        require(glyphs.getBoundingBox(0, -1, true).getWidth() < enginelab::ui::StartHint::width - 52,
                "a first-start step fits its panel: " + line.toStdString());
    }
    snapshot(hint, "start-hint.png");
    const auto marker = juce::File::createTempFile("started");
    require(enginelab::ui::StartHint::needed(marker), "the steps show before a first start");
    enginelab::ui::StartHint::done(marker);
    require(!enginelab::ui::StartHint::needed(marker), "the steps show no more after one");
    (void)marker.deleteFile();

    const auto more = enginelab::ui::menuEntries(enginelab::ui::TopMenu::more, {});
    for (const auto* id : { "help.guide", "help.folder", "help.about" })
        require(std::any_of(more.begin(), more.end(), [id](const auto& entry) { return entry.id == id; }),
                std::string("the More menu has ") + id);

    const auto small = enginelab::ui::readableMarkdown(
        "# Title\n\nOne **bold\nword** and [a link](x.md).\n![picture](p.png)\n\n- first\n  goes on\n- `second` *slanted* 2 * 3\n");
    require(small.size() == 2 && small[0].style == HelpText::Style::title && small[0].text == "Title\n"
                && small[1].text.startsWith("One bold word and a link.")
                && small[1].text.contains("- first goes on\n- second slanted 2 * 3") && !small[1].text.contains("picture"),
            "a Markdown page reads as plain text");
    const auto root = juce::File(ENGINELAB_CATALOG_ROOT);
    const auto page = enginelab::ui::readableMarkdown(root.getChildFile("docs/user-guide.md").loadFileAsString());
    require(page.size() > 20, "the user guide has its sections");
    for (const auto& part : page)
        require(!part.text.contains("**") && !part.text.contains("](") && !part.text.contains("![" ),
                "the user guide shows no Markdown mark: " + part.text.substring(0, 80).toStdString());
    enginelab::HelpWindow window;
    window.setVisible(false);
    window.fill("User guide", page);
    require(window.text().contains("Start an engine") && window.text().length() > 10'000,
            "the guide's window holds the whole guide");
    snapshot(*window.getContentComponent(), "user-guide.png");
}

int main() {
    juce::ScopedJuceInitialiser_GUI initialiseGui;
    enginelab::ui::LookAndFeel lookAndFeel;
    juce::LookAndFeel::setDefaultLookAndFeel(&lookAndFeel);
    checkTheme();
    checkSectionHeadings();
    checkScreenFit();
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(!catalog.entries.empty(), "catalog loads");
    checkActionMap();
    checkKeymapUnchanged();
    checkMenusCoverCommands();
    checkMainLayouts();
    checkHelp();
    checkListeningRoomSettings();
    checkTopBar();
    checkTelemetry(catalog);
    checkLayoutSummary(catalog);
    checkReadouts(catalog);
    checkHeldTorque(catalog);
    checkEnginePlate(catalog);
    checkOffByDefaultWindow();
    checkAccuracySheet(catalog);
    checkWhySound(catalog);
    checkDataLogViewer();
    std::cout << "App layout: theme, key map, top bar, telemetry, readouts, the datalog viewer and every window PASS\n";
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    return 0;
}
