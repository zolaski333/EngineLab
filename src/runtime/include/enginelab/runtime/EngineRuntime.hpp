#pragma once
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FiringEvent.hpp>
#include <enginelab/events/CylinderPressureSample.hpp>
#include <enginelab/events/ExhaustAcousticSample.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/foundation/SizedArray.hpp>
#include <enginelab/foundation/SpscQueue.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/simulation/DynoAbsorberController.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>
#include <enginelab/runtime/CruiseControl.hpp>
#include <enginelab/runtime/DriverCommandArbiter.hpp>
#include <enginelab/runtime/DrivelineModel.hpp>
#include <enginelab/runtime/DynoEstimator.hpp>
#include <enginelab/runtime/DynoQualityGate.hpp>
#include <enginelab/runtime/DynoRunArchive.hpp>
#include <enginelab/runtime/HoldTorqueComparison.hpp>
#include <enginelab/runtime/PassByRun.hpp>
#include <enginelab/runtime/RealtimeLoadGovernor.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace enginelab {
using FiringEventQueue = SpscQueue<FiringEvent, 2'048>;
// The runtime publishes at most 96 kHz of pressure telemetry. 8,191 usable
// slots retain more than 85 ms, covering the adaptive look-ahead plus a full
// 2,048-sample callback at every supported sample rate.
using CylinderPressureQueue = SpscQueue<CylinderPressureSample, 8'192>;
// The finite-volume coupling stream is sparse relative to pressure telemetry;
// 2,047 slots retain ample audio look-ahead without duplicating it 8,192 times.
using ExhaustAcousticQueue = SpscQueue<ExhaustAcousticSample, 2'048>;
enum class AudioExhaustPreset : int { street = 0, openHeaders = 1, turboMuffled = 2, longTube = 3, motorcycle = 4 };

/** Per-cylinder and per-path lanes a RealtimeAudioState holds until
 *  sizeFor() gives it the engine's: what every engine had before the lanes
 *  followed the engine (32 cylinders, 8 paths), so a test that fills one by
 *  hand still finds them. */
inline constexpr std::size_t defaultAudioCylinderLanes = 32;
inline constexpr std::size_t defaultAudioPathLanes = 8;

