#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace enginelab {

/**
 * More > Features off by default...: every feature a new engine has off
 * (enginelab::offByDefaultFeatures), with what it does, where it is turned on
 * and what it is known to cost. Read-only.
 */
class OffByDefaultWindow final : public juce::DocumentWindow {
public:
    /** Where one feature's block sits in the table, for the layout test. */
    struct Row final {
        juce::String name;
        juce::Rectangle<int> bounds;
        /** The height its wrapped text needs at the table's width. */
        int textHeight {};
    };

    static constexpr int minimumWidth = 720;

    OffByDefaultWindow();
    ~OffByDefaultWindow() override;

    void closeButtonPressed() override;
    /** The scrolled table (tests read its height and snapshot it). */
    [[nodiscard]] juce::Component& table() noexcept;
    /** Every feature's block at the table's current width, in order. */
    [[nodiscard]] std::vector<Row> rows() const;

private:
    class Table;
    class Content;
    Content* content_ {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OffByDefaultWindow)
};

} // namespace enginelab
