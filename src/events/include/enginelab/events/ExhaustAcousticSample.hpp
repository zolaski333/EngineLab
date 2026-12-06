#pragma once

#include <enginelab/events/ExhaustReactionEvent.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace enginelab {

/** One sparse exhaust-network coupling observation for realtime acoustics.
 *
 * Duct media, terminal flow and chemical heat release only change when the
 * finite-volume network advances. Keeping them out of CylinderPressureSample
 * avoids copying several kilobytes on every thermodynamic substep merely to
 * repeat the previous coupling state.
 */
struct ExhaustAcousticSample final {
    /** Duct and outlet lanes of one chunk. Like CylinderPressureSample, a
     *  network with more ducts or outlets publishes chunksFor() chunks per
     *  coupling, chunk k carrying ducts [64k, 64k+64) and outlets
     *  [32k, 32k+32); the reaction events ride on chunk 0 only. One chunk
     *  is what every network published before the chunks existed. */
    static constexpr std::size_t maximumDucts { 64 };
    static constexpr std::size_t maximumOutlets { 32 };
    static constexpr std::size_t maximumReactionEvents { 32 };
    [[nodiscard]] static constexpr std::size_t chunksFor(
        std::size_t ducts, std::size_t outlets) noexcept {
        const auto duct = ducts == 0 ? std::size_t { 1 } : (ducts + maximumDucts - 1) / maximumDucts;
        const auto outlet = outlets == 0 ? std::size_t { 1 } : (outlets + maximumOutlets - 1) / maximumOutlets;
        return duct > outlet ? duct : outlet;
    }

    double timeSeconds { 0.0 };
    double couplingFrequencyHz { 0.0 };

    std::array<float, maximumDucts> ductDensityKgPerM3 {};
    std::array<float, maximumDucts> ductSpeedOfSoundMps {};
    std::size_t ductCount { 0 };

    std::array<std::uint32_t, maximumOutlets> outletNodeId {};
    std::array<std::uint8_t, maximumOutlets> outletPathIndex {};
    std::array<float, maximumOutlets> outletMassFlowKgPerSecond {};
    std::array<float, maximumOutlets> outletDensityKgPerM3 {};
    std::array<float, maximumOutlets> outletSpeedOfSoundMps {};
    std::array<float, maximumOutlets> outletAreaM2 {};
    std::size_t outletCount { 0 };

    std::array<ExhaustReactionEvent, maximumReactionEvents> reactionEvents {};
    std::size_t reactionEventCount { 0 };
    std::size_t droppedReactionEventCount { 0 };
    /** Which chunk of the coupling this is, of how many. The counts
     *  (ductCount, outletCount) are the network's, the same in every chunk. */
    std::uint32_t chunkIndex { 0 };
    std::uint32_t chunkCount { 1 };
};

} // namespace enginelab
