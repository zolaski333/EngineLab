#pragma once

#include <enginelab/events/CylinderPressureSample.hpp>
#include <enginelab/events/ExhaustAcousticSample.hpp>
#include <enginelab/foundation/SizedArray.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace enginelab {

/** The structural excitation of every cylinder of the engine, joined from
 *  the chunks of one substep. Its lanes are sized once, at engine load. */
struct StructuralExcitationFrame final {
    SizedArray<float> gasForceN;
    SizedArray<float> inertiaForceN;
    SizedArray<float> bearingReactionForceN;
    SizedArray<float> sideThrustForceN;
    SizedArray<float> crankReactionTorqueNm;
    std::size_t cylinderCount { 0 };

    /** Allocates: engine load. */
    void sizeFor(std::size_t lanes) {
        gasForceN.resize(lanes);
        inertiaForceN.resize(lanes);
        bearingReactionForceN.resize(lanes);
        sideThrustForceN.resize(lanes);
        crankReactionTorqueNm.resize(lanes);
        cylinderCount = 0;
    }
    void clear() noexcept {
        gasForceN.fill(0.0F);
        inertiaForceN.fill(0.0F);
        bearingReactionForceN.fill(0.0F);
        sideThrustForceN.fill(0.0F);
        crankReactionTorqueNm.fill(0.0F);
        cylinderCount = 0;
    }
};

namespace telemetry_detail {
/** Copies the lanes a chunk carries into the frame's lanes from `first`. */
template <typename Lanes, typename Values>
void copyLanes(Lanes& frame, const Values& chunk, std::size_t first) noexcept {
    if (first >= frame.size()) return;
    const auto count = std::min(chunk.size(), frame.size() - first);
    std::copy_n(chunk.begin(), count, frame.begin() + static_cast<std::ptrdiff_t>(first));
}
} // namespace telemetry_detail

/** Every cylinder, intake path and outlet of one substep's
 *  CylinderPressureSample chunks: what the audio thread reads. Field names
 *  are the sample's, so the reading code is the same. */
struct CylinderPressureFrame final {
    double timeSeconds { 0.0 };
    float mechanicalSamplingFrequencyHz { 0.0F };
    SizedArray<float> pressureBar;
    SizedArray<float> exhaustRunnerPressureKpa;
    SizedArray<float> exhaustMassFlowKgPerSecond;
    SizedArray<float> exhaustPortDensityKgPerM3;
    SizedArray<float> exhaustPortSpeedOfSoundMps;
    SizedArray<float> exhaustAcousticMassFlowKgPerSecond;
    SizedArray<float> exhaustValveConductanceAreaM2;
    SizedArray<float> intakeMassFlowKgPerSecond;
    SizedArray<float> intakeRunnerPressureKpa;
    SizedArray<float> intakeRunnerDensityKgPerM3;
    SizedArray<float> intakeRunnerSpeedOfSoundMps;
    SizedArray<float> intakeValveConductanceAreaM2;
    SizedArray<std::uint8_t> intakePathIndex;
    SizedArray<float> intakeThrottleConductanceAreaM2;
    std::size_t intakePathCount { 0 };
    SizedArray<float> exhaustFlowMgPerCycle;
    SizedArray<float> exhaustValveOpening;
    SizedArray<std::uint8_t> exhaustPathIndex;
    SizedArray<std::uint8_t> thermoacousticBoundaryValid;
    SizedArray<float> exhaustOutletVolumeFlowM3PerS;
    SizedArray<std::uint32_t> exhaustOutletNodeId;
    SizedArray<std::uint8_t> exhaustOutletPathIndex;
    std::size_t exhaustOutletCount { 0 };
    StructuralExcitationFrame structural;
    std::size_t cylinderCount { 0 };

