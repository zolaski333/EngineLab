#pragma once

#include <array>
#include <cstddef>

namespace enginelab {

/** Instantaneous forces transmitted from the cylinders to the engine structure.
 *
 * Every entry is evaluated on the mechanical solver substep. Gas and inertia
 * are kept separate so a head mode can be driven by chamber loading while a
 * block/bearing mode can use their signed resultant without reconstructing it
 * from audio-rate heuristics.
 */
struct StructuralExcitationSample final {
    /** Cylinder lanes of one chunk (CylinderPressureSample). */
    static constexpr std::size_t cylinderLanes = 32;
    std::array<float, cylinderLanes> gasForceN {};
    std::array<float, cylinderLanes> inertiaForceN {};
    std::array<float, cylinderLanes> bearingReactionForceN {};
    std::array<float, cylinderLanes> sideThrustForceN {};
    std::array<float, cylinderLanes> crankReactionTorqueNm {};
    std::size_t cylinderCount { 0 };
};

} // namespace enginelab
