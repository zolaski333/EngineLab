#pragma once

#include <enginelab/render/EngineModel3D.hpp>

#include <vector>

namespace enginelab::render {

[[nodiscard]] EngineModel3D::GearboxKind gearboxKindOf(const TransmissionConfig& transmission, bool motorcycle) noexcept;

/** Where the gears and their collars stand along the box, from its start, mm:
    two gears to a collar, as real boxes have them; a dual clutch's even gears
    together at the clutches' end, on the hollow shaft, its odd ones beyond. */
struct GearStations final {
    std::vector<float> gearZ;
    std::vector<std::size_t> collarOf;
    /** Which way along Z each gear's collar slides to it, -1 or 1. */
    std::vector<float> slide;
    std::vector<float> collarZ;
    float span {};
};
[[nodiscard]] GearStations gearboxStations(EngineModel3D::GearboxKind kind, bool motorcycle, std::size_t gears, float bore);

} // namespace enginelab::render
