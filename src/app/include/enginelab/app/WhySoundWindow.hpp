#pragma once

#include <enginelab/diagnostics/SoundExplanation.hpp>
#include <enginelab/foundation/EngineTypes.hpp>

#include <juce_gui_extra/juce_gui_extra.h>

#include <cstddef>
#include <vector>

namespace enginelab {
namespace ui {

/**
 * The explanation laid out (explainSound()): an intro line, then each
 * section's heading and its statements, wrapped to the width, one under the
 * other. An estimate is drawn with a marker in the margin.
 */
class SoundExplanationView final : public juce::Component {
public:
    struct Row final {
        enum class Kind { intro, heading, line };
        Kind kind { Kind::line };
        juce::Rectangle<int> bounds;
        bool estimate { false };
        juce::String text;
    };

    static constexpr int margin = 16;
    static constexpr int markerWidth = 10;

    /** Replaces the statements; repaints only when one changed. */
    void setSections(const std::vector<SoundExplanationSection>& sections);
    /** The rows laid out at `width`. */
    [[nodiscard]] std::vector<Row> layoutFor(int width) const;
    /** The height every row needs at `width`. */
    [[nodiscard]] int preferredHeight(int width) const;
    [[nodiscard]] const std::vector<Row>& rows() const noexcept { return rows_; }
    [[nodiscard]] std::size_t sectionCount() const noexcept { return sections_.size(); }

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    std::vector<SoundExplanationSection> sections_;
    std::vector<Row> rows_;
};

} // namespace ui

/**
 * Listen > Why this sound: what shapes the running engine's sound, in plain
 * words, from its geometry and the telemetry the simulation publishes
 * (SoundExplanation.hpp). Read-only. It reads on the message thread at the
 * UI rate, and only while shown: the geometry at most once a second, the
 * text at most four times.
 */
class WhySoundWindow final : public juce::DocumentWindow {
public:
    WhySoundWindow();
    ~WhySoundWindow() override;

    void closeButtonPressed() override;
    /** Called every UI frame while shown; it decides itself when to read. */
    void refresh(const EngineConfig& config, const EngineState& state);
    /** Reads now, whatever the time since the last reading. */
    void refreshNow(const EngineConfig& config, const EngineState& state);

    [[nodiscard]] ui::SoundExplanationView& view() noexcept;
    /** The content (tests lay it out). */
    [[nodiscard]] juce::Component* content() const noexcept;

    static constexpr double geometryIntervalMs = 1'000.0;
    static constexpr double textIntervalMs = 250.0;

private:
    class Content;
    Content* content_ {};
    SoundGeometry geometry_;
    double geometryReadAtMs_ { -1.0e12 };
    double textReadAtMs_ { -1.0e12 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WhySoundWindow)
};

} // namespace enginelab