struct RealtimeAudioState final {
    /** Lanes for `cylinders` and `paths`, never fewer than the defaults.
     *  Allocates and resets every lane: before the audio and physics threads
     *  start (EngineRuntime's constructor). */
    void sizeFor(std::size_t cylinders, std::size_t paths) {
        const auto cylinderLanes = std::max(cylinders, defaultAudioCylinderLanes);
        const auto pathLanes = std::max(paths, defaultAudioPathLanes);
        cylinderPan.resize(cylinderLanes);
        exhaustPathOpenness.resize(pathLanes, 0.5F);
        exhaustPathReflectionSeconds.resize(pathLanes, 0.006F);
        exhaustPathGain.resize(pathLanes, 1.0F);
        exhaustPathMufflerExpansionRatio.resize(pathLanes);
        exhaustPathMufflerTraversalSeconds.resize(pathLanes);
        cylinderExhaustPathIndex.resize(cylinderLanes);
        cylinderId.resize(cylinderLanes);
        cylinderExhaustGain.resize(cylinderLanes, 1.0F);
        runnerDelaySeconds.resize(cylinderLanes);
        cylinderExhaustAreaM2.resize(cylinderLanes);
        exhaustPathOutletAreaM2.resize(pathLanes);
    }
    std::atomic<float> rpm { 0.0F };
    std::atomic<float> throttle { 0.0F };
    std::atomic<float> load { 0.0F };
    std::atomic<float> mechanicalStress { 0.0F };
    std::atomic<float> starter { 0.0F };
    std::atomic<float> timeScale { 1.0F };
    std::atomic<float> cylinderCount { 4.0F };
    std::atomic<float> redlineRpm { 7'200.0F };
    std::atomic<float> displacementLitres { 2.0F };
    std::atomic<float> cylinderDisplacementLitres { 0.5F };
    std::atomic<float> boreStrokeRatio { 1.0F };
    std::atomic<float> bankSeparation { 0.0F };
    AtomicArray<float> cylinderPan { defaultAudioCylinderLanes };
    std::atomic<float> exhaustOpenness { 0.5F };
    std::atomic<float> manifoldPressureKpa { 101.325F };
    std::atomic<float> exhaustPressureKpa { 101.325F };
    std::atomic<float> exhaustFlowGramsPerSecond { 0.0F };
    std::atomic<float> exhaustTemperatureC { 20.0F };
    std::atomic<float> exhaustReferenceSoundSpeedMps { 520.0F };
    std::atomic<float> boostPressureRatio { 1.0F };
    std::atomic<float> exhaustReflectionSeconds { 0.006F };
    std::atomic<float> ambientPressureKpa { 101.325F };
    std::atomic<float> ambientTemperatureC { 20.0F };
    std::atomic<std::uint64_t> producerTimeNanoseconds { 0 };
    std::atomic<std::uint32_t> exhaustPathCount { 1 };
    AtomicArray<float> exhaustPathOpenness { defaultAudioPathLanes, 0.5F };
    AtomicArray<float> exhaustPathReflectionSeconds { defaultAudioPathLanes, 0.006F };
    AtomicArray<float> exhaustPathGain { defaultAudioPathLanes, 1.0F };
    // Expansion-chamber silencer on each collector-to-outlet duct, published as
    // bare geometry: the expansion ratio (chamber area / duct area) and the
    // one-way traversal time. A zero on either means "no chamber", which the
    // audio element renders as an exact through-connection -- the correct model
    // for an open stack, and what every engine gets until it configures one.
    AtomicArray<float> exhaustPathMufflerExpansionRatio { defaultAudioPathLanes };
    AtomicArray<float> exhaustPathMufflerTraversalSeconds { defaultAudioPathLanes };
    AtomicArray<std::uint32_t> cylinderExhaustPathIndex { defaultAudioCylinderLanes };
    /** Stable IDs let a compiled acoustic graph map its port order back to the
     * configuration-order pressure telemetry without assuming either order. */
    AtomicArray<std::uint32_t> cylinderId { defaultAudioCylinderLanes };
    // Per-cylinder graph transmission. The pressure renderer applies it before
    // the runner waveguide; firing events carry the same metric in their own
    // payload, so neither source is multiplied again at the path output.
    AtomicArray<float> cylinderExhaustGain { defaultAudioCylinderLanes, 1.0F };
    std::atomic<float> volume { 1.0F };
    std::atomic<float> convolution { 0.45F };
    std::atomic<float> highFrequencyGain { 1.0F };
    std::atomic<float> lowFrequencyGain { 1.0F };
    std::atomic<float> lowFrequencyNoise { 0.35F };
    std::atomic<float> highFrequencyNoise { 0.35F };
    std::atomic<float> combustionGain { 1.0F };
    std::atomic<float> exhaustGain { 1.0F };
    std::atomic<float> intakeGain { 0.85F };
    std::atomic<float> mechanicalGain { 0.0F };
    std::atomic<float> stereoWidth { 1.0F };
    std::atomic<float> outletJetGain { 1.0F };
    std::atomic<float> saturationDrive { 0.0F };
    std::atomic<int> saturationPlacement {
        static_cast<int>(AudioSaturationPlacement::postShelf)
    };
    std::atomic<int> monitorMode {
        static_cast<int>(AudioMonitorMode::physicalReference)
    };
    // Microphone/preamp calibration for SI exhaust pressure. dBFS has no
    // intrinsic pressure unit; keeping the capture-chain headroom explicit
    // avoids disguising a fixed voicing gain as acoustics.
    // Derived from what the model actually radiates at the observer, not chosen
    // by ear. Must track AcousticMonitorCalibration::defaultFullScaleSplDb,
    // which documents the measurement it comes from; the constant is duplicated
    // rather than included because audio depends on runtime, not the reverse.
    // RealtimeRegressionTests asserts the two stay equal.
    std::atomic<float> acousticFullScaleSplDb { 140.0F };
    std::atomic<int> exhaustPreset { static_cast<int>(AudioExhaustPreset::street) };
    // Extended physical telemetry for the intake/forced-induction/mechanical and
    // waveguide audio layers (populated once at construction or per sim frame).
    std::atomic<float> intakeRunnerResonanceHz { 0.0F };
    std::atomic<float> intakeRunnerAmplitudeKpa { 0.0F };
    std::atomic<float> forcedInductionShaftRpm { 0.0F };
    std::atomic<float> wastegateOpening { 0.0F };
    /** EngineState::exhaustValveOpening: 1 without an active exhaust valve. */
    std::atomic<float> exhaustValveOpening { 1.0F };
    /** EngineState::vehicleSpeedMps: what moves the car past a trackside
     *  microphone (RealtimeEngineAudio::setPassByEnabled). */
    std::atomic<float> vehicleSpeedMps { 0.0F };
    /** A pass-by run's phase (PassByPhase, 0 none), the car's place along
     *  the lane and the sound's share (EngineState::passBy*). */
    std::atomic<int> passByPhase { 0 };
    std::atomic<float> passByPositionM { 0.0F };
    std::atomic<float> passBySoundGain { 1.0F };
    std::atomic<float> correctedAirFlowKgPerSecond { 0.0F };
    std::atomic<float> compressorPowerWatts { 0.0F };
    std::atomic<float> turbinePowerWatts { 0.0F };
    std::atomic<float> blowOffMassFlowKgPerSecond { 0.0F };
    /** EngineState::turbineInletTemperatureC and turbineOutletPressureKpa:
     *  the turbine's and the wastegate's jets in their own gas
     *  (ForcedInductionAcoustics::jetMediaFor). */
    std::atomic<float> turbineInletTemperatureC { 22.0F };
    std::atomic<float> turbineOutletPressureKpa { 101.325F };
    std::atomic<int> forcedInductionKind { 0 };  // 0 none, 1 turbocharger, 2 supercharger
    std::atomic<float> meanBoreMm { 84.0F };
    std::atomic<float> peakPistonAccelerationG { 0.0F };
    AtomicArray<float> runnerDelaySeconds { defaultAudioCylinderLanes };
    // Acoustic scattering uses cross-sectional admittance instead of assuming
    // that every primary and outlet has the same impedance.
    AtomicArray<float> cylinderExhaustAreaM2 { defaultAudioCylinderLanes };
    AtomicArray<float> exhaustPathOutletAreaM2 { defaultAudioPathLanes };
};
static_assert(std::atomic<float>::is_always_lock_free, "Realtime audio telemetry requires lock-free float atomics");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Realtime audio clock publication requires a lock-free 64-bit atomic");

/** Per-frame audio context that EngineState does not itself carry. */
struct AudioFramePublication final {
    bool paused { false };
    bool starterEngaged { false };
    /// Driveline clutch load; the published load is the max of this and EngineState::load.
    double drivelineLoad { 0.0 };
    double timeScale { 1.0 };
};

/**
 * Map one simulation frame onto the realtime audio telemetry.
 *
 * This is the only definition of the per-frame simulation-to-audio mapping.
 * EngineRuntime calls it from its simulation thread and the offline render
 * harness calls it with the frames it steps itself, so a regression run
 * exercises the mapping the application ships rather than a parallel copy.
 * Static, configuration-derived telemetry (geometry, pan, path areas, runner
 * delays) is published once by the EngineRuntime constructor instead.
 */
void publishAudioFrame(RealtimeAudioState& state, const EngineState& engineState,
                       const AudioFramePublication& context) noexcept;

/** Owns the fixed-rate simulation thread and the simulation-to-audio event queue. */
class EngineRuntime final {
public:
    explicit EngineRuntime(EngineConfig,
                           std::shared_ptr<calibration::CalibrationStore> calibrations = {},
                           EngineSimulatorOptions simulatorOptions = {},
                           std::shared_ptr<DynoRunArchive> dynoArchive = {});
    ~EngineRuntime();
    EngineRuntime(const EngineRuntime&) = delete;
    EngineRuntime& operator=(const EngineRuntime&) = delete;
    void start();
    void stop();
    void setIgnitionEnabled(bool value) noexcept { ignition_.store(value); }
    void setStarterEngaged(bool value) noexcept { starter_.store(value); }
    void setThrottle(double value) noexcept { throttle_.store(std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0.0); }
    void setLoad(double value) noexcept { load_.store(std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0.0); }
    void setClutchPressure(double value) noexcept { clutchPressure_.store(std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 1.0); }
    void setBrakePressure(double value) noexcept { brakePressure_.store(std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0.0); }
    /** The engine brake's switch: 0 off, up to its stage count (the engine
     * ignores it when none is fitted). */
    void setEngineBrakeStage(std::uint32_t stage) noexcept { engineBrakeStage_.store(stage, std::memory_order_relaxed); }
    [[nodiscard]] std::uint32_t engineBrakeStage() const noexcept { return engineBrakeStage_.load(std::memory_order_relaxed); }
    /** The active exhaust valve's switch: automatic, shut or open (the
     * engine ignores it when none is fitted). On the dyno too. */
    void setExhaustValveMode(ExhaustValveMode mode) noexcept { exhaustValveMode_.store(mode, std::memory_order_relaxed); }
    [[nodiscard]] ExhaustValveMode exhaustValveMode() const noexcept { return exhaustValveMode_.load(std::memory_order_relaxed); }
    /** The nitrous kit's arming switch and push button (nothing without a
     *  kit), and a refill of its bottle. On the dyno too. */
    void setNitrousArmed(bool armed) noexcept { nitrousArmed_.store(armed, std::memory_order_relaxed); }
    [[nodiscard]] bool nitrousArmed() const noexcept { return nitrousArmed_.load(std::memory_order_relaxed); }
    void setNitrousButton(bool held) noexcept { nitrousButton_.store(held, std::memory_order_relaxed); }
    void refillNitrousBottle() noexcept { nitrousRefills_.fetch_add(1, std::memory_order_relaxed); }
    void shiftUp() noexcept;
    void shiftDown() noexcept;
    /** Switches the gearbox between automatic and manual shifting. A gear
        change between two forward gears asked by the driver switches it to
        manual, as the paddles of a dual-clutch gearbox do. */
    void setAutomaticShifting(bool automatic) noexcept {
        automaticShiftingRequest_.store(automatic ? 1 : 0, std::memory_order_release);
    }
    /** Engages the cruise control at the current road speed, or cancels it. */
    void toggleCruise() noexcept { cruiseToggleRequests_.fetch_add(1, std::memory_order_release); }
    /** A pass-by run (PassByDriver): the ignition on, a scripted driver takes
     *  the pedals and the gears from the next frame, stops the car, stages it
     *  at the start and drives its program to the end (EngineState::passBy*).
     *  A new start restarts it. Not on the dyno. Any thread. */
    void startPassByRun(const PassByRunSettings& settings);
    /** The driver lets go: the pedals are the user's again. Any thread. */
    void stopPassByRun() noexcept { passByStopRequests_.fetch_add(1, std::memory_order_release); }
    /** Starts a new trip: distance and fuel count from zero again. */
    void resetTrip() noexcept { tripResetRequests_.fetch_add(1, std::memory_order_release); }
    void setGear(int gear) noexcept;
    void setDynoMode(DynoMode value) noexcept;
    [[nodiscard]] DynoMode dynoMode() const noexcept {
        return configuredDynoMode_.load(std::memory_order_relaxed);
    }
    void setDynoHoldEnabled(bool value) noexcept;
    /**
     * Continuous-ramp sweep, the bench a user recognises, instead of the
     * stepped one.
     *
     * The stepped sweep settles at a speed, averages a window, publishes, then
     * jumps 250 rpm. Every step is a setpoint edge the engine may fail to
     * follow, and it is not what a chassis dyno does. A ramp raises the target
     * continuously and -- this is the part that matters -- **only while the
     * engine has produced one complete, accepted rolling window. A rejected
     * observation freezes the target exactly; it never invents a reverse ramp.
     *
     * This is the product default. The stepped sweep stays available as the
     * explicit calibration instrument: EngineLab.CatalogReference measures its
     * manufacturer points in steady state and must not be moved onto a transient.
     */
    void setDynoRampEnabled(bool value) noexcept;
    [[nodiscard]] bool dynoRampEnabled() const noexcept {
        return dynoMode() == DynoMode::continuousRamp;
    }
    /** Ramp rate, rpm per second. ES2D uses 500; the useful range is narrow
     *  because a fast ramp biases filling and wall temperature, not just
     *  inertia. */
    void setDynoRampRpmPerSecond(double value) noexcept {
        if (dynoSessionActive_.load(std::memory_order_acquire)) return;
        dynoRampRpmPerSecond_.store(
            std::isfinite(value) ? std::clamp(value, 50.0, 2'000.0) : 500.0);
    }
    [[nodiscard]] double dynoRampRpmPerSecond() const noexcept {
        return dynoRampRpmPerSecond_.load();
    }
    void setDynoHoldRpm(double value) noexcept;
    void adjustDynoHoldRpm(double delta) noexcept;
    void setAudioVolume(double value) noexcept { audioState_.volume.store(static_cast<float>(std::clamp(value, 0.0, 2.0))); }
    void setAudioConvolution(double value) noexcept { audioState_.convolution.store(static_cast<float>(std::clamp(value, 0.0, 1.0))); }
    void setHighFrequencyGain(double value) noexcept { audioState_.highFrequencyGain.store(static_cast<float>(std::clamp(value, 0.2, 2.5))); }
    void setLowFrequencyGain(double value) noexcept { audioState_.lowFrequencyGain.store(static_cast<float>(std::clamp(value, 0.2, 2.5))); }
    void setLowFrequencyNoise(double value) noexcept { audioState_.lowFrequencyNoise.store(static_cast<float>(std::clamp(value, 0.0, 1.5))); }
    void setHighFrequencyNoise(double value) noexcept { audioState_.highFrequencyNoise.store(static_cast<float>(std::clamp(value, 0.0, 1.5))); }
    void setCombustionGain(double value) noexcept { audioState_.combustionGain.store(static_cast<float>(std::clamp(value, 0.0, 2.0))); }
    void setExhaustGain(double value) noexcept { audioState_.exhaustGain.store(static_cast<float>(std::clamp(value, 0.0, 2.0))); }
    void setIntakeGain(double value) noexcept { audioState_.intakeGain.store(static_cast<float>(std::clamp(value, 0.0, maximumIntakeGain))); }
    void setMechanicalGain(double value) noexcept { audioState_.mechanicalGain.store(static_cast<float>(std::clamp(value, 0.0, 2.0))); }
    void setStereoWidth(double value) noexcept { audioState_.stereoWidth.store(static_cast<float>(std::clamp(value, 0.0, 2.0))); }
    void setOutletJetGain(double value) noexcept { audioState_.outletJetGain.store(static_cast<float>(std::clamp(value, 0.0, 2.0))); }
    void setSaturationDrive(double value) noexcept { audioState_.saturationDrive.store(static_cast<float>(std::clamp(value, 0.0, 4.0))); }
    void setSaturationPlacement(AudioSaturationPlacement value) noexcept {
        audioState_.saturationPlacement.store(static_cast<int>(value), std::memory_order_relaxed);
    }
    /** Publish one coherent voicing snapshot through lock-free callback atoms. */
    void applyAudioVoicing(const AudioVoicingConfig&) noexcept;
    void setAcousticFullScaleSplDb(double value) noexcept {
        audioState_.acousticFullScaleSplDb.store(
            static_cast<float>(std::clamp(value, 100.0, 180.0)));
    }
    void setExhaustPreset(AudioExhaustPreset value) noexcept { audioState_.exhaustPreset.store(static_cast<int>(value), std::memory_order_relaxed); }
    [[nodiscard]] bool dynoHoldEnabled() const noexcept {
        return dynoMode() == DynoMode::hold;
    }
    [[nodiscard]] double dynoHoldRpm() const noexcept { return dynoHoldRpm_.load(); }
    void setAirFuelRatioTrim(double value) noexcept {
        if (!dynoSessionActive_.load(std::memory_order_acquire))
            ecu_.setAirFuelRatioTrim(value);
    }
    void setTargetAirFuelRatio(double value) noexcept {
        if (!dynoSessionActive_.load(std::memory_order_acquire))
            ecu_.setTargetAirFuelRatio(value);
    }
    void setIgnitionTrimDegrees(double value) noexcept {
        if (!dynoSessionActive_.load(std::memory_order_acquire))
            ecu_.setIgnitionTrimDegrees(value);
    }
    void setIgnitionAdvanceDegrees(double value) noexcept { setIgnitionTrimDegrees(value); }
    void setPaused(bool value) noexcept { paused_.store(value); }
    void setTimeScale(double value) noexcept { timeScale_.store(std::isfinite(value) ? std::clamp(value, 0.25, 4.0) : 1.0); }
    [[nodiscard]] bool paused() const noexcept { return paused_.load(); }
    [[nodiscard]] double timeScale() const noexcept { return timeScale_.load(); }
    void startDyno();
    void startDyno(DynoSessionConfig config);
    /** Requests an operator stop. Ramp/stepped runs are archived as cancelled;
     * a hold with a valid aggregate is a completed operator measurement. */
    void stopDyno();
    [[nodiscard]] bool dynoRunning() const noexcept {
        return dynoSessionActive_.load(std::memory_order_acquire);
    }
    [[nodiscard]] DynoRunStatus dynoRunStatus() const noexcept {
        return dynoRunStatus_.load(std::memory_order_acquire);
    }
    [[nodiscard]] DynoRun currentDynoRun() const;
    [[nodiscard]] std::vector<DynoRun> dynoHistory() const;
    void deleteDynoRun(std::uint64_t id);
    [[nodiscard]] EngineState snapshot() const;
    /** Why the simulation stopped by itself, or none while it runs. The
     * engine is then at rest and a dyno run is ended; only another runtime
     * starts it again. Any thread. */
    [[nodiscard]] std::optional<std::string> failure() const;
    /** The next step throws, as a defect of the simulation would (tests). */
    void failNextStepForTest() noexcept { failNextStep_.store(true, std::memory_order_relaxed); }
    /** Ask for the gas field at a crank angle over the cycle, or, with a
     * negative angle, the latest one. Any thread; the latest request wins, and
     * the simulator stops capturing a quarter of a second after the last one. */
    void requestGasField(double crankAngleDegrees) noexcept;
    /** Copies the latest captured field into `out` when it is newer than
     * `out.sequence`. Any thread. */
    bool latestGasField(GasFieldSnapshot& out) const;
    /** Ask for the pressure trace of one gas field element and sample over
     * the cycle (GasProbeTrace); a negative element stops it. Any thread; the
     * simulator stops recording a quarter of a second after the last request. */
    void requestGasProbe(std::int32_t element, std::uint8_t sample) noexcept;
    /** Copies the latest trace into `out` when it is newer. Any thread. */
    bool latestGasProbe(GasProbeTrace& out) const;
    [[nodiscard]] FiringEventQueue& audioEvents() noexcept { return eventQueue_; }
    [[nodiscard]] CylinderPressureQueue& cylinderPressureSamples() noexcept { return *pressureQueue_; }
    [[nodiscard]] ExhaustAcousticQueue& exhaustAcousticSamples() noexcept {
        return *exhaustAcousticQueue_;
    }
    [[nodiscard]] RealtimeAudioState& audioState() noexcept { return audioState_; }
    /** The configuration the engine runs, live exhaust and cylinder changes
     * included (as requested: a ramp may still be under way). Read it on the
     * thread that calls applyLiveExhaust(). */
    [[nodiscard]] const EngineConfig& engineConfig() const noexcept { return config_; }
    /** The engine saved under another name keeps running: dyno runs started
     * from now on carry the new name. Same thread as applyLiveExhaust(). */
    void renameEngine(std::string name);
    /** The exhaust graph as constructed: read it before start(). After a live
     * exhaust change the simulation thread owns it. */
    [[nodiscard]] const ExhaustGraph& exhaustGraph() const noexcept { return exhaust_; }
    /**
     * Resize or remesh the exhaust of the running engine without restarting
     * it: the exhaust of `edited` (its `exhaust`, `exhaustPaths`, `exhaustValve`
     * and `solver.exhaustOutletRefinementMm`; nothing else is read) replaces the running one at the next 240 Hz boundary, and
     * the new gas network takes over the gas and wall state of the old one.
     * `targetCellLengthM` remeshes it; absent keeps the current mesh.
     *
     * Returns false, changing nothing, when that exhaust is not the running
     * one resized: other components or connections, an invalid geometry. The
     * caller then restarts the engine instead. The heavy work (graph, layout,
     * allocation) runs here, on the caller's thread; one thread only, the
     * one that owns the runtime. A request not yet applied is replaced by the
     * next one.
     */
    [[nodiscard]] bool applyLiveExhaust(const EngineConfig& edited,
                                        std::optional<double> targetCellLengthM = {});
    /** Live exhaust changes the simulation thread has applied. */
    [[nodiscard]] std::uint64_t liveExhaustChangeCount() const noexcept {
        return liveExhaustChangesApplied_.load(std::memory_order_acquire);
    }
    /** Mesh of the exhaust gas network, as last requested. Caller's thread. */
    [[nodiscard]] double exhaustCellLengthM() const noexcept { return exhaustCellLengthM_; }
    /**
     * Resize the cylinders of the running engine: the bore, stroke, rod, deck
     * height and compression ratio of `edited`'s cylinders and the throws of
     * its crank journals (as resizeCylinders() and resizeConnectingRods()
     * write them; nothing else is read) reach the running engine at the next
     * 240 Hz boundary, each crank journal at its next gas-exchange TDC, or
     * gradually over `rampSeconds`
     * (EngineSimulator::beginCylinderResize).
     *
     * Returns false, changing nothing, when `edited` has other cylinders or
     * journals or an invalid geometry: cylinder count, layout and fuel need a
     * restart. Same thread rules as applyLiveExhaust().
     */
    [[nodiscard]] bool applyLiveCylinderResize(const EngineConfig& edited, double rampSeconds = 0.0);
    /** An edit of config.injection, config.forcedInduction, config.ignition,
     * config.exhaustAfterfire and the crankshafts' inertia only: the running
     * engine takes the new injectors, boost, turbine, limiter, afterfire and
     * flywheel between two frames. False, changing nothing, when the edit changes what
     * the engine was built around (EngineSimulator::settingsReplaceable):
     * that needs a restart. Same thread rules as applyLiveExhaust(). */
    [[nodiscard]] bool applyLiveSettings(const EngineConfig& edited);
    [[nodiscard]] std::uint64_t liveSettingsChangeCount() const noexcept {
        return liveSettingsChangesApplied_.load(std::memory_order_acquire);
    }
    /** An edit of the camshafts only (the engine's and every bank's): the
     * running engine's valves glide to the new durations, lifts and
     * centrelines over `rampSeconds` (EngineSimulator::beginCamshaftChange).
     * False, changing nothing, for other banks or a variable profile or
     * continuous control switched on or off: that needs a restart. Same
     * thread rules as applyLiveExhaust(). */
    [[nodiscard]] bool applyLiveCamshafts(const EngineConfig& edited, double rampSeconds = 0.0);
    [[nodiscard]] std::uint64_t liveCamshaftChangeCount() const noexcept {
        return liveCamshaftChangesApplied_.load(std::memory_order_acquire);
    }
    /** An edit of config.intake, config.intakePaths and the cylinders' own
     * runner sizes only: the running engine takes the resized runners,
     * plenums and throttles between two frames. False, changing nothing, when
     * the edit adds or removes parts (EngineSimulator::intakeReplaceable) or
     * does not compile: that needs a restart. Same thread rules as
     * applyLiveExhaust(). */
    [[nodiscard]] bool applyLiveIntake(const EngineConfig& edited);
    [[nodiscard]] std::uint64_t liveIntakeChangeCount() const noexcept {
        return liveIntakeChangesApplied_.load(std::memory_order_acquire);
    }
    /** Cylinder geometry changes the simulation thread has applied (a ramp
     * applies one per journal per cycle). */
    [[nodiscard]] std::uint64_t cylinderGeometryRevision() const noexcept {
        return cylinderGeometryRevision_.load(std::memory_order_acquire);
    }
    /** Publish a coherent live calibration without reconstructing the runtime.
     * The simulation thread consumes it at its next 240 Hz boundary. */
    void applyAudioPhysicsCalibration(
        const AudioPhysicsCalibration& calibration) noexcept;
    [[nodiscard]] std::size_t intakeWorkerCount() const noexcept {
        return simulator_.intakeWorkerCount();
    }
    /** The exhaust mesh construction compiled (EngineSimulator::exhaustLayout);
     * fixed at construction, so any thread may read it. */
    [[nodiscard]] const gasdynamics::ExhaustNetworkLayout& exhaustLayout() const noexcept {
        return simulator_.exhaustLayout();
    }
    [[nodiscard]] std::shared_ptr<calibration::CalibrationStore> calibrationStore() const noexcept {
        return ecu_.calibrationStore();
    }
    [[nodiscard]] std::uint64_t droppedEventCount() const noexcept { return droppedEvents_.load(); }
    [[nodiscard]] std::uint64_t droppedPressureSampleCount() const noexcept { return droppedPressureSamples_.load(); }
    [[nodiscard]] std::uint64_t droppedExhaustAcousticSampleCount() const noexcept {
        return droppedExhaustAcousticSamples_.load();
    }
    [[nodiscard]] std::uint64_t droppedBrakeCycleSampleCount() const noexcept {
        return droppedBrakeCycleSamples_.load();
    }
    [[nodiscard]] std::uint64_t timingOverrunCount() const noexcept { return timingOverruns_.load(); }
    [[nodiscard]] double maximumTimingLatenessSeconds() const noexcept {
        return maximumTimingLatenessSeconds_.load();
    }
    /**
     * Simulated seconds the physics thread delivers per wall second, averaged
     * over a 0.25 s window. 1.0 is healthy; below 1.0 the whole simulation is
     * in slow motion and the user sees it as late controls and, on the biggest
     * engines, as near-silence -- the cylinder-pressure telemetry is the
     * exhaust chain's only excitation and it is produced far slower than the
     * audio thread consumes it.
     *
     * It counts ITERATIONS, not simulated time, so a deliberate `timeScale`
     * or a pause does not read as a fault. It saturates at 1.0 while
     * `setRealtimeThrottleEnabled(true)`, which is the point for a user-facing
     * indicator; turn the throttle off and the same number reads as capacity.
     */
    [[nodiscard]] double realtimeFactor() const noexcept {
        return realtimeFactor_.load(std::memory_order_relaxed);
    }
    /** What the physics thread obtained from the OS (ThreadScheduling.hpp):
     *  the CPU sets it is held to, 0 when it is not restricted. */
    [[nodiscard]] std::size_t physicsThreadCpuSets() const noexcept {
        return physicsThreadCpuSets_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] bool physicsThreadThrottlingOptOut() const noexcept {
        return physicsThreadThrottlingOptOut_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] bool realtimeLoadProtectionActive() const noexcept {
        return realtimeLoadProtectionActive_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t realtimeLoadProtectionActivationCount() const noexcept {
        return realtimeLoadProtectionActivations_.load(std::memory_order_relaxed);
    }
    /**
     * The application enables the overload guard by default. Measurement
     * harnesses may disable it before start() when they need one fixed policy.
     */
    void setRealtimeLoadProtectionEnabled(bool enabled) noexcept {
        realtimeLoadProtectionEnabled_.store(enabled, std::memory_order_relaxed);
    }
    /**
     * Instrumentation only. The loop normally sleeps to a wall deadline after
     * each 1/240 s of simulated time, so the realtime factor it achieves
     * saturates at 1.0 and cannot show how much CAPACITY is left above realtime
     * -- an engine comfortably at 3x and one exactly at 1.0 both report 1.000.
     * Disabling the throttle makes the loop produce simulated time as fast as
     * the machine allows, so the same factor becomes the capacity headroom.
     *
     * Set before `start()`. Never enable this in the application: the audio
     * thread, the telemetry queues and the dyno controller are all paced by
     * that sleep.
     */
    void setRealtimeThrottleEnabled(bool enabled) noexcept {
        realtimeThrottleEnabled_.store(enabled, std::memory_order_relaxed);
    }
    /** Instrumentation escape hatch for harnesses that must wait for a slow
     * high-load setpoint to settle. The application keeps the 60 s default
     * proven by the complete user-dyno catalogue sweep. */
    void setDynoMaximumDurationSeconds(double seconds) noexcept {
        if (std::isfinite(seconds)
            && !dynoSessionActive_.load(std::memory_order_acquire))
            dynoMaximumDurationSeconds_.store(
                std::clamp(seconds, 30.0, 300.0),
                std::memory_order_relaxed);
    }
    /** Instruments only: the physics thread releases the starter, and presses
     * D as `startDyno()` would, on the first frame whose simulated time has
     * reached the given second. A harness polling the snapshot presses D at
     * a wall-clock moment, so load picked its start state; this one does not
     * depend on scheduling. A negative time cancels. Set before `start()`. */
    void scheduleStarterRelease(double simulationSeconds) noexcept {
        scheduledStarterReleaseSeconds_.store(
            std::isfinite(simulationSeconds) ? simulationSeconds : -1.0,
            std::memory_order_relaxed);
    }
    void scheduleDynoStart(double simulationSeconds) noexcept {
        scheduledDynoStartSeconds_.store(
            std::isfinite(simulationSeconds) ? simulationSeconds : -1.0,
            std::memory_order_relaxed);
    }
private:
    /** The physics thread: `simulate`, and what is left when it throws. */
    void run(std::stop_token stopToken) noexcept;
    void simulate(std::stop_token stopToken);
    void stopAfterFailure(const char* reason) noexcept;
    void beginDynoSession();
    /** A held speed takes the ECU's edits; a sweep keeps its tables. */
    void takeTunedCalibration();
    void finishDynoSession(DynoRunStatus status,
                           DynoStopReason reason);
    void updateDriveline(double dtSeconds, const EngineState& engineState,
                         double requestedLoad) noexcept;
    /** The driver's pedals as the UI set them last. */
    [[nodiscard]] DriverInputs driverInputs() const noexcept {
        return { throttle_.load(), clutchPressure_.load(std::memory_order_relaxed),
                 brakePressure_.load(std::memory_order_relaxed),
                 engineBrakeStage_.load(std::memory_order_relaxed) };
    }
    /** Static exhaust telemetry for the audio (paths, areas, delays, gains),
     * from the configuration and the graph compiled from it. */
    void publishExhaustTelemetry(const EngineConfig& config,
                                 const ExhaustGraph& graph) noexcept;
    /** Simulation thread: apply the pending live exhaust change, if any. */
    void consumeLiveExhaustChange() noexcept;
    /** Displacement, bore and stroke for the audio, and the engine inertia. */
    void publishCylinderTelemetry(const EngineConfig& config) noexcept;
    /** Simulation thread: start the pending cylinder resize, if any, and
     * refresh what depends on the geometry once the simulator changed it. */
    void consumeLiveCylinderResize() noexcept;
    void consumeLiveSettingsChange() noexcept;
    void consumeLiveIntakeChange() noexcept;
    void consumeLiveCamshaftChange() noexcept;
    struct LiveCamshaftChange final {
        EngineConfig config;
        double rampSeconds {};
    };
    struct LiveIntakeChange final {
        EngineConfig config;
        std::unique_ptr<EngineSimulator::LiveIntake> intake;
    };
    struct LiveSettingsChange final {
        EngineConfig config;
    };
    struct LiveCylinderResize final {
        EngineConfig config;
        double rampSeconds {};
    };
    struct LiveExhaustChange final {
        EngineConfig config;
        ExhaustGraph graph;
        std::unique_ptr<gasdynamics::PartitionedExhaustNetwork> network;
    };
    EngineConfig config_;
    SimpleEcuModel ecu_;
    SimplifiedGasolinePhysics physics_;
    FourStrokeEventGenerator eventGenerator_;
    ExhaustGraph exhaust_;
    EngineSimulator simulator_;
    DynoAbsorberController dynoAbsorber_;
    DynoAbsorberOutput dynoAbsorberOutput_;
    DynoEstimator dynoEstimator_;
    HoldTorqueComparison dynoTuning_;
    std::uint64_t dynoCalibrationRevision_ { 0 };
    DynoQualityGate dynoQualityGate_;
    DrivelineModel driveline_;
    DrivelineOutput drivelineOutput_;
    FiringEventQueue eventQueue_;
    // Large enough for adaptive audio look-ahead; heap storage keeps
    // EngineRuntime safe to instantiate in stack-based tools/tests.
    std::unique_ptr<CylinderPressureQueue> pressureQueue_;
    std::unique_ptr<ExhaustAcousticQueue> exhaustAcousticQueue_;
    RealtimeAudioState audioState_;
    mutable std::mutex snapshotMutex_;
    EngineState snapshot_;
    std::atomic<double> gasFieldRequestDegrees_ { -1.0 };
    std::atomic<std::uint64_t> gasFieldRequestSequence_ { 0 };
    // Simulation thread only.
    std::uint64_t gasFieldServedRequest_ { 0 };
    std::uint64_t gasFieldPublished_ { 0 };
    int gasFieldIdleFrames_ { 0 };
    mutable std::mutex gasFieldMutex_;
    GasFieldSnapshot gasFieldMailbox_;
    /** Element and sample packed as element * 256 + sample; -1: none. */
    std::atomic<std::int64_t> gasProbeRequest_ { -1 };
    std::atomic<std::uint64_t> gasProbeRequestSequence_ { 0 };
    // Simulation thread only.
    std::uint64_t gasProbeServedRequest_ { 0 };
    std::uint64_t gasProbePublished_ { 0 };
    int gasProbeIdleFrames_ { 0 };
    mutable std::mutex gasProbeMutex_;
    GasProbeTrace gasProbeMailbox_;
    std::atomic<bool> ignition_ { false };
    std::atomic<bool> starter_ { false };
    std::atomic<double> throttle_ { 0.0 };
    std::atomic<double> load_ { 0.08 };
    std::atomic<double> clutchPressure_ { 1.0 };
    std::atomic<double> brakePressure_ { 0.0 };
    std::atomic<std::uint32_t> engineBrakeStage_ { 0 };
    std::atomic<ExhaustValveMode> exhaustValveMode_ { ExhaustValveMode::automatic };
    std::atomic<bool> nitrousArmed_ { false };
    std::atomic<bool> nitrousButton_ { false };
    std::atomic<std::uint32_t> nitrousRefills_ { 0 };
    std::atomic<int> gear_ { -1 };
    std::atomic<std::uint64_t> gearCommandGeneration_ { 0 };
    std::atomic<std::uint64_t> cruiseToggleRequests_ { 0 };
    std::mutex passByMutex_;
    PassByRunSettings pendingPassBy_ {};
    std::atomic<std::uint64_t> passByStartRequests_ { 0 };
    std::atomic<std::uint64_t> passByStopRequests_ { 0 };
    // -1 nothing asked, else the automatic-shifting mode the UI asked for.
    std::atomic<int> automaticShiftingRequest_ { -1 };
    std::atomic<std::uint64_t> tripResetRequests_ { 0 };
    // Simulation thread only: this frame's driver inputs with the cruise
    // control merged in, and where the current trip started.
    CruiseControl cruise_;
    DriverInputs frameDriver_;
    // Simulation thread only: the pass-by run's driver, its requests served,
    // its key, and the automatic shifting it switched off for a held gear.
    PassByDriver passByDriver_;
    std::uint64_t passByStartsConsumed_ { 0 };
    std::uint64_t passByStopsConsumed_ { 0 };
    bool passByStarter_ { false };
    StarterCutout starterCutout_;
    std::optional<bool> passByRestoreAutomatic_;
    std::uint64_t cruiseTogglesConsumed_ { 0 };
    std::uint64_t tripResetsConsumed_ { 0 };
    double tripStartDistanceM_ { 0.0 };
    double tripStartFuelLitres_ { 0.0 };
    std::atomic<DynoMode> configuredDynoMode_ {
        DynoMode::continuousRamp };
    std::atomic<double> dynoHoldRpm_ { 2'500.0 };
    std::atomic<double> dynoRampRpmPerSecond_ { 500.0 };
    std::atomic<std::uint64_t> droppedEvents_ { 0 };
    std::atomic<std::uint64_t> droppedPressureSamples_ { 0 };
    std::atomic<std::uint64_t> droppedExhaustAcousticSamples_ { 0 };
    std::atomic<std::uint64_t> droppedBrakeCycleSamples_ { 0 };
    std::atomic<std::uint64_t> timingOverruns_ { 0 };
    std::atomic<double> maximumTimingLatenessSeconds_ { 0.0 };
    std::atomic<double> realtimeFactor_ { 1.0 };
    std::atomic<std::size_t> physicsThreadCpuSets_ { 0 };
    std::atomic<bool> physicsThreadThrottlingOptOut_ { false };
    std::atomic<double> dynoMaximumDurationSeconds_ { 60.0 };
    std::atomic<double> scheduledStarterReleaseSeconds_ { -1.0 };
    std::atomic<double> scheduledDynoStartSeconds_ { -1.0 };
    std::atomic<bool> paused_ { false };
    std::atomic<bool> realtimeThrottleEnabled_ { true };
    std::atomic<bool> realtimeLoadProtectionEnabled_ { true };
    std::atomic<bool> realtimeLoadProtectionActive_ { false };
    std::atomic<std::uint64_t> realtimeLoadProtectionActivations_ { 0 };
    std::atomic<double> timeScale_ { 1.0 };
    std::mutex liveExhaustMutex_;
    std::unique_ptr<LiveExhaustChange> pendingExhaustChange_;
    std::unique_ptr<LiveSettingsChange> pendingSettingsChange_;
    std::atomic<std::uint64_t> liveSettingsChangesRequested_ { 0 };
    std::uint64_t liveSettingsChangesConsumed_ { 0 };
    std::atomic<std::uint64_t> liveSettingsChangesApplied_ { 0 };
    std::unique_ptr<LiveCamshaftChange> pendingCamshaftChange_;
    std::atomic<std::uint64_t> liveCamshaftChangesRequested_ { 0 };
    std::uint64_t liveCamshaftChangesConsumed_ { 0 };
    std::atomic<std::uint64_t> liveCamshaftChangesApplied_ { 0 };
    std::unique_ptr<LiveIntakeChange> pendingIntakeChange_;
    std::atomic<std::uint64_t> liveIntakeChangesRequested_ { 0 };
    std::uint64_t liveIntakeChangesConsumed_ { 0 };
    std::atomic<std::uint64_t> liveIntakeChangesApplied_ { 0 };
    std::atomic<std::uint64_t> liveExhaustChangesRequested_ { 0 };
    std::atomic<std::uint64_t> liveExhaustChangesApplied_ { 0 };
    // Guarded by liveExhaustMutex_.
    std::unique_ptr<LiveCylinderResize> pendingCylinderResize_;
    std::atomic<std::uint64_t> liveCylinderResizesRequested_ { 0 };
    std::atomic<std::uint64_t> cylinderGeometryRevision_ { 0 };
    // Simulation thread only.
    std::uint64_t liveExhaustChangesConsumed_ { 0 };
    std::uint64_t liveCylinderResizesConsumed_ { 0 };
    std::uint64_t consumedCylinderGeometryRevision_ { 0 };
    /** effectiveRotatingInertiaKgM2() of the running geometry. */
    double engineInertiaKgM2_ { 0.0 };
    // Caller's thread only.
    double exhaustCellLengthM_ { 0.0 };
    mutable std::mutex audioPhysicsCalibrationMutex_;
    AudioPhysicsCalibration pendingAudioPhysicsCalibration_ {};
    std::atomic<std::uint64_t> audioPhysicsCalibrationRevision_ { 0 };
    // UI writes only the desired state. The simulation thread owns all mutable
    // session fields below and reconciles this mailbox once per tick.
    std::atomic<bool> dynoRequestedRunning_ { false };
    std::atomic<bool> dynoSessionActive_ { false };
    // Set once startDyno() has published its request, cleared when the
    // simulation thread consumes it (session begun or cancelled) and when a
    // session ends. Between the claim of dynoSessionActive_ and the request a
    // tick saw "active, not desired" and cancelled the run as if it had been
    // stopped; a stale flag from the last start did the same on Linux
    // (journal 2026-10-30).
    std::atomic<bool> dynoStartPublished_ { false };
    std::atomic<DynoRunStatus> dynoRunStatus_ { DynoRunStatus::idle };
    bool dynoActive_ { false };
    mutable std::mutex dynoMutex_;
    DynoRun currentRun_;
    std::shared_ptr<DynoRunArchive> dynoArchive_;
    std::shared_ptr<const calibration::CalibrationSnapshot>
        pendingDynoCalibration_;
    DynoSessionConfig pendingDynoConfig_ {};
    DynoSessionConfig activeDynoConfig_ {};
    double dynoElapsed_ { 0.0 };
    double dynoStartupElapsed_ { 0.0 };
    double nextSampleRpm_ { 0.0 };
    double dynoTargetRpm_ { 0.0 };
    double dynoPreparationTargetRpm_ { 0.0 };
    double dynoPreparationDestinationRpm_ { 0.0 };
    bool dynoPullDownRequired_ { false };
    double dynoThrottleCommand_ { 0.18 };
    std::uint32_t dynoRecoveryCount_ { 0 };
    /** After a recovery: how long the engine has held near the target under
     * the preparation brake. The sweep resumes only once it has settled. */
    double dynoRecoverySettledSeconds_ { 0.0 };
    /** Set when the brake stalled the engine more often than the run allows. */
    bool dynoControllerFailed_ { false };
    /** The frame-mean shaft speed through an 8 rad/s filter: what a stall
     * decision reads beside the end-of-frame speed. */
    double dynoShaftFilteredRpm_ { 0.0 };
    double dynoBrakeTorqueNm_ { 0.0 };
    std::optional<DynoWindowEstimate> previousRampEstimate_;
    double lastCompletedBrakeCycleTorqueNm_ { 0.0 };
    DynoQualityReason latestDynoQualityReasons_ {
        DynoQualityReason::notPrepared };
    DynoQualityReason pendingDynoInvalidReasons_ {
        DynoQualityReason::none };
    bool hasCompletedBrakeCycleTorque_ { false };
    bool dynoCycleTainted_ { true };
    bool dynoGateAllowsProgress_ { false };
    bool dynoRampPrimed_ { false };
    bool savedIgnition_ { false };
    bool savedStarter_ { false };
    double savedThrottle_ { 0.0 };
    double savedLoad_ { 0.08 };
    double vehicleSpeedMps_ { 0.0 };
    double vehicleDistanceM_ { 0.0 };
    double wheelTorqueNm_ { 0.0 };
    double drivelineLoadTorqueNm_ { 0.0 };
    double engineClutchTorqueNm_ { 0.0 };
    double engineCouplingTorqueNm_ { 0.0 };
    double drivelineReflectedInertiaKgM2_ { 0.0 };
    double clutchSlipRpm_ { 0.0 };
    double effectiveClutchPressure_ { 0.0 };
    int engagedGear_ { -1 };
    double shiftProgress_ { 0.0 };
    bool shiftInProgress_ { false };
    std::atomic<bool> dynoSweeping_ { false };
    std::atomic<bool> dynoCompleted_ { false };
    std::atomic<bool> failNextStep_ { false };
    /** Written once by the physics thread before `failed_`. */
    std::array<char, 256> failureText_ {};
    std::atomic<bool> failed_ { false };
    std::jthread thread_;
};
} // namespace enginelab