    /** Lanes for `chunks` chunks: never fewer than one chunk holds, so an
     *  engine of up to 32 cylinders reads exactly the lanes it always did.
     *  Allocates: engine load. */
    void sizeForChunks(std::size_t chunks) {
        chunks = std::max<std::size_t>(chunks, 1);
        const auto cylinders = chunks * CylinderPressureSample::cylinderLanes;
        const auto intakePaths = chunks * CylinderPressureSample::intakePathLanes;
        const auto outlets = chunks * CylinderPressureSample::maximumExhaustOutlets;
        for (auto* lanes : { &pressureBar, &exhaustRunnerPressureKpa, &exhaustMassFlowKgPerSecond,
                 &exhaustPortDensityKgPerM3, &exhaustPortSpeedOfSoundMps,
                 &exhaustAcousticMassFlowKgPerSecond, &exhaustValveConductanceAreaM2,
                 &intakeMassFlowKgPerSecond, &intakeRunnerPressureKpa, &intakeRunnerDensityKgPerM3,
                 &intakeRunnerSpeedOfSoundMps, &intakeValveConductanceAreaM2,
                 &exhaustFlowMgPerCycle, &exhaustValveOpening })
            lanes->resize(cylinders);
        intakePathIndex.resize(cylinders);
        exhaustPathIndex.resize(cylinders);
        thermoacousticBoundaryValid.resize(cylinders);
        intakeThrottleConductanceAreaM2.resize(intakePaths);
        exhaustOutletVolumeFlowM3PerS.resize(outlets);
        exhaustOutletNodeId.resize(outlets);
        exhaustOutletPathIndex.resize(outlets);
        structural.sizeFor(cylinders);
        clear();
    }
    /** The chunks the lanes hold. */
    [[nodiscard]] std::size_t chunkCapacity() const noexcept {
        return pressureBar.size() / CylinderPressureSample::cylinderLanes;
    }
    void clear() noexcept {
        timeSeconds = 0.0;
        mechanicalSamplingFrequencyHz = 0.0F;
        for (auto* lanes : { &pressureBar, &exhaustRunnerPressureKpa, &exhaustMassFlowKgPerSecond,
                 &exhaustPortDensityKgPerM3, &exhaustPortSpeedOfSoundMps,
                 &exhaustAcousticMassFlowKgPerSecond, &exhaustValveConductanceAreaM2,
                 &intakeMassFlowKgPerSecond, &intakeRunnerPressureKpa, &intakeRunnerDensityKgPerM3,
                 &intakeRunnerSpeedOfSoundMps, &intakeValveConductanceAreaM2,
                 &exhaustFlowMgPerCycle, &exhaustValveOpening, &intakeThrottleConductanceAreaM2,
                 &exhaustOutletVolumeFlowM3PerS })
            lanes->fill(0.0F);
        intakePathIndex.fill(0U);
        exhaustPathIndex.fill(0U);
        thermoacousticBoundaryValid.fill(0U);
        exhaustOutletNodeId.fill(0U);
        exhaustOutletPathIndex.fill(0U);
        intakePathCount = exhaustOutletCount = cylinderCount = 0;
        structural.clear();
    }
    /** Copies one chunk's lanes in place. */
    void merge(const CylinderPressureSample& chunk) noexcept {
        using telemetry_detail::copyLanes;
        timeSeconds = chunk.timeSeconds;
        mechanicalSamplingFrequencyHz = chunk.mechanicalSamplingFrequencyHz;
        const auto cylinder = chunk.chunkIndex * CylinderPressureSample::cylinderLanes;
        const auto intake = chunk.chunkIndex * CylinderPressureSample::intakePathLanes;
        const auto outlet = chunk.chunkIndex * CylinderPressureSample::maximumExhaustOutlets;
        copyLanes(pressureBar, chunk.pressureBar, cylinder);
        copyLanes(exhaustRunnerPressureKpa, chunk.exhaustRunnerPressureKpa, cylinder);
        copyLanes(exhaustMassFlowKgPerSecond, chunk.exhaustMassFlowKgPerSecond, cylinder);
        copyLanes(exhaustPortDensityKgPerM3, chunk.exhaustPortDensityKgPerM3, cylinder);
        copyLanes(exhaustPortSpeedOfSoundMps, chunk.exhaustPortSpeedOfSoundMps, cylinder);
        copyLanes(exhaustAcousticMassFlowKgPerSecond, chunk.exhaustAcousticMassFlowKgPerSecond, cylinder);
        copyLanes(exhaustValveConductanceAreaM2, chunk.exhaustValveConductanceAreaM2, cylinder);
        copyLanes(intakeMassFlowKgPerSecond, chunk.intakeMassFlowKgPerSecond, cylinder);
        copyLanes(intakeRunnerPressureKpa, chunk.intakeRunnerPressureKpa, cylinder);
        copyLanes(intakeRunnerDensityKgPerM3, chunk.intakeRunnerDensityKgPerM3, cylinder);
        copyLanes(intakeRunnerSpeedOfSoundMps, chunk.intakeRunnerSpeedOfSoundMps, cylinder);
        copyLanes(intakeValveConductanceAreaM2, chunk.intakeValveConductanceAreaM2, cylinder);
        copyLanes(intakePathIndex, chunk.intakePathIndex, cylinder);
        copyLanes(intakeThrottleConductanceAreaM2, chunk.intakeThrottleConductanceAreaM2, intake);
        copyLanes(exhaustFlowMgPerCycle, chunk.exhaustFlowMgPerCycle, cylinder);
        copyLanes(exhaustValveOpening, chunk.exhaustValveOpening, cylinder);
        copyLanes(exhaustPathIndex, chunk.exhaustPathIndex, cylinder);
        copyLanes(thermoacousticBoundaryValid, chunk.thermoacousticBoundaryValid, cylinder);
        copyLanes(exhaustOutletVolumeFlowM3PerS, chunk.exhaustOutletVolumeFlowM3PerS, outlet);
        copyLanes(exhaustOutletNodeId, chunk.exhaustOutletNodeId, outlet);
        copyLanes(exhaustOutletPathIndex, chunk.exhaustOutletPathIndex, outlet);
        copyLanes(structural.gasForceN, chunk.structural.gasForceN, cylinder);
        copyLanes(structural.inertiaForceN, chunk.structural.inertiaForceN, cylinder);
        copyLanes(structural.bearingReactionForceN, chunk.structural.bearingReactionForceN, cylinder);
        copyLanes(structural.sideThrustForceN, chunk.structural.sideThrustForceN, cylinder);
        copyLanes(structural.crankReactionTorqueNm, chunk.structural.crankReactionTorqueNm, cylinder);
        // The engine's counts, held to the lanes this frame has.
        cylinderCount = std::min(chunk.cylinderCount, pressureBar.size());
        structural.cylinderCount = std::min(chunk.structural.cylinderCount, pressureBar.size());
        intakePathCount = std::min(chunk.intakePathCount, intakeThrottleConductanceAreaM2.size());
        exhaustOutletCount = std::min(chunk.exhaustOutletCount, exhaustOutletVolumeFlowM3PerS.size());
    }
};

