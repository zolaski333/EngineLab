#pragma once

#include <JuceHeader.h>

#include <optional>

namespace enginelab::ui {

/**
 * `--startup-report <file>`: the program starts as usual on the catalogue's
 * first engine, writes what it found and quits. The start-up tests
 * (EngineLab.StartFolders, EngineLab.SessionRecovery) run it; the other
 * options only count with it, and keep the test out of the user's own files.
 */
struct StartupOptions final {
    juce::File report;
    /** `--recovery-folder`: where the copies of unsaved edits are; without
        it a reported start neither reads nor writes any. */
    std::optional<juce::File> recoveryFolder {};
    /** `--recovery-seconds`: the time between two copies. */
    double recoverySeconds { 1.0 };
    /** `--probe-edit`: edits the engine, presses Return on it, writes the
        report and keeps running, for the test to kill. */
    bool probeEdit { false };
    /** `--recover yes|no`: the answer to the offer to restore. */
    bool recover { false };
    /** `--log-folder`: the log and the incident reports; none without it. */
    std::optional<juce::File> logFolder {};
    /** `--probe-crash access|exception|abort|runtime`: fails that way once
        the report is written. */
    juce::String probeCrash {};
    /** `--probe-view card|multisampled|all|driver`: runs three seconds with
        those render targets refused, or as without a graphics driver, then
        reports the renderer. */
    juce::String probeView {};
};

/** Ends the program as a defect of that kind would. */
void crashForTest(const juce::String& kind);

[[nodiscard]] std::optional<StartupOptions> parseStartupOptions(const juce::StringArray& arguments);

} // namespace enginelab::ui
