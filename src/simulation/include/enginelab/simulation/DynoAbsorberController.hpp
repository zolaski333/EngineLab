#pragma once

#include <enginelab/foundation/EngineTypes.hpp>

#include <algorithm>

namespace enginelab {

struct DynoAbsorberOutput final {
    // Applied one-way absorber torque after the physical [0, capacity] clamp.
    double brakeTorqueNm {};
    double filteredRpm {};
    double filteredAccelerationRpmPerSecond {};
    // Legacy contact flag: true for any strictly positive contact fraction.
    bool contacted { false };
    // Smooth engagement of the absorber, from disengaged (0) to full (1).
    double contactFraction {};
    // Requested torque after anti-windup, immediately before the physical
    // one-way/capacity clamp which produces brakeTorqueNm.
    double unclampedBrakeTorqueNm {};
    // True when the physical clamp materially rejected negative torque or
    // torque above the absorber capacity. Round-off at a clamp boundary is
    // deliberately ignored.
    bool saturatedLow { false };
    bool saturatedHigh { false };
};

/**
 * Unidirectional absorption-dyno controller expressed in crank torque.
 *
 * The controller filters individual firing pulses, estimates the engine's
 * brake torque as feed-forward, and closes the remaining speed error with
 * proportional, integral and acceleration feedback. Its gains scale with
 * displacement so one calibration covers the catalogue.
 */
class DynoAbsorberController final {
public:
    explicit DynoAbsorberController(const EngineConfig&) noexcept;

    void reset(double initialRpm, double initialBrakeTorqueNm = 0.0) noexcept;

    [[nodiscard]] DynoAbsorberOutput advance(
        double dtSeconds, double targetRpm,
        const EngineState& engineState,
        double contactBandRpm = 60.0) noexcept;

private:
    double controllerTorqueScaleNm_ { 1.0 };
    /** N.m per rpm/s: the acceleration feedback, a virtual inertia. */
    double accelerationGain_ { 0.0 };
    double maximumBrakeTorqueNm_ { 1.0 };
    double integralTorqueNm_ {};
    double feedForwardTorqueNm_ {};
    double filteredRpm_ {};
    double filteredTargetRpm_ {};
    double filteredAccelerationRpmPerSecond_ {};
    double filteredTargetAccelerationRpmPerSecond_ {};
    double brakeTorqueNm_ {};
    /** Hysteretic rotor capture. Proximity is progressive on approach, but a
     * real coupled brake does not remain fractionally connected forever. */
    bool fullContactLatched_ { false };
    bool initialised_ { false };
};

/** Below this speed a dyno run keeps the starter in, and the simulator then
 *  takes no brake: 550 rpm, or 86 % of a slower idle (the catalogue's
 *  slowest is 640). A 350 rpm marine six held at 550 was dropped by its
 *  brake at 549 rpm and sat 90 rpm above every lower target. */
[[nodiscard]] inline double dynoStarterCutoutRpm(const EngineConfig& config) noexcept {
    return config.idleRpm > 0.0 ? std::min(550.0, 0.86 * config.idleRpm) : 550.0;
}

/** The crank speed at which the starter motor has no torque left. */
[[nodiscard]] inline double starterFreeSpeedRpm(const EngineConfig& config) noexcept {
    return config.starterFreeSpeedRpm > 0.0 ? config.starterFreeSpeedRpm : 760.0;
}

/** The starter turns the crank no faster than this (its free-wheel lets go). */
[[nodiscard]] inline double starterMaximumCrankingRpm(const EngineConfig& config) noexcept {
    return config.starterFreeSpeedRpm > 0.0 ? config.starterFreeSpeedRpm * (620.0 / 760.0) : 620.0;
}

/** What the driver's starter key does. The starter meshes with a stopped or
 *  dying engine only, and drops out once the engine runs on its own (the
 *  dyno's cut-out): held or pressed later, the key does nothing. Pressed on a
 *  running engine it used to put the ECU back into cranking, its start-up air
 *  open 0.88 and its mixture enriched (owner report 2026-12-23). With the
 *  ignition off nothing can catch, and the starter turns the engine for as
 *  long as the key is held. */
class StarterCutout final {
public:
    [[nodiscard]] bool engaged(bool key, bool ignition, double rpm, const EngineConfig& config) noexcept {
        const auto idle = config.idleRpm > 0.0 ? config.idleRpm : 800.0;
        if (!key) meshed_ = false;
        else if (!meshed_) meshed_ = rpm < std::min(300.0, 0.5 * idle);
        else if (ignition) {
            const auto cutout = std::min(550.0 * starterFreeSpeedRpm(config) / 760.0, 0.86 * idle);
            meshed_ = rpm < cutout;
        }
        return meshed_;
    }

private:
    bool meshed_ { false };
};

} // namespace enginelab