/** Every duct and outlet of one coupling's ExhaustAcousticSample chunks. */
struct ExhaustAcousticFrame final {
    double timeSeconds { 0.0 };
    double couplingFrequencyHz { 0.0 };
    SizedArray<float> ductDensityKgPerM3;
    SizedArray<float> ductSpeedOfSoundMps;
    std::size_t ductCount { 0 };
    SizedArray<std::uint32_t> outletNodeId;
    SizedArray<std::uint8_t> outletPathIndex;
    SizedArray<float> outletMassFlowKgPerSecond;
    SizedArray<float> outletDensityKgPerM3;
    SizedArray<float> outletSpeedOfSoundMps;
    SizedArray<float> outletAreaM2;
    std::size_t outletCount { 0 };
    std::array<ExhaustReactionEvent, ExhaustAcousticSample::maximumReactionEvents> reactionEvents {};
    std::size_t reactionEventCount { 0 };
    std::size_t droppedReactionEventCount { 0 };

    /** Allocates: engine load. Never fewer lanes than one chunk. */
    void sizeForChunks(std::size_t chunks) {
        chunks = std::max<std::size_t>(chunks, 1);
        const auto ducts = chunks * ExhaustAcousticSample::maximumDucts;
        const auto outlets = chunks * ExhaustAcousticSample::maximumOutlets;
        ductDensityKgPerM3.resize(ducts);
        ductSpeedOfSoundMps.resize(ducts);
        outletNodeId.resize(outlets);
        outletPathIndex.resize(outlets);
        outletMassFlowKgPerSecond.resize(outlets);
        outletDensityKgPerM3.resize(outlets);
        outletSpeedOfSoundMps.resize(outlets);
        outletAreaM2.resize(outlets);
        clear();
    }
    [[nodiscard]] std::size_t chunkCapacity() const noexcept {
        return ductDensityKgPerM3.size() / ExhaustAcousticSample::maximumDucts;
    }
    void clear() noexcept {
        timeSeconds = couplingFrequencyHz = 0.0;
        ductDensityKgPerM3.fill(0.0F);
        ductSpeedOfSoundMps.fill(0.0F);
        outletNodeId.fill(0U);
        outletPathIndex.fill(0U);
        outletMassFlowKgPerSecond.fill(0.0F);
        outletDensityKgPerM3.fill(0.0F);
        outletSpeedOfSoundMps.fill(0.0F);
        outletAreaM2.fill(0.0F);
        reactionEvents.fill({});
        ductCount = outletCount = reactionEventCount = droppedReactionEventCount = 0;
    }
    void merge(const ExhaustAcousticSample& chunk) noexcept {
        using telemetry_detail::copyLanes;
        timeSeconds = chunk.timeSeconds;
        couplingFrequencyHz = chunk.couplingFrequencyHz;
        const auto duct = chunk.chunkIndex * ExhaustAcousticSample::maximumDucts;
        const auto outlet = chunk.chunkIndex * ExhaustAcousticSample::maximumOutlets;
        copyLanes(ductDensityKgPerM3, chunk.ductDensityKgPerM3, duct);
        copyLanes(ductSpeedOfSoundMps, chunk.ductSpeedOfSoundMps, duct);
        copyLanes(outletNodeId, chunk.outletNodeId, outlet);
        copyLanes(outletPathIndex, chunk.outletPathIndex, outlet);
        copyLanes(outletMassFlowKgPerSecond, chunk.outletMassFlowKgPerSecond, outlet);
        copyLanes(outletDensityKgPerM3, chunk.outletDensityKgPerM3, outlet);
        copyLanes(outletSpeedOfSoundMps, chunk.outletSpeedOfSoundMps, outlet);
        copyLanes(outletAreaM2, chunk.outletAreaM2, outlet);
        if (chunk.chunkIndex == 0) {
            reactionEvents = chunk.reactionEvents;
            reactionEventCount = chunk.reactionEventCount;
            droppedReactionEventCount = chunk.droppedReactionEventCount;
        }
        ductCount = std::min(chunk.ductCount, ductDensityKgPerM3.size());
        outletCount = std::min(chunk.outletCount, outletMassFlowKgPerSecond.size());
    }
};

