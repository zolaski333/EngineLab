#pragma once

#include <juce_core/juce_core.h>

namespace enginelab {

/**
 * What happened on this computer, in a file of the user's: the version, the
 * machine, the engine loaded and the errors shown (audit LOG-04). Nothing is
 * ever sent. Message thread only: it writes to disk, so neither the audio
 * callback nor the physics loop may call it. The physics thread leaves its
 * failure in EngineRuntime::failure() for the message thread to log.
 */
class AppLog final {
public:
    /** Opens `<folder>/enginelab.log`, after setting aside one over
        `maximumBytes` (`enginelab.1.log`, then `.2`; older ones go). */
    explicit AppLog(juce::File folder);

    void write(const juce::String& line);
    [[nodiscard]] const juce::File& folder() const noexcept { return folder_; }
    [[nodiscard]] juce::File file() const { return folder_.getChildFile("enginelab.log"); }

    /** The incident report written since the log was last opened, or none. */
    [[nodiscard]] const juce::File& newIncident() const noexcept { return newIncident_; }

    static constexpr juce::int64 maximumBytes = 256 * 1024;
    static constexpr int keptIncidents = 10;

    /** `text` with the user's own folder written "~": a log is made to be
        attached to an issue. */
    [[nodiscard]] static juce::String withoutHome(const juce::String& text);

private:
    void rotate() const;

    juce::File folder_;
    juce::File newIncident_;
};

/**
 * Writes `<folder>/incident-<date>.txt` when the program ends on an error it
 * did not catch: what it was, the version, the engine and the calls that led
 * there, as offsets in the executable. Windows only. Prepared at
 * installation: at the time of the error it allocates nothing.
 */
void installIncidentReport(const juce::File& folder, const juce::String& version);
/** The engine the next report names. */
void setIncidentEngine(const juce::String& name) noexcept;

} // namespace enginelab
