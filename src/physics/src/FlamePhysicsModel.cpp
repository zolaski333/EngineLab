#include <enginelab/physics/FlamePhysicsModel.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace enginelab {

double FlamePhysicsModel::laminarFlameSpeedMps(const FuelConfig& fuel,
                                                double equivalenceRatio,
                                                double temperatureK,
                                                double pressurePa) noexcept {
    // Metghalchi-Keck gasoline correlation. B values are expressed in m/s.
    const auto phi = std::clamp(equivalenceRatio, 0.45, 1.75);
    constexpr double phiMaximum = 1.21;
    constexpr double bMaximum = 0.305;
    constexpr double bPhi = -0.549;
    const auto alpha = 2.4 - 0.271 * std::pow(phi, 3.51);
    const auto beta = -0.357 + 0.14 * std::pow(phi, 2.77);
    const auto referenceSpeed = std::max(0.015,
        bMaximum + bPhi * (phi - phiMaximum) * (phi - phiMaximum));
    const auto temperatureRatio = std::clamp(temperatureK / 298.0, 0.45, 8.0);
    const auto pressureRatio = std::clamp(pressurePa / 101'325.0, 0.08, 80.0);
    const auto fuelCalibration = std::clamp(fuel.laminarFlameSpeedMps / bMaximum, 0.25, 3.0);
    return std::clamp(referenceSpeed * std::pow(temperatureRatio, alpha)
        * std::pow(pressureRatio, beta) * fuelCalibration, 0.01, 8.0);
}

double FlamePhysicsModel::residualDilutionFactor(const FuelConfig& fuel,
                                                 double burnedProductFraction) noexcept {
    // The cell's burned fraction counts combustion products alone; the
    // nitrogen that came with their oxygen stays in the inert species. A
    // stoichiometric exhaust is P product moles against P + 3.7619 O, so
    // Heywood's residual fraction is that ratio times the products' share
    // (x3.766 for gasoline).
    const auto products = std::max(1.0e-6, fuel.productMolesPerFuelMole);
    const auto oxygen = std::max(0.0, fuel.oxygenMolesPerFuelMole);
    const auto residual = std::clamp(burnedProductFraction, 0.0, 1.0)
        * (products + 3.7619 * oxygen) / products;
    // Poulos and Heywood (SAE 830334, eq. 25), from Rhodes and Keck's
    // indolene data: S_L x (1 - 4.062 f + 4.706 f^2). The quadratic turns
    // up past its minimum (0.124 at f 0.43), where it describes nothing.
    const auto f = std::clamp(residual, 0.0, 0.43);
    return 1.0 - 4.062 * f + 4.706 * f * f;
}

double FlamePhysicsModel::turbulentFlameSpeedMps(const FuelConfig& fuel,
                                                  const FlameConditions& conditions) noexcept {
    const auto laminar = laminarFlameSpeedMps(fuel, conditions.equivalenceRatio,
                                               conditions.temperatureK, conditions.pressurePa);
    // Turbulence intensity follows the piston, not the intake pressure
    // (Tabaczynski, SAE 770647): neither a throttle nor boost changes how
    // hard the charge is stirred. A throttled flame is slow because its
    // charge holds more residual (Hires, Tabaczynski and Novak), which the
    // dilution below carries; a load term on top of it counted that twice.
    const auto turbulence = std::max(0.0, conditions.meanPistonSpeedMps)
        * std::clamp(conditions.chamberTurbulenceIntensityRatio, 0.1, 4.0)
        * std::clamp(fuel.turbulenceFlameSpeedGain, 0.0, 8.0);
    // Residual gas dilutes the laminar speed (Poulos and Heywood). The
    // turbulent front feels it as S_L^(2/3): Hires, Tabaczynski and Novak
    // (SAE 780232, eqs. 19, 30, 33) burn an entrained eddy in lambda/S_L,
    // so the burn rate goes as (u' S_L)^(2/3) L^(1/3) / nu^(1/3).
    const auto laminarDilution = residualDilutionFactor(fuel,
        conditions.burnedGasFraction);
    const auto turbulentDilution = std::cbrt(laminarDilution * laminarDilution);
    // In a running SI engine the integral turbulent flame speed scales with
    // turbulence intensity (u'), not with sqrt(u'/S_L).  The previous square-
    // root closure limited high-speed flames to a few m/s and left most fuel
    // unburned at EVO. The coefficient represents the fraction of the bulk
    // piston-driven turbulence effective at wrinkling the flame front.
    const auto turbulentContribution = turbulence * 1.29;
    // Dilution must attenuate the laminar component too.  Using S_L as the
    // lower clamp silently cancelled the residual-gas term at low turbulence.
    //
    // The old fixed 42 m/s ceiling clipped every high-speed pent-roof engine
    // to the same burn rate, regardless of its authored tumble intensity. At
    // 11,000 rpm that forced a 79 mm chamber to burn for about 60 crank
    // degrees even though the correlation itself predicted roughly 53 m/s.
    // Bound the deflagration by a conservative fraction of the unburned-gas
    // acoustic speed instead. The closure stays subsonic under every accepted
    // state while retaining the engine-speed and chamber-turbulence response.
    constexpr double representativeGamma = 1.35;
    constexpr double representativeGasConstantJPerKgK = 287.05;
    constexpr double maximumDeflagrationMach = 0.18;
    const auto acousticSpeedMps = std::sqrt(
        representativeGamma * representativeGasConstantJPerKgK
        * std::clamp(conditions.temperatureK, 250.0, 3'500.0));
    const auto maximumFlameSpeedMps =
        maximumDeflagrationMach * acousticSpeedMps;
    return std::clamp(laminar * laminarDilution + turbulentContribution * turbulentDilution,
                      laminar * 0.25, maximumFlameSpeedMps);
}

double FlamePhysicsModel::decayedTurbulenceShare(double share, double tdcIntensityMps, double boreM,
                                                 double previousHeightM, double heightM,
                                                 double dtSeconds) noexcept {
    if (!(tdcIntensityMps > 0.0) || !(boreM > 0.0) || !(previousHeightM > 0.0) || !(heightM > 0.0))
        return 1.0;
    // The largest eddies fill the chamber: its height, half the bore at most.
    const auto lengthM = std::min(heightM, 0.5 * boreM);
    constexpr double leastShare = 0.02;
    return std::clamp(share
            - share * share * tdcIntensityMps / (3.0 * lengthM) * dtSeconds
            + share / 3.0 * (previousHeightM / heightM - 1.0),
        leastShare, 1.0);
}

double FlamePhysicsModel::ignitionDelaySeconds(const CombustionCalibrationConfig& calibration,
                                                const FlameConditions& conditions) noexcept {
    const auto temperatureRatio = std::clamp(700.0 / std::max(250.0, conditions.temperatureK), 0.25, 3.0);
    const auto pressureRatio = std::clamp(101'325.0 / std::max(20'000.0, conditions.pressurePa), 0.05, 5.0);
    // The mixture term. Lean of stoichiometric a four-stroke's follows Quader,
    // SAE 741055, fig. 19 (CFR, propane, 1,200 rpm, MBT spark; the delay is
    // the ion gaps' T - 2t, the time a constant-speed flame does not
    // explain): read off its curve, the delay over its value at phi 1.0 is
    // 1.11, 1.64, 2.08 and 2.91 at phi 0.9, 0.8, 0.75 and the lean limit
    // 0.675; 1 + 29 (1 - phi)^2.4 passes within 3 % of each. The older term,
    // unsourced, gave 1.10, 1.24, 1.31 and 1.43. Rich of 1.0 (no data there),
    // and for two-strokes and rotaries (outside the source), it stays.
    const auto unsourcedMixturePenalty = [](double equivalenceRatio) {
        return 1.0 + std::pow(std::abs(equivalenceRatio - 1.05), 1.35) * 1.8;
    };
    const auto mixturePenalty = conditions.fourStrokePiston && conditions.equivalenceRatio < 1.0
        ? unsourcedMixturePenalty(1.0)
            * (1.0 + 29.0 * std::pow(1.0 - std::max(0.0, conditions.equivalenceRatio), 2.4))
        : unsourcedMixturePenalty(conditions.equivalenceRatio);
    const auto residualPenalty = 1.0 + std::clamp(conditions.burnedGasFraction, 0.0, 0.9)
        * calibration.residualDilutionSensitivity;
    return std::clamp(calibration.baseIgnitionDelaySeconds
        * std::pow(temperatureRatio, calibration.ignitionDelayTemperatureExponent)
        * std::pow(pressureRatio, calibration.ignitionDelayPressureExponent)
        * mixturePenalty * residualPenalty, 0.0, 0.02);
}

double FlamePhysicsModel::combustionEfficiency(const FlameConditions& conditions) noexcept {
    if (!conditions.fourStrokePiston) {
        // Two-strokes and rotaries: outside the source below (six
        // single-cylinder four-strokes and a radial). The older curve,
        // unsourced, stays until a source covers them: their designs were
        // measured on it (two-strokes within 2 % of their makers, journal
        // 2026-10-28), and on 0.97 the RD350 gained 3-13 % of torque and its
        // idle hunted, the 13B 5-17 % (journal 2026-11-28).
        const auto phiError = conditions.equivalenceRatio - 1.08;
        const auto mixtureEfficiency = std::clamp(1.0 - 0.72 * phiError * phiError, 0.18, 1.0);
        const auto dilutionEfficiency = std::clamp(1.0 - 1.15
            * std::clamp(conditions.burnedGasFraction, 0.0, 0.75), 0.20, 1.0);
        const auto turbulenceEfficiency = std::clamp(0.82
            + std::max(0.0, conditions.meanPistonSpeedMps) * 0.018, 0.82, 1.0);
        return std::clamp(0.94 * mixtureEfficiency * dilutionEfficiency * turbulenceEfficiency,
                          0.12, 0.94);
    }
    // Gerrish and Voss, NACA Report 616 (1938), p. 142 and fig. 4: the
    // combustion efficiency of spark engines "is approximately constant at a
    // value of about 97 percent for lean mixtures" and rises about linearly
    // with the air-fuel ratio for rich ones. The rich rise is the oxygen the
    // charge lacks, which the flame's burnable fuel (min(fuel, O2 needed))
    // already takes away before this factor applies, so the share of the
    // burnable fuel that burns is 0.97 at every mixture (fig. 4 reads
    // ~0.67-0.70 at A/F 10, 0.97 x lambda 0.69). Their efficiency counts the
    // heat left in CO, H2 and CH4 (Orsat analysis, no heavier hydrocarbon
    // found), six single-cylinder engines and a radial, 1,500-2,100 rpm.
    // Nothing here depends on dilution or piston speed: a slow or diluted
    // flame still burning at exhaust opening is stopped there, and what it
    // had not reached leaves unburnt.
    return 0.97;
}

void FlamePhysicsModel::ignite(FlameEvent& event, const FuelConfig& fuel,
                               const FlameConditions& conditions,
                               double burnableFuelMoles) const noexcept {
    event = {};
    if (burnableFuelMoles <= 1.0e-15 || conditions.chamberVolumeM3 <= 1.0e-10) return;
    constexpr double kernelRadiusM = 0.00045;
    event.radialTravelM = kernelRadiusM;
    event.axialTravelM = kernelRadiusM;
    event.lastChamberVolumeM3 = conditions.chamberVolumeM3;
    event.flameSpeedMps = turbulentFlameSpeedMps(fuel, conditions);
    event.efficiency = combustionEfficiency(conditions);
    event.initialBurnableFuelMoles = burnableFuelMoles;
    event.unburnedBurnedProductFraction = conditions.burnedGasFraction;
    event.active = true;
}

FlameStepResult FlamePhysicsModel::advance(FlameEvent& event, const FuelConfig& fuel,
                                           const FlameConditions& conditions,
                                           double dtSeconds) const noexcept {
    FlameStepResult result { event.burnedFraction, 0.0, event.flameSpeedMps,
                             event.efficiency, !event.active };
    if (!event.active || dtSeconds <= 0.0 || !std::isfinite(dtSeconds)) return result;

    const auto pistonAreaM2 = std::numbers::pi * conditions.boreM * conditions.boreM * 0.25;
    const auto radialLimit = std::max(0.0005, conditions.boreM * 0.5);
    const auto axialLimit = std::max(0.0005, conditions.chamberVolumeM3 / pistonAreaM2);
    if (event.lastChamberVolumeM3 > 1.0e-12) {
        const auto expansion = conditions.chamberVolumeM3 / event.lastChamberVolumeM3;
        event.axialTravelM = std::clamp(event.axialTravelM * expansion, 0.0, axialLimit);
    }

    // The front burns into the charge as it was at ignition: its own
    // products, which raise the cylinder's mean burned fraction as it goes,
    // sit behind it and do not dilute what lies ahead.
    auto unburned = conditions;
    unburned.burnedGasFraction = event.unburnedBurnedProductFraction;
    event.flameSpeedMps = turbulentFlameSpeedMps(fuel, unburned);
    const auto travel = event.flameSpeedMps * dtSeconds;
    event.radialTravelM = std::min(radialLimit, event.radialTravelM + travel);
    event.axialTravelM = std::min(axialLimit, event.axialTravelM + travel);
    event.elapsedSeconds += dtSeconds;
    event.lastChamberVolumeM3 = conditions.chamberVolumeM3;

    // The propagation coordinates span the chamber radius and its instantaneous
    // axial height.  pi*r^2*h therefore reaches exactly the chamber volume at
    // both geometric limits; the previous 4/3 factor completed combustion
    // before the front had traversed the chamber.
    const auto kernelCount = static_cast<double>(
        std::clamp<std::uint32_t>(conditions.ignitionSiteCount, 1, 4));
    const auto burnedVolumeM3 = kernelCount * std::numbers::pi
        * event.radialTravelM * event.radialTravelM * event.axialTravelM;
    const auto geometricFraction = std::clamp(burnedVolumeM3
        / std::max(1.0e-12, conditions.chamberVolumeM3), 0.0, 1.0);
    const auto previousFraction = event.burnedFraction;
    event.burnedFraction = std::max(previousFraction, geometricFraction);
    const auto complete = event.burnedFraction >= 0.999
        || (event.radialTravelM >= radialLimit && event.axialTravelM >= axialLimit);
    if (complete) {
        event.burnedFraction = 1.0;
        event.active = false;
    }

    result = { event.burnedFraction, std::max(0.0, event.burnedFraction - previousFraction),
               event.flameSpeedMps, event.efficiency, !event.active };
    return result;
}

} // namespace enginelab