/**
 * Joins the chunks a producer pushed for one substep (or coupling) into a
 * frame. pop() behaves as the queue's tryPop(): true with a whole frame in
 * `out`, false leaving `out` untouched. A one-chunk frame is merged straight
 * into `out` (the old single copy); a longer one is gathered in a staging
 * frame, then swapped in, which allocates nothing. A frame whose chunks are
 * not all there in order (a chunk the full queue refused) is dropped whole.
 * sizeForChunks() before the first pop: engine load.
 */
template <typename Frame, typename Chunk>
class TelemetryFrameReader final {
public:
    void sizeForChunks(std::size_t chunks) { staging_.sizeForChunks(chunks); reset(); }
    void reset() noexcept { expected_ = 0; }

    template <typename Queue>
    [[nodiscard]] bool pop(Queue& queue, Frame& out) noexcept {
        while (queue.tryPop(chunk_)) {
            if (chunk_.chunkCount <= 1) {
                expected_ = 0;
                out.merge(chunk_);
                return true;
            }
            if (chunk_.chunkIndex != expected_
                || (expected_ > 0 && chunk_.timeSeconds != staging_.timeSeconds)
                || chunk_.chunkCount > staging_.chunkCapacity()) {
                // Out of order or too wide for the lanes: drop what was
                // gathered and wait for the next frame's first chunk.
                expected_ = 0;
                if (chunk_.chunkIndex != 0 || chunk_.chunkCount > staging_.chunkCapacity()) continue;
            }
            staging_.merge(chunk_);
            if (++expected_ == chunk_.chunkCount) {
                expected_ = 0;
                std::swap(out, staging_);
                return true;
            }
        }
        return false;
    }

private:
    Frame staging_;
    Chunk chunk_ {};
    std::uint32_t expected_ { 0 };
};

using CylinderPressureFrameReader = TelemetryFrameReader<CylinderPressureFrame, CylinderPressureSample>;
using ExhaustAcousticFrameReader = TelemetryFrameReader<ExhaustAcousticFrame, ExhaustAcousticSample>;

} // namespace enginelab
