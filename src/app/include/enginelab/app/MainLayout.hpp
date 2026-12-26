#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

/** Where the main window's panels go: the engine view alone, over the docked
    ECU tuner, or the tuner in its place. Pure geometry and its saved
    settings; the main component owns the panels. */
namespace enginelab::ui {

enum class MainLayout { engine, engineAndEcu, ecu };

/** The layout as the user left it, in layout.json beside units.json. The
    engine alone by default, as before the tuner could be docked. */
struct LayoutSettings final {
    MainLayout layout { MainLayout::engine };
    /** The tuner's share of the height it splits with the engine view. */
    double ecuShare { defaultEcuShare };

    static constexpr double defaultEcuShare = 0.5;

    [[nodiscard]] static juce::File settingsFile();
    [[nodiscard]] juce::String toJson() const;
    /** Unknown or invalid values keep their defaults. */
    [[nodiscard]] static LayoutSettings fromJson(const juce::String& json);
    void load();
    void save() const;

    bool operator==(const LayoutSettings&) const = default;
};

struct MainAreas final {
    juce::Rectangle<int> topBar;
    juce::Rectangle<int> status;
    juce::Rectangle<int> controls;
    juce::Rectangle<int> side;
    juce::Rectangle<int> readouts;
    /** Empty where the layout shows none. */
    juce::Rectangle<int> viewport;
    juce::Rectangle<int> divider;
    juce::Rectangle<int> ecu;
};

/** The docked tuner's smallest height (ten load rows under its narrow
    header) and the engine view's above it: both fit the 1,280 x 720 window. */
inline constexpr int minimumDockedEcuHeight = 308;
inline constexpr int minimumSharedViewHeight = 200;
inline constexpr int layoutDividerHeight = 6;

[[nodiscard]] MainAreas mainAreas(juce::Rectangle<int> window, MainLayout layout, double ecuShare);
/** The share that puts the divider's top at `y` (within what mainAreas allows). */
[[nodiscard]] double ecuShareAt(juce::Rectangle<int> window, int y);

/** The bar between the engine view and the tuner: dragged to share the
    height, double-clicked to share it evenly. */
class LayoutDivider final : public juce::Component {
public:
    LayoutDivider();
    /** The divider's new top, in its parent's coordinates. */
    std::function<void(int y)> onDrag;
    std::function<void()> onReset;
    /** The drag is over. */
    std::function<void()> onDone;
    void paint(juce::Graphics&) override;
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;

private:
    int grabbedAt_ { 0 };
};

} // namespace enginelab::ui
