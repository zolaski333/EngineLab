#pragma once

#include <enginelab/foundation/EngineTypes.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace enginelab {

/**
 * "Why this sound": what shapes the sound of an engine, from its geometry
 * and the telemetry the simulation already publishes. Read-only: nothing here
 * feeds the physics or the audio, which never call it. The app's panel
 * (Listen > Why this sound) builds it on the message thread at its own rate.
 *
 * Two kinds of statement, kept apart. Arithmetic on the geometry (firing
 * intervals, how often a pulse comes, how many cylinders meet in a collector)
 * is exact. Every acoustic frequency is a textbook plane-wave estimate from a
 * length and one speed of sound (quarter- and half-wave, a simple expansion
 * chamber, a closed side branch): the network the simulation runs is not
 * reduced to these, so each one says it is an estimate.
 */

/** Firing pulses meeting at one place, in the order they arrive. */
struct SoundPulseTrain final {
    /** Cylinder (or rotor face) ids, in the order their pulses arrive. */
    std::vector<std::uint32_t> cylinderIds;
    /** Crank degrees from each pulse to the next, the last wrapping to the
     *  first: they sum to one cycle. */
    std::vector<double> intervalsDegrees;
    /** Longest interval less the shortest; under 1 degree counts as even. */
    double unevennessDegrees { 0.0 };
    /** How many times the interval pattern repeats in one cycle: the pulse
     *  count when even, 1 when the pattern only repeats with the cycle. */
    std::uint32_t repeatsPerCycle { 1 };

    [[nodiscard]] bool even() const noexcept { return unevennessDegrees < 1.0; }
};

/** A merge where pulses from more than one cylinder meet (a collector).
 *  Merges fed by one cylinder, or by the faces of one rotor, are not listed. */
struct SoundCollector final {
    /** The component's id in its path's network; 0 for one the simulation
     *  generated from the plain geometry fields. */
    std::uint32_t componentId { 0 };
    SoundPulseTrain pulses;
};

/** One expansion chamber or packed box. */
struct SoundMuffler final {
    std::uint32_t componentId { 0 };
    double lengthM { 0.0 };
    /** Chamber section over its inlet pipe's: 1 is no chamber at all. */
    double expansionRatio { 1.0 };
    bool packed { false };
    double packingThicknessMm { 0.0 };
};

/** A closed side branch (a quarter-wave resonator) on the exhaust. */
struct SoundSideBranch final {
    std::uint32_t componentId { 0 };
    double lengthM { 0.0 };
    /** The tuning the author gave it, Hz; 0 when it follows its length. */
    double tunedHz { 0.0 };
};

/** One exhaust path as the simulation compiles it (ExhaustGraph). */
struct SoundExhaustPath final {
    std::uint32_t pathIndex { 0 };
    std::vector<std::uint32_t> cylinderIds;
    std::vector<SoundCollector> collectors;
    /** Distinct lengths from a port to its first collector, m (none when no
     *  collector is reached). */
    std::vector<double> primaryLengthsM;
    /** Shortest and longest port-to-outlet-end route, m. */
    double shortestRouteM { 0.0 };
    double longestRouteM { 0.0 };
    std::vector<SoundMuffler> mufflers;
    std::vector<SoundSideBranch> sideBranches;
    std::size_t outletCount { 0 };
    std::size_t catalystCount { 0 };
    /** Crossover (X-pipe) couplings and balance pipes (H-pipe side ports). */
    std::vector<double> crossoverCouplings;
    std::size_t balancePipeCount { 0 };
    std::size_t activeValveCount { 0 };
    /** The turbocharger this path drives; -1 without one. */
    std::int32_t turbocharger { -1 };
};

/** One intake path: what its runners and mouth are. */
struct SoundIntakePath final {
    std::uint32_t id { 0 };
    std::vector<std::uint32_t> cylinderIds;
    double runnerLengthM { 0.0 };
    double runnerDiameterMm { 0.0 };
    double plenumVolumeLitres { 0.0 };
    std::uint32_t throttleCount { 1 };
    bool individualThrottles { false };
    double airboxVolumeLitres { 0.0 };
    bool podFilter { false };
    double inletDuctLengthM { 0.0 };
    bool carburettor { false };
};

