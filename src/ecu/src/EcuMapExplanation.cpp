#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/ecu/EcuMapExplanation.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace enginelab {
namespace {

constexpr std::string_view minusSign = "\xe2\x88\x92";

[[nodiscard]] std::string fixed(double value, int precision) {
    std::array<char, 48> text {};
    std::snprintf(text.data(), text.size(), "%.*f", precision, std::abs(value));
    // What rounds to zero has no sign.
    const auto zero = std::string_view(text.data()).find_first_of("123456789") == std::string_view::npos;
    return (value < 0.0 && !zero ? std::string(minusSign) : std::string {}) + text.data();
}

[[nodiscard]] std::string signedText(double value, int precision) {
    return (value > 0.0 ? "+" : "") + fixed(value, precision);
}

/** The corrections that show at `precision`, the largest first. */
[[nodiscard]] std::string reasons(std::vector<std::pair<std::string_view, double>> parts, int precision) {
    const auto shown = 0.5 * std::pow(10.0, -precision);
    std::erase_if(parts, [shown](const auto& part) { return std::abs(part.second) < shown; });
    std::stable_sort(parts.begin(), parts.end(),
                     [](const auto& a, const auto& b) { return std::abs(a.second) > std::abs(b.second); });
    std::string text;
    for (const auto& [name, value] : parts)
        text += (text.empty() ? "" : ", ") + std::string(name) + " " + signedText(value, precision);
    return text;
}

/** The spark's advance; on a diesel, the start of injection. */
[[nodiscard]] std::string explainAdvance(const EngineConfig& config, const EngineState& state) {
    const auto& read = state.ecuMapReadout;
    const auto map = "Map " + fixed(read.mapAdvanceDegrees, 1) + "\xc2\xb0";
    const auto applied = state.ignitionAdvanceDegrees;
    const auto line = map + ", applied " + fixed(applied, 1) + "\xc2\xb0";
    if (state.antiLagActive) return line + ": anti-lag sets the spark";
    if (state.exhaustAfterfireOverrunActive) return line + ": pops and bangs set the spark";
    const auto corrections = read.sparkTrimDegrees - read.knockLimitRetardDegrees - read.knockControlRetardDegrees
        - read.shiftRetardDegrees - read.coolantRetardDegrees - read.nitrousRetardDegrees
        - read.launchRetardDegrees;
    const auto why = reasons({ { "the engine's knock limit", -read.knockLimitRetardDegrees },
                               { "knock control", -read.knockControlRetardDegrees },
                               { "gear change", -read.shiftRetardDegrees },
                               { "launch control", -read.launchRetardDegrees },
                               { "hot coolant", -read.coolantRetardDegrees },
                               { "nitrous", -read.nitrousRetardDegrees },
                               { "live trim", read.sparkTrimDegrees },
                               // What the corrections do not account for.
                               { config.fuel == FuelType::diesel ? "the injection's earliest start"
                                                                 : "the ECU's own range",
                                 applied - read.mapAdvanceDegrees - corrections } }, 1);
    return why.empty() ? map + ", applied as it reads" : line + ": " + why;
}

[[nodiscard]] std::string explainMixture(const EngineConfig& config, const EngineState& state) {
    const auto& read = state.ecuMapReadout;
    const auto measured = state.airFuelRatioValid && std::isfinite(state.airFuelRatio)
        ? "; burnt " + fixed(state.airFuelRatio, 1) : std::string {};
    if (config.fuel == FuelType::diesel) {
        const auto map = "Smoke limit " + fixed(read.mapAirFuelRatio, 1);
        // Leaner than the limit: the pedal's quantity is the lower one.
        return state.targetAirFuelRatio > read.mapAirFuelRatio + 0.05
            ? map + ", not reached: the pedal asks for less fuel (" + fixed(state.targetAirFuelRatio, 1) + ")" + measured
            : map + ", it holds the fuel" + measured;
    }
    const auto carburetted = config.intakePaths.empty() ? config.intake.carburettor.enabled
        : std::any_of(config.intakePaths.begin(), config.intakePaths.end(),
                      [](const IntakePathConfig& path) { return path.geometry.carburettor.enabled; });
    if (carburetted) return "This engine's carburettors meter the fuel, not this map" + measured;
    const auto map = "Map " + fixed(read.mapAirFuelRatio, 2);
    if (state.ecuDecelerationFuelCutActive) return map + ", no fuel: overrun fuel cut";
    const auto line = map + ", asked for " + fixed(state.targetAirFuelRatio, 2);
    if (state.antiLagActive) return line + ": anti-lag sets the mixture" + measured;
    const auto corrections = read.airFuelRatioTrim - read.coolantEnrichmentAfr;
    const auto why = reasons({ { "live trim", read.airFuelRatioTrim },
                               { "hot coolant", -read.coolantEnrichmentAfr },
                               { "the ECU's own range",
                                 state.targetAirFuelRatio - read.mapAirFuelRatio - corrections } }, 2);
    const auto extra = std::abs(read.fuelCorrection - 1.0) >= 0.01
        ? "; " + signedText((read.fuelCorrection - 1.0) * 100.0, 0) + " % fuel (cold, starting or refilling)"
        : std::string {};
    return (why.empty() ? map + ", applied as it reads" : line + ": " + why) + extra + measured;
}

[[nodiscard]] std::string explainBoost(const EngineConfig& config, const EngineState& state) {
    const auto target = state.ecuMapReadout.boostTargetGaugeKpa;
    if (target < 0.0 || !config.forcedInduction.enabled) return {};
    const auto now = state.manifoldPressureKpa - config.ambientPressureKpa;
    const auto line = "Target " + fixed(target, 0) + " kPa, now " + fixed(now, 0) + " kPa";
    if (hasActiveLimit(state.activeLimits, ActiveLimit::overboostCut)) return line + ": overboost cut";
    if (state.wastegateOpening > 0.02) return line + ": the wastegate holds it";
    return now < target - 2.0 ? line + ": wastegate shut, the turbocharger is not there yet" : line;
}

} // namespace

std::string explainAppliedValue(std::string_view calibrationId, const EngineConfig& config, const EngineState& state) {
    if (state.runningState == RunningState::stopped || state.runningState == RunningState::destroyed) return {};
    if (calibrationId == calibration::keys::ignitionAdvance)
        return explainAdvance(config, state);
    if (calibrationId == calibration::keys::targetAirFuelRatio) return explainMixture(config, state);
    if (calibrationId == calibration::keys::boostTargetGauge) return explainBoost(config, state);
    return {};
}

} // namespace enginelab
