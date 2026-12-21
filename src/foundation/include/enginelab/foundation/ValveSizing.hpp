#pragma once

#include <enginelab/foundation/EngineTypes.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace enginelab {

/** What a valve keeps of a two-valve side's diameter when there are
 *  `valvesPerSide` of them: sqrt(2 / n) from three up, so n * d^2 stays a
 *  two-valve side's; 1 for one or two. The simulator's valve area applies it
 *  to its own two-valve ratio (EngineSimulator.cpp `effectiveValveAreaMm2`). */
[[nodiscard]] inline double multiValveShare(std::uint32_t valvesPerSide) noexcept {
    return valvesPerSide <= 2U ? 1.0 : std::sqrt(2.0 / static_cast<double>(valvesPerSide));
}

/**
 * A poppet valve's head diameter over the bore when the engine file writes
 * none, for `valvesPerSide` valves on that side (intake or exhaust). The one
 * rule the simulator, the designer, the app and the 3-D view share.
 *
 * One and two a side are Heywood's Table 6.1 (Internal Combustion Engine
 * Fundamentals, 1988, p. 222): 0.42-0.50 B intake and 0.34-0.43 B exhaust for
 * a two-valve head, 0.35-0.37 B and 0.28-0.32 B for a four-valve pent roof.
 * The simulator runs 0.50/0.41 and 0.40/0.34, the top of those bands.
 *
 * Beyond two a side the valves share out the same side of the bore: each
 * gets the head area of a two-valve side divided among them, d = d2 x
 * sqrt(2 / n). Checked on the three-intake heads of two production five-valve
 * engines: the VW/Audi 1.8T 20V (81 mm bore, 26.9 mm intakes: 0.332 B) and
 * the 1998 Yamaha YZF-R1 (74 mm, 23.0 mm: 0.311 B), against the rule's
 * 0.327 B. Before it, a third or fourth valve kept a two-valve side's
 * diameter and the side's head area grew 1.5 or 2 times. Three exhaust
 * valves and four a side have no production round-bore engine to check them
 * on: the same rule, carried further.
 */
[[nodiscard]] inline double defaultValveBoreRatio(std::uint32_t valvesPerSide, bool intake) noexcept {
    if (valvesPerSide == 1U) return intake ? 0.50 : 0.41;
    const auto pair = intake ? 0.40 : 0.34;
    if (valvesPerSide <= 2U) return pair;
    return pair * multiValveShare(valvesPerSide);
}

/** The valve diameter a bore and a valve count give when none is written:
 *  `defaultValveBoreRatio` times the bore, 12 to 80 mm. */
[[nodiscard]] inline double defaultValveDiameterMm(double boreMm, std::uint32_t valvesPerSide,
                                                   bool intake) noexcept {
    return std::clamp(boreMm * defaultValveBoreRatio(valvesPerSide, intake), 12.0, 80.0);
}

/** The intake valve diameter a cylinder runs: its own, else the default. */
[[nodiscard]] inline double intakeValveDiameterMm(const CylinderConfig& cylinder) noexcept {
    return cylinder.intakeValveDiameterMm > 0.0
        ? cylinder.intakeValveDiameterMm
        : defaultValveDiameterMm(cylinder.boreMm, cylinder.intakeValveCount, true);
}

} // namespace enginelab
