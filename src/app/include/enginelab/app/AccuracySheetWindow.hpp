#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <optional>
#include <vector>

namespace enginelab {

/** One figure of one engine on the accuracy sheet: power or torque. */
struct AccuracyFigure final {
    /** The maker's rated figure and its speed; empty when no source gives one. */
    std::optional<double> maker {};
    double makerRpm { 0.0 };
    /** The simulated peak over the sweep's 500 rpm grid, and its grid speed. */
    double simulatedPeak { 0.0 };
    double simulatedPeakRpm { 0.0 };
    /** The simulated figure held at the maker's own speed. */
    std::optional<double> atMakerRpm {};
    /** PASS when that speed was held, UNSETTLED when it was not. */
    juce::String hold {};
    /** As the file says it ("no maker figure" without one). */
    juce::String source {};
    /** An accepted exception or why there is no maker figure; may be empty. */
    juce::String note {};
};

struct AccuracyEngine final {
    juce::String name {};
    AccuracyFigure power {};
    AccuracyFigure torque {};
};

/** assets/accuracy-sheet.csv, written by scripts/accuracy-sheet.ps1 from
    deterministic dyno sweeps: the app reads it and never runs one. */
struct AccuracySheet final {
    std::vector<AccuracyEngine> engines {};
    /** The file's comment lines: what generated it, from which physics. */
    juce::StringArray provenance {};
    /** Empty when the file read whole. */
    juce::String error {};
};

/** The fields of one CSV line, with double-quoted fields and "" escapes. */
[[nodiscard]] juce::StringArray splitCsvLine(const juce::String& line);
[[nodiscard]] AccuracySheet parseAccuracySheet(const juce::String& text);
[[nodiscard]] AccuracySheet loadAccuracySheet(const juce::File& file);
/** The sheet's place beside the catalogue: <root>/assets/accuracy-sheet.csv. */
[[nodiscard]] juce::File accuracySheetFile(const juce::File& catalogRoot);

/** (simulated - maker) / maker in percent; empty without a maker figure. */
[[nodiscard]] std::optional<double> gapPercent(std::optional<double> simulated, std::optional<double> maker);
/** "-4.2 %", or "no maker figure". */
[[nodiscard]] juce::String describeGap(std::optional<double> gap);

/**
 * Test > Accuracy sheet...: how close each catalogue engine is to its maker's
 * figures. Read-only; the running engine is marked and scrolled to.
 */
class AccuracySheetWindow final : public juce::DocumentWindow {
public:
    AccuracySheetWindow(AccuracySheet sheet, juce::String runningEngine);
    ~AccuracySheetWindow() override;

    void closeButtonPressed() override;
    void setRunningEngine(const juce::String& name);
    /** The table (tests read its height and snapshot it). */
    [[nodiscard]] juce::Component& table() noexcept;

private:
    class Table;
    class Content;
    Content* content_ {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AccuracySheetWindow)
};

} // namespace enginelab
