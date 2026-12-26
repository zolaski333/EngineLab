#include <enginelab/foundation/CylinderResize.hpp>
#include <enginelab/foundation/ValveSizing.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

namespace enginelab {

std::optional<CylinderSize> cylinderSize(const EngineConfig& config) {
    if (config.cylinders.empty()) return std::nullopt;
    const auto& first = config.cylinders.front();
    for (const auto& cylinder : config.cylinders)
        if (cylinder.boreMm != first.boreMm || cylinder.strokeMm != first.strokeMm) return std::nullopt;
    return CylinderSize { first.boreMm, first.strokeMm };
}

std::string resizeCylinders(EngineConfig& config, double boreMm, double strokeMm) {
    if (config.cycle == EngineCycle::rotary)
        return "A rotary's faces take their size from the rotor: design it again to resize it.";
    if (!cylinderSize(config)) return "The cylinders do not share one bore and stroke.";
    if (!std::isfinite(boreMm) || boreMm < minimumBoreStrokeMm || boreMm > maximumBoreStrokeMm)
        return "The bore must be between 5 and 1,000 mm.";
    if (!std::isfinite(strokeMm) || strokeMm < minimumBoreStrokeMm || strokeMm > maximumBoreStrokeMm)
        return "The stroke must be between 5 and 1,000 mm.";
    for (const auto& cylinder : config.cylinders)
        if (cylinder.connectingRodMm <= strokeMm * 0.5 + 0.01)
            return "The connecting rod is too short for this stroke.";
    auto edited = config;
    for (auto& cylinder : edited.cylinders) {
        const auto addedStrokeMm = strokeMm - cylinder.strokeMm;
        cylinder.boreMm = boreMm;
        cylinder.strokeMm = strokeMm;
        if (cylinder.headChamberVolumeCc <= 0.0) continue;
        // Same piston-to-deck clearance at TDC: the crank radius grew by half
        // the added stroke, so the deck rises by as much.
        cylinder.deckHeightMm += addedStrokeMm * 0.5;
        const auto areaMm2 = std::numbers::pi * boreMm * boreMm * 0.25;
        const auto deckClearanceMm = cylinder.deckHeightMm - strokeMm * 0.5
            - cylinder.connectingRodMm - cylinder.compressionHeightMm;
        const auto clearanceCc = cylinder.headChamberVolumeCc - cylinder.pistonCrownVolumeCc
            + areaMm2 * (cylinder.headGasketThicknessMm + deckClearanceMm) / 1'000.0;
        if (clearanceCc <= 0.1) return "The piston would reach the head.";
        cylinder.compressionRatio = 1.0 + areaMm2 * strokeMm / 1'000.0 / clearanceCc;
    }
    for (auto& journal : edited.crankJournals) journal.throwMm = strokeMm * 0.5;
    config = std::move(edited);
    return {};
}

std::string setCompressionRatio(EngineConfig& config, double ratio) {
    if (!std::isfinite(ratio) || ratio < minimumCompressionRatio || ratio > maximumCompressionRatio)
        return "The compression ratio must be between 2 and 30.";
    auto edited = config;
    for (auto& cylinder : edited.cylinders) {
        cylinder.compressionRatio = ratio;
        if (cylinder.headChamberVolumeCc <= 0.0) continue;
        // The clearance this ratio needs, taken from the piston-to-deck gap.
        const auto areaMm2 = std::numbers::pi * cylinder.boreMm * cylinder.boreMm * 0.25;
        const auto clearanceCc = areaMm2 * cylinder.strokeMm / 1'000.0 / (ratio - 1.0);
        const auto deckClearanceMm = (clearanceCc - cylinder.headChamberVolumeCc + cylinder.pistonCrownVolumeCc)
                * 1'000.0 / areaMm2
            - cylinder.headGasketThicknessMm;
        if (deckClearanceMm + cylinder.headGasketThicknessMm < 0.0)
            return "The piston would rise past the head gasket: this chamber cannot reach that ratio.";
        cylinder.deckHeightMm = deckClearanceMm + cylinder.strokeMm * 0.5 + cylinder.connectingRodMm
            + cylinder.compressionHeightMm;
    }
    config = std::move(edited);
    return {};
}

std::optional<double> connectingRodLength(const EngineConfig& config) {
    if (config.cylinders.empty()) return std::nullopt;
    const auto& first = config.cylinders.front();
    for (const auto& cylinder : config.cylinders)
        if (cylinder.connectingRodType != ConnectingRodType::conventional
            || cylinder.connectingRodMm != first.connectingRodMm)
            return std::nullopt;
    return first.connectingRodMm;
}

std::string resizeConnectingRods(EngineConfig& config, double rodMm) {
    if (config.cycle == EngineCycle::rotary) return "A rotary has no connecting rods.";
    if (!connectingRodLength(config))
        return "The cylinders do not share one conventional connecting rod.";
    if (!std::isfinite(rodMm) || rodMm > maximumConnectingRodMm)
        return "The connecting rod must be at most 5,000 mm.";
    for (const auto& cylinder : config.cylinders)
        if (rodMm < 1.2 * cylinder.strokeMm)
            return "The connecting rod must be at least 1.2 times the stroke.";
    for (auto& cylinder : config.cylinders) {
        // Same piston-to-deck clearance at TDC, so the same chamber.
        if (cylinder.headChamberVolumeCc > 0.0)
            cylinder.deckHeightMm += rodMm - cylinder.connectingRodMm;
        cylinder.connectingRodMm = rodMm;
    }
    return {};
}

double exhaustValveDiameterMm(const CylinderConfig& cylinder) noexcept {
    if (cylinder.exhaustValveDiameterMm > 0.0) return cylinder.exhaustValveDiameterMm;
    return defaultValveDiameterMm(cylinder.boreMm, cylinder.exhaustValveCount, false);
}

namespace {
// All of a cylinder's exhaust valves' heads, as one round hole: the valve's
// diameter times the root of their count (1 to 4, as EngineSimulator counts).
double exhaustValvesDiameterMm(const CylinderConfig& cylinder) noexcept {
    return exhaustValveDiameterMm(cylinder)
        * std::sqrt(static_cast<double>(std::clamp(cylinder.exhaustValveCount, 1U, 4U)));
}
} // namespace

double exhaustPortHeadAreaFraction(const CamshaftConfig& cams, const CylinderConfig& cylinder) noexcept {
    if (cams.exhaustPortDiameterMm > 0.0) {
        const auto valves = exhaustValvesDiameterMm(cylinder);
        return cams.exhaustPortDiameterMm * cams.exhaustPortDiameterMm / (valves * valves);
    }
    return cams.exhaustPortHeadAreaFraction > 0.0 ? cams.exhaustPortHeadAreaFraction
                                                  : defaultExhaustPortHeadAreaFraction;
}

double cylinderExhaustPortDiameterMm(const CamshaftConfig& cams, const CylinderConfig& cylinder) noexcept {
    return cams.exhaustPortDiameterMm > 0.0
        ? cams.exhaustPortDiameterMm
        : exhaustValvesDiameterMm(cylinder) * std::sqrt(exhaustPortHeadAreaFraction(cams, cylinder));
}

std::optional<double> exhaustPortDiameterMm(const EngineConfig& config) {
    if (config.cycle == EngineCycle::twoStroke || config.cylinders.empty()) return std::nullopt;
    const auto portOf = [&config](const CylinderConfig& cylinder) {
        return cylinderExhaustPortDiameterMm(camshaftOfCylinder(config, cylinder), cylinder);
    };
    const auto port = portOf(config.cylinders.front());
    for (const auto& cylinder : config.cylinders)
        if (portOf(cylinder) != port) return std::nullopt;
    return port;
}

std::string setExhaustPortDiameterMm(EngineConfig& config, double diameterMm) {
    if (config.cycle == EngineCycle::twoStroke)
        return "A two-stroke's exhaust port is a window in the liner: set its width and timing on the port.";
    if (!exhaustPortDiameterMm(config))
        return "The cylinders' exhaust valves or ports differ: give them one valve diameter first.";
    const auto valves = exhaustValvesDiameterMm(config.cylinders.front());
    const auto fraction = std::isfinite(diameterMm) && diameterMm > 0.0 ? std::pow(diameterMm / valves, 2.0) : 0.0;
    if (!(fraction >= 0.2 && fraction <= 1.2))
        return "With these exhaust valves the port is "
            + std::to_string(static_cast<int>(std::ceil(valves * std::sqrt(0.2)))) + " to "
            + std::to_string(static_cast<int>(std::floor(valves * std::sqrt(1.2)))) + " mm.";
    config.camshafts.exhaustPortDiameterMm = diameterMm;
    for (auto& bank : config.banks) bank.camshafts.exhaustPortDiameterMm = diameterMm;
    return {};
}

} // namespace enginelab
