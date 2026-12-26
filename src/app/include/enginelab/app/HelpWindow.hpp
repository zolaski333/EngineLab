#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace enginelab {

class ActionMap;

namespace ui {

/** The three steps that start an engine, with the user's own keys. */
[[nodiscard]] juce::StringArray startHintLines(const ActionMap& keys);

/**
 * Shown on the engine view until an engine has once been started on this
 * computer (INT-03): a first launch otherwise says nothing of the ignition
 * and the starter. It takes no mouse click, so the view stays usable.
 */
class StartHint final : public juce::Component {
public:
    static constexpr int width = 380;
    static constexpr int height = 116;

    StartHint();
    void setLines(juce::StringArray lines);
    void paint(juce::Graphics&) override;

    /** Whether an engine has been started here before. */
    [[nodiscard]] static bool needed(const juce::File& marker);
    /** Says one has: the hint is not shown again. */
    static void done(const juce::File& marker);

private:
    juce::StringArray lines_;
};

/** One stretch of a help page in one style. */
struct HelpText final {
    enum class Style { title, heading, body };
    Style style { Style::body };
    juce::String text;
};

/** A Markdown page as plain text to read in a window: headings apart, no
    pictures, links as their words, no marks left. */
[[nodiscard]] std::vector<HelpText> readableMarkdown(const juce::String& markdown);

} // namespace ui

/** The "more" menu's user guide and About: a page of text to read, select and
    copy. */
class HelpWindow final : public juce::DocumentWindow {
public:
    HelpWindow();
    void closeButtonPressed() override;
    /** `copied`: what the Copy button copies; empty hides the button. */
    void show(const juce::String& title, const std::vector<ui::HelpText>& page, const juce::String& copied = {});
    /** The page without showing the window (tests). */
    void fill(const juce::String& title, const std::vector<ui::HelpText>& page, const juce::String& copied = {});
    [[nodiscard]] juce::String text() const;

private:
    class Content;
    Content* content_ {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HelpWindow)
};

} // namespace enginelab