/** Everything the geometry says, independent of the operating point. */
struct SoundGeometry final {
    std::string engineName;
    EngineCycle cycle { EngineCycle::fourStroke };
    FuelType fuel { FuelType::gasoline };
    double cycleDegrees { 720.0 };
    double ambientTemperatureC { 22.0 };
    std::size_t cylinderCount { 0 };
    /** A two-stroke's intake (TwoStrokeConfig::intake). */
    TwoStrokeIntake twoStrokeIntake { TwoStrokeIntake::crankcaseReed };
    std::vector<std::uint32_t> firingOrder;
    /** The whole crank's pulses, every cylinder. */
    SoundPulseTrain crank;
    std::vector<SoundExhaustPath> exhaustPaths;
    std::vector<SoundIntakePath> intakePaths;
    bool forcedInduction { false };
    ForcedInductionType forcedInductionType { ForcedInductionType::turbocharger };
    std::uint32_t turbochargerCount { 0 };
    std::uint32_t compressorBladeCount { 0 };
    std::uint32_t superchargerLobeCount { 0 };
    double superchargerDriveRatio { 1.0 };
};

/** The geometry's part of the explanation. Compiles the exhaust graph, so it
 *  belongs on the message thread at a low rate, never in the audio path. */
[[nodiscard]] SoundGeometry analyseSoundGeometry(const EngineConfig& config);

/** Pulses from these cylinders, timed by their firing top dead centre
 *  (crank_offset_deg plus the cylinder's ignition offset). */
[[nodiscard]] SoundPulseTrain pulseTrain(const EngineConfig& config, const std::vector<std::uint32_t>& cylinderIds);

/** How often one cycle repeats at `rpm`, Hz: rpm / 60 x 360 / cycle. */
[[nodiscard]] double cycleFrequencyHz(double cycleDegrees, double rpm) noexcept;
/** Pulses a second from a train of `pulses` per cycle at `rpm`. */
[[nodiscard]] double pulseFrequencyHz(std::size_t pulses, double cycleDegrees, double rpm) noexcept;
/** The lowest frequency the pulse pattern repeats at, Hz. */
[[nodiscard]] double patternFrequencyHz(const SoundPulseTrain& train, double cycleDegrees, double rpm) noexcept;
/** A frequency as an engine order (multiples of the crank speed). */
[[nodiscard]] double engineOrder(double frequencyHz, double rpm) noexcept;

/** Plane-wave estimates for a pipe of `lengthM`: closed at one end and open
 *  at the other (quarter-wave), or open at both (half-wave). */
[[nodiscard]] double quarterWaveHz(double lengthM, double speedOfSoundMps) noexcept;
[[nodiscard]] double halfWaveHz(double lengthM, double speedOfSoundMps) noexcept;
/** Speed of sound in air at `temperatureC` (gamma 1.4). The exhaust's is
 *  exhaustSpeedOfSoundMps(), the one the exhaust compiler uses. */
[[nodiscard]] double airSpeedOfSoundMps(double temperatureC) noexcept;
/** A simple expansion chamber's largest transmission loss, dB, for an area
 *  ratio m: 10 log10(1 + (m - 1/m)^2 / 4) (plane waves, no flow, no
 *  packing). It falls at odd quarter-waves of the chamber's length and goes
 *  to zero at its half-waves. */
[[nodiscard]] double expansionChamberPeakLossDb(double expansionRatio) noexcept;

/** One statement of the explanation. */
struct SoundExplanationLine final {
    std::string text;
    /** An acoustic estimate (plane-wave arithmetic), not a published value. */
    bool estimate { false };
};

struct SoundExplanationSection final {
    std::string title;
    std::vector<SoundExplanationLine> lines;
};

/** The explanation at the operating point `state` describes, metric units.
 *  Sections: Firing, Exhaust, Forced induction (when fitted), Intake, Now. */
[[nodiscard]] std::vector<SoundExplanationSection> explainSound(const SoundGeometry& geometry,
                                                                const EngineState& state);

} // namespace enginelab
