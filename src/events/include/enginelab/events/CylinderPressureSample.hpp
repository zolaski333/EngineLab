#pragma once

#include <enginelab/events/StructuralExcitationSample.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace enginelab {

/** One thermodynamic-substep snapshot consumed by the realtime audio path.
 *
 * It is one CHUNK of the substep: 32 cylinder lanes, 8 intake-path lanes and
 * 16 outlet lanes, a fixed size the lock-free queue copies whole. An engine
 * with more cylinders, intake paths or outlets publishes chunksFor() chunks
 * per substep, back to back, and the reader (CylinderPressureFrameReader)
 * joins them: chunk k carries cylinders [32k, 32k+32), intake paths [8k, 8k+8)
 * and outlets [16k, 16k+16). Every engine up to those counts publishes one
 * chunk, exactly what it published before the chunks existed. The counts
 * (cylinderCount, intakePathCount, exhaustOutletCount) are the engine's,
 * the same in every chunk. */
struct CylinderPressureSample final {
    static constexpr std::size_t cylinderLanes = 32;
    static constexpr std::size_t intakePathLanes = 8;
    /** Outlet lanes of one chunk (the name predates the chunks). */
    static constexpr std::size_t maximumExhaustOutlets = 16;
    [[nodiscard]] static constexpr std::size_t chunksFor(
        std::size_t cylinders, std::size_t intakePaths, std::size_t outlets) noexcept {
        const auto chunks = [](std::size_t count, std::size_t lanes) {
            return count == 0 ? std::size_t { 1 } : (count + lanes - 1) / lanes;
        };
        auto result = chunks(cylinders, cylinderLanes);
        if (chunks(intakePaths, intakePathLanes) > result) result = chunks(intakePaths, intakePathLanes);
        if (chunks(outlets, maximumExhaustOutlets) > result) result = chunks(outlets, maximumExhaustOutlets);
        return result;
    }
    double timeSeconds { 0.0 };
    /** Physical cadence of the mechanical substep that produced this sample.
     *
     * This is simulation time, not the wall-clock spacing assigned later by
     * EngineRuntime. A late producer frame may insert a wall-time gap without
     * changing the solver bandwidth; audio reconstruction must therefore tune
     * from this field rather than from adjacent publication timestamps. Zero
     * retains timestamp-derived compatibility for synthetic/legacy producers. */
    float mechanicalSamplingFrequencyHz { 0.0F };
    std::array<float, cylinderLanes> pressureBar {};
    std::array<float, cylinderLanes> exhaustRunnerPressureKpa {};
    /** Signed instantaneous valve mass flow; positive cylinder -> exhaust.
     *
     * Recomputed from the live cylinder state on every mechanical substep, so
     * it carries valve-plane detail the network state does not. Use it for mass
     * accounting and thermodynamics. It must NOT be paired with the fields below
     * to form an acoustic characteristic: it does not share their cadence.
     */
    std::array<float, cylinderLanes> exhaustMassFlowKgPerSecond {};
    /** Local runner state defining the linear acoustic characteristic.
     *
     * Every field in this group is reconstructed from the same pair of exhaust
     * network knots with the same interpolation phase, so they describe one
     * consistent instant of one field. A characteristic split p' +- Zc*U' is
     * only meaningful across quantities from this group.
     */
    std::array<float, cylinderLanes> exhaustPortDensityKgPerM3 {};
    std::array<float, cylinderLanes> exhaustPortSpeedOfSoundMps {};
    /** Network-consistent port mass flow, in the group above.
     *
     * This is the acoustic partner of exhaustRunnerPressureKpa. It exists
     * separately from exhaustMassFlowKgPerSecond because the two answer
     * different questions: this one is "what flow does the reconstructed network
     * state imply at this instant", which is what the characteristic split
     * needs, while the other is "what flow is the valve actually passing right
     * now", which is what mass balance needs. Pairing the instantaneous flow
     * with an interpolated pressure mixes two different network states; the
     * residual ramps across each coupling interval and resets at every flush,
     * which is a sawtooth clocked at the coupling rate whose harmonics land far
     * above the coupling Nyquist as audible images.
     */
    std::array<float, cylinderLanes> exhaustAcousticMassFlowKgPerSecond {};
    /** Valve curtain area multiplied by its discharge coefficient. */
    std::array<float, cylinderLanes> exhaustValveConductanceAreaM2 {};
    /** Signed instantaneous intake-valve flow; positive runner -> cylinder. */
    std::array<float, cylinderLanes> intakeMassFlowKgPerSecond {};
    std::array<float, cylinderLanes> intakeRunnerPressureKpa {};
    std::array<float, cylinderLanes> intakeRunnerDensityKgPerM3 {};
    std::array<float, cylinderLanes> intakeRunnerSpeedOfSoundMps {};
    std::array<float, cylinderLanes> intakeValveConductanceAreaM2 {};
    std::array<std::uint8_t, cylinderLanes> intakePathIndex {};
    /** Effective throttle conductance actually used by the gas solver. */
    std::array<float, intakePathLanes> intakeThrottleConductanceAreaM2 {};
    std::size_t intakePathCount { 0 };
    std::array<float, cylinderLanes> exhaustFlowMgPerCycle {};
    /** Normalised exhaust-valve opening used by the acoustic port reflection. */
    std::array<float, cylinderLanes> exhaustValveOpening {};
    /** Index of the acoustic exhaust path fed by each cylinder. */
    std::array<std::uint8_t, cylinderLanes> exhaustPathIndex {};
    /** 1 only when all SI thermoacoustic boundary fields above are valid. */
    std::array<std::uint8_t, cylinderLanes> thermoacousticBoundaryValid {};
    /** Each exhaust outlet's volume flow out of the gas solver's mouth over
     *  its latest coupling interval, m3/s, positive leaving, with the graph
     *  node and path that name it in the audio network. It is the solver's
     *  own radiated monopole: AcousticExhaustNetwork::setOutletSolverLowBand
     *  takes the low band of the far field from it. */
    std::array<float, maximumExhaustOutlets> exhaustOutletVolumeFlowM3PerS {};
    std::array<std::uint32_t, maximumExhaustOutlets> exhaustOutletNodeId {};
    std::array<std::uint8_t, maximumExhaustOutlets> exhaustOutletPathIndex {};
    std::size_t exhaustOutletCount { 0 };
    /** Structure-borne excitation sampled on the same mechanical substep. */
    StructuralExcitationSample structural;
    std::size_t cylinderCount { 0 };
    /** Which chunk of the substep this is, of how many (see above). */
    std::uint32_t chunkIndex { 0 };
    std::uint32_t chunkCount { 1 };
};

} // namespace enginelab
