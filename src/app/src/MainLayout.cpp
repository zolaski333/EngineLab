#include <enginelab/app/MainLayout.hpp>

#include <enginelab/app/ControlPanel.hpp>
#include <enginelab/app/ReadoutStrip.hpp>
#include <enginelab/app/SidePanel.hpp>
#include <enginelab/app/StatusBar.hpp>
#include <enginelab/app/Theme.hpp>
#include <enginelab/app/TopBar.hpp>

#include <algorithm>
#include <cmath>
#include <memory>

namespace enginelab::ui {
namespace {
constexpr const char* layoutNames[] { "engine", "engine_and_ecu", "ecu" };
}

juce::File LayoutSettings::settingsFile() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("EngineLab").getChildFile("layout.json");
}

juce::String LayoutSettings::toJson() const {
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty("layout", layoutNames[static_cast<std::size_t>(layout)]);
    object->setProperty("ecu_share", ecuShare);
    return juce::JSON::toString(juce::var(object.release()));
}

LayoutSettings LayoutSettings::fromJson(const juce::String& json) {
    LayoutSettings settings;
    const auto parsed = juce::JSON::parse(json);
    const auto* object = parsed.getDynamicObject();
    if (object == nullptr) return settings;
    const auto name = object->getProperty("layout").toString();
    for (const auto layout : { MainLayout::engine, MainLayout::engineAndEcu, MainLayout::ecu })
        if (name == layoutNames[static_cast<std::size_t>(layout)]) settings.layout = layout;
    if (const auto& share = object->getProperty("ecu_share"); share.isDouble() || share.isInt()) {
        const auto value = static_cast<double>(share);
        if (std::isfinite(value)) settings.ecuShare = std::clamp(value, 0.0, 1.0);
    }
    return settings;
}

void LayoutSettings::load() {
    const auto target = settingsFile();
    *this = target.existsAsFile() ? fromJson(target.loadFileAsString()) : LayoutSettings {};
}

void LayoutSettings::save() const {
    const auto target = settingsFile();
    (void)target.getParentDirectory().createDirectory();
    (void)target.replaceWithText(toJson());
}

MainAreas mainAreas(juce::Rectangle<int> window, MainLayout layout, double ecuShare) {
    MainAreas areas;
    auto area = window;
    areas.topBar = area.removeFromTop(TopBar::height);
    areas.status = area.removeFromBottom(StatusBar::height);
    areas.controls = area.removeFromLeft(ControlPanel::width);
    areas.side = area.removeFromRight(SidePanel::width);
    areas.readouts = area.removeFromBottom(ReadoutStrip::height);
    if (layout == MainLayout::ecu) {
        areas.ecu = area;
    } else if (layout == MainLayout::engine) {
        areas.viewport = area;
    } else {
        const auto shared = std::max(0, area.getHeight() - layoutDividerHeight);
        const auto most = std::max(std::min(minimumDockedEcuHeight, shared), shared - minimumSharedViewHeight);
        const auto height = std::clamp(juce::roundToInt(std::clamp(ecuShare, 0.0, 1.0) * shared),
                                       std::min(minimumDockedEcuHeight, most), most);
        areas.ecu = area.removeFromBottom(height);
        areas.divider = area.removeFromBottom(layoutDividerHeight);
        areas.viewport = area;
    }
    return areas;
}

double ecuShareAt(juce::Rectangle<int> window, int y) {
    const auto area = mainAreas(window, MainLayout::engine, 0.0).viewport;
    const auto shared = std::max(1, area.getHeight() - layoutDividerHeight);
    const auto share = static_cast<double>(area.getBottom() - layoutDividerHeight - y) / shared;
    // As drawn: a drag past an end does not have to come all the way back.
    return static_cast<double>(mainAreas(window, MainLayout::engineAndEcu, share).ecu.getHeight()) / shared;
}

LayoutDivider::LayoutDivider() {
    setOpaque(true);
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
}

void LayoutDivider::paint(juce::Graphics& g) {
    g.fillAll(isMouseOverOrDragging() ? colours::lineHover : colours::line);
    g.setColour(colours::label);
    g.fillRoundedRectangle(getLocalBounds().toFloat().withSizeKeepingCentre(36.0F, 2.0F), 1.0F);
}

void LayoutDivider::mouseDown(const juce::MouseEvent& event) { grabbedAt_ = event.y; }

void LayoutDivider::mouseDrag(const juce::MouseEvent& event) {
    if (onDrag && getParentComponent() != nullptr)
        onDrag(event.getEventRelativeTo(getParentComponent()).y - grabbedAt_);
}

void LayoutDivider::mouseUp(const juce::MouseEvent& event) {
    if (event.mouseWasDraggedSinceMouseDown() && onDone) onDone();
    repaint();
}

void LayoutDivider::mouseDoubleClick(const juce::MouseEvent&) {
    if (onReset) onReset();
}

} // namespace enginelab::ui
