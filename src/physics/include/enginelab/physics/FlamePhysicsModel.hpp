#pragma once

#include <enginelab/foundation/EngineTypes.hpp>

namespace enginelab {

/** Thermodynamic and geometric inputs for one flame-propagation step. */
struct FlameConditions final {
    double boreM { 0.086 };
    double chamberVolumeM3 { 0.00005 };
    double temperatureK { 300.0 };
    double pressurePa { 101'325.0 };
    double equivalenceRatio { 1.0 };
    double burnedGasFraction { 0.0 };
    double meanPistonSpeedMps { 0.0 };
    double load { 0.0 };
    double residualDilutionSensitivity { 0.78 };
    double chamberTurbulenceIntensityRatio { 1.0 };
    std::uint32_t ignitionSiteCount { 1 };
    /** A four-stroke piston engine, the kind NACA Report 616 measured: its
     *  completeness is the sourced 0.97. A two-stroke or a rotary keeps the
     *  older, unsourced curve (see combustionEfficiency). */
    bool fourStrokePiston { true };
};

/** Persistent state of the flame kernel for one cylinder and one cycle. */
struct FlameEvent final {
    double radialTravelM { 0.0 };
    double axialTravelM { 0.0 };
    double lastChamberVolumeM3 { 0.0 };
    double burnedFraction { 0.0 };
    double flameSpeedMps { 0.0 };
    double efficiency { 0.0 };
    double initialBurnableFuelMoles { 0.0 };
    /** The unburned charge's products-only fraction at ignition. The flame
     *  burns into that mixture all the way; the cylinder's mean fraction,
     *  which climbs as the flame's own products accumulate, is not what
     *  dilutes the gas ahead of the front. */
    double unburnedBurnedProductFraction { 0.0 };
    double elapsedSeconds { 0.0 };
    bool active { false };
};

struct FlameStepResult final {
    double burnedFraction { 0.0 };
    double burnedFractionAdvance { 0.0 };
    double flameSpeedMps { 0.0 };
    double efficiency { 0.0 };
    bool complete { false };
};

/**
 * Metghalchi-Keck laminar flame speed augmented by piston-driven turbulence,
 * dilution and an effective cylindrical flame-front geometry (pi * r^2 * h).
 */
class FlamePhysicsModel final {
public:
    [[nodiscard]] static double laminarFlameSpeedMps(const FuelConfig& fuel,
                                                      double equivalenceRatio,
                                                      double temperatureK,
                                                      double pressurePa) noexcept;
    /** The laminar speed's residual dilution: Poulos and Heywood's
     * (1 - 4.062 f + 4.706 f^2) on Heywood's residual fraction f, converted
     * from the products-only `burnedProductFraction` the cell carries. */
    [[nodiscard]] static double residualDilutionFactor(const FuelConfig& fuel,
                                                       double burnedProductFraction) noexcept;
    [[nodiscard]] static double turbulentFlameSpeedMps(const FuelConfig& fuel,
                                                        const FlameConditions& conditions) noexcept;
    /** After top dead centre nothing drives the chamber's turbulence any
     * more: it dissipates over the chamber's height and thins as the charge
     * expands, du'/dt = -u'^2 / (3 L) + (u' / 3) d(ln rho)/dt. Returns the
     * share of `tdcIntensityMps` left after `dtSeconds`, from `share`. */
    [[nodiscard]] static double decayedTurbulenceShare(double share, double tdcIntensityMps,
                                                        double boreM, double previousHeightM,
                                                        double heightM, double dtSeconds) noexcept;
    [[nodiscard]] static double combustionEfficiency(const FlameConditions& conditions) noexcept;
    [[nodiscard]] static double ignitionDelaySeconds(const CombustionCalibrationConfig&,
                                                      const FlameConditions&) noexcept;

    void ignite(FlameEvent& event, const FuelConfig& fuel,
                const FlameConditions& conditions,
                double burnableFuelMoles) const noexcept;
    [[nodiscard]] FlameStepResult advance(FlameEvent& event, const FuelConfig& fuel,
                                           const FlameConditions& conditions,
                                           double dtSeconds) const noexcept;
};

} // namespace enginelab
