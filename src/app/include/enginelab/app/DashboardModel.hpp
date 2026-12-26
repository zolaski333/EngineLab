#pragma once

#include <enginelab/app/UnitFormat.hpp>
#include <enginelab/audio/OfflineAudioExporter.hpp>
#include <enginelab/audio/RealtimeEngineAudio.hpp>
#include <enginelab/diagnostics/EngineDiagnostics.hpp>
#include <enginelab/foundation/EngineTypes.hpp>
#include <enginelab/render/RenderSnapshot.hpp>
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace enginelab {

/** The last ten seconds of engine state, sampled at the UI rate. */
class TelemetryRing final {
public:
    static constexpr std::size_t capacity = 300;
    void push(const EngineState& state) noexcept;
    void clear() noexcept { write_ = 0; count_ = 0; }
    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    /** Index 0 is the oldest retained sample. */
    [[nodiscard]] const EngineState& at(std::size_t index) const noexcept;

private:
    std::array<EngineState, capacity> samples_ {};
    std::size_t write_ { 0 };
    std::size_t count_ { 0 };
};

/** User-chosen name, colour and visibility of a saved dyno run. */
struct DynoCurvePresentation final {
    juce::String name;
    std::uint32_t colour { 0xffffffffU };
    bool visible { true };
};

/** Health counters of the real-time chain, read once per UI frame. */
struct RuntimeHealth final {
    bool available { false };
    double realtimeFactor { 1.0 };
    double timeScale { 1.0 };
    bool paused { false };
    std::uint64_t droppedFirings {};
    std::uint64_t droppedPressureSamples {};
    std::uint64_t droppedExhaustAcousticSamples {};
    std::uint64_t droppedDynoCycles {};
    std::uint64_t timingOverruns {};
    bool loadProtectionActive { false };
    std::uint64_t loadProtectionActivations {};
    std::size_t physicsCpuSets {};
    std::size_t logicalProcessors {};
    bool physicsThrottlingOptOut { false };
    bool audioAvailable { false };
    double audioDeviceSampleRate {};
    double audioSynthesisSampleRate {};
    double audioCallbackLoad {};
    std::uint64_t droppedReactionEvents {};
    std::uint64_t reactionPressureLimitedSamples {};
    std::uint64_t lateAudioEvents {};
    std::uint64_t droppedPendingAudioEvents {};
    float minimumLevelGain { 1.0F };
    std::uint64_t levelLimitedSamples {};
    std::uint64_t saturationProcessedSamples {};
    std::uint64_t softLimitedSamples {};
    std::uint64_t hardClampedSamples {};
    float maximumPostLimiterMagnitude { 0.0F };
};

/** What the audio panel shows: the mix and which of its controls apply. */
struct AudioView final {
    OfflineAudioMix mix;
    int exhaustPresetIndex { 0 };
    bool physicalExhaustTopology { false };
    bool physicalIntakeTopology { false };
    bool structuralRadiationActive { false };
    bool forcedInductionAcousticsActive { false };
    bool impulseResponseAvailable { false };
    bool impulseResponseLoadError { false };
    juce::String impulseResponseStatus;
};

/** Everything the panels of the main window draw. The main component owns it
    and refreshes it once per UI frame; panels only read it. */
struct DashboardModel final {
    explicit DashboardModel(const EngineConfig& engineConfig) : config(engineConfig) {}

    const EngineConfig& config;
    EngineState state;
    RenderSnapshot renderSnapshot;
    TelemetryRing telemetry;
    DynoRun currentRun;
    std::vector<DynoRun> archivedRuns;
    std::unordered_map<std::uint64_t, DynoCurvePresentation> presentations;
    int selectedRun { -1 };
    std::vector<Diagnostic> diagnostics;
    RuntimeHealth health;
    AudioView audio;
    /** The viewer's display units; every panel formats through it. */
    ui::UnitFormat units;
    /** Where the tachometer's red zone starts (`displayRedlineRpm`): it
        follows the ECU's rev limit once that has been moved. */
    double redlineRpm { 0.0 };
    bool dynoRunning { false };
    bool scriptLive { false };
    std::uint64_t scriptRevision {};
    std::uint64_t voicingReloadCount {};

    [[nodiscard]] const DynoCurvePresentation* presentationFor(std::uint64_t runId) const;
    [[nodiscard]] const DynoRun* selectedArchivedRun() const;
};

namespace ui {
[[nodiscard]] const char* runningStateName(RunningState) noexcept;
[[nodiscard]] const char* layoutName(EngineLayout) noexcept;
/** The telemetry's layout row: "V  ·  8 cyl", or a rotary's rotors. */
[[nodiscard]] juce::String layoutSummary(const EngineConfig&);
/** "Carburettors" when every intake path has one, else the injectors:
 *  "Port  ·  4 injectors". */
[[nodiscard]] juce::String fuelSystemSummary(const EngineConfig&);
/** R, N, the gear's number, or D on a CVT. */
[[nodiscard]] juce::String gearName(int gear, bool continuouslyVariable = false);
[[nodiscard]] const char* dynoModeToken(DynoMode) noexcept;
[[nodiscard]] const char* dynoStatusToken(DynoRunStatus) noexcept;
[[nodiscard]] const char* dynoStatusLabel(DynoRunStatus) noexcept;
[[nodiscard]] const char* dynoStopReasonToken(DynoStopReason) noexcept;

/** "Inline-4 · 1 998 cm³ · 86 × 86 mm · turbo" */
[[nodiscard]] juce::String engineSpecLine(const EngineConfig&);
/** Integer with a thin space every three digits ("10 000"). */
[[nodiscard]] juce::String groupedInteger(double value);

/** The dyno holding a speed, in words: the torque there and what the ECU
 *  edits made since did to it. Empty when it holds none. */
struct HeldTorqueText final {
    /** "4 000 rpm held · 187.4 N·m · last edit +2.1 · all edits +3.4" */
    juce::String line;
    /** "+2.1 N·m", or empty while the edit is measured. */
    juce::String lastGain;
    /** The last edit's: 1 gained, -1 lost, 0 neither or not known. */
    int direction { 0 };
};
[[nodiscard]] HeldTorqueText heldTorqueText(const EngineState&, const UnitFormat&);
/** Whether the run going takes ECU edits: a held speed does, a sweep does not,
    whatever mode has been asked for the next one since. */
[[nodiscard]] bool dynoTakesEdits(const EngineState&, bool holdRequested) noexcept;
} // namespace ui

} // namespace enginelab
