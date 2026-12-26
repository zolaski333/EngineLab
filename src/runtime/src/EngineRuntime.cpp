#include <enginelab/runtime/EngineRuntime.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/runtime/MonotonicPublicationTimeline.hpp>
#include <enginelab/foundation/ThreadScheduling.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <numbers>
#include <stdexcept>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#include <sched.h>
#endif

namespace enginelab {
namespace {
/** A dyno cell's fan in front of the engine (about 43 km/h); it cools an
 * engine whose temperatures are not regulated. */
constexpr double dynoCellFanAirSpeedMps = 12.0;

/** Highest speed a swept bench run is allowed to sample.
 *
 * The sweep used to step to `redlineRpm` inclusive, so its last point or two
 * sat on the latched rev limiter -- where a cut spark zeroes the published
 * combustion efficiency and the torque reading becomes an artefact rather than
 * a measurement (physics-audit.md in the archive/docs-2026-09 tag records a Merlin row of 351 Nm one step
 * after 2521 Nm). Both offline WOT instruments already stop at 0.95 of the
 * lower of the two limits; the bench the application drives did not, and its
 * curves collapsed at the top for that reason alone. A percentage margin is
 * insufficient on low-speed engines because the ECU's soft-cut band is an
 * absolute 220 rpm; retain one 50 rpm acquisition bin beyond that band. */
[[nodiscard]] double sweepCeilingRpm(const EngineConfig& config,
                                     double appliedRevLimitRpm) noexcept {
    // Untuned, the bench stops under the lower of the redline and the
    // limiter, as validated. A tuned limiter is the one the user asked the
    // bench to reach, above or below the redline.
    const auto limiterRpm = appliedRevLimitRpm > 0.0
        ? appliedRevLimitRpm : config.ignition.revLimitRpm;
    const auto physicalLimitRpm = limiterRpm != config.ignition.revLimitRpm
        ? limiterRpm : std::min(config.redlineRpm, limiterRpm);
    return std::max(500.0, std::min(
        0.95 * physicalLimitRpm, limiterRpm - 300.0));
}

[[nodiscard]] double sweepEntryRpm(const EngineConfig& config,
                                   double appliedRevLimitRpm) noexcept {
    const auto lowCylinderEntry = config.cylinders.size() <= 2U
        ? 1'800.0 : 0.0;
    return std::min(sweepCeilingRpm(config, appliedRevLimitRpm),
        std::max({ 1'000.0, config.idleRpm + 400.0,
                   lowCylinderEntry }));
}

[[nodiscard]] double moveTowards(
    double current, double target, double maximumDelta) noexcept {
    if (current < target)
        return std::min(target, current + maximumDelta);
    return std::max(target, current - maximumDelta);
}

[[nodiscard]] double interpolate(double left, double right,
                                 double fraction) noexcept {
    return left + (right - left) * std::clamp(fraction, 0.0, 1.0);
}

[[nodiscard]] DynoCycleTelemetry dynoTelemetry(
    const EngineState& state) noexcept {
    return {
        state.airFuelRatio,
        state.coolantTemperatureC,
        state.exhaustTemperatureC,
        state.ignitionAdvanceDegrees,
        state.targetAirFuelRatio,
        state.volumetricEfficiency,
        state.fuelFlowGramsPerSecond,
        state.manifoldPressureKpa,
        state.exhaustBackPressureKpa,
        state.oilTemperatureC,
        state.oilPressureKpa,
        state.airFlowGramsPerSecond,
        state.lambda,
        state.brakeSpecificFuelConsumptionGPerKwh,
        state.airFuelRatioValid,
    };
}

[[nodiscard]] DynoCycleTelemetry interpolateTelemetry(
    const DynoCycleTelemetry& left, const DynoCycleTelemetry& right,
    double fraction) noexcept {
    return {
        interpolate(left.airFuelRatio, right.airFuelRatio, fraction),
        interpolate(left.coolantTemperatureC, right.coolantTemperatureC, fraction),
        interpolate(left.exhaustTemperatureC, right.exhaustTemperatureC, fraction),
        interpolate(left.ignitionAdvanceDegrees, right.ignitionAdvanceDegrees, fraction),
        interpolate(left.targetAirFuelRatio, right.targetAirFuelRatio, fraction),
        interpolate(left.volumetricEfficiency, right.volumetricEfficiency, fraction),
        interpolate(left.fuelFlowGramsPerSecond, right.fuelFlowGramsPerSecond, fraction),
        interpolate(left.manifoldPressureKpa, right.manifoldPressureKpa, fraction),
        interpolate(left.exhaustPressureKpa, right.exhaustPressureKpa, fraction),
        interpolate(left.oilTemperatureC, right.oilTemperatureC, fraction),
        interpolate(left.oilPressureKpa, right.oilPressureKpa, fraction),
        interpolate(left.airFlowGramsPerSecond, right.airFlowGramsPerSecond, fraction),
        interpolate(left.lambda, right.lambda, fraction),
        interpolate(left.brakeSpecificFuelConsumptionGPerKwh,
                    right.brakeSpecificFuelConsumptionGPerKwh, fraction),
        left.airFuelRatioValid && right.airFuelRatioValid,
    };
}

[[nodiscard]] DynoWindowEstimate interpolateEstimate(
    const DynoWindowEstimate& left, const DynoWindowEstimate& right,
    double fraction, double meanRpm) noexcept {
    DynoWindowEstimate result = right;
    result.firstCycleId = right.firstCycleId;
    result.lastCycleId = right.lastCycleId;
    result.cycleCount = right.cycleCount;
    result.durationSeconds = interpolate(
        left.durationSeconds, right.durationSeconds, fraction);
    result.brakeWorkJoules = interpolate(
        left.brakeWorkJoules, right.brakeWorkJoules, fraction);
    result.integratedCrankRadians = interpolate(
        left.integratedCrankRadians, right.integratedCrankRadians, fraction);
    result.meanRpm = meanRpm;
    result.minRpm = interpolate(left.minRpm, right.minRpm, fraction);
    result.maxRpm = interpolate(left.maxRpm, right.maxRpm, fraction);
    result.meanTorqueNm = interpolate(
        left.meanTorqueNm, right.meanTorqueNm, fraction);
    result.meanPowerKw = interpolate(
        left.meanPowerKw, right.meanPowerKw, fraction);
    result.torqueVarianceNm2 = interpolate(
        left.torqueVarianceNm2, right.torqueVarianceNm2, fraction);
    result.meanTelemetry = interpolateTelemetry(
        left.meanTelemetry, right.meanTelemetry, fraction);
    result.continuous = left.continuous && right.continuous;
    result.capacityLimited = left.capacityLimited || right.capacityLimited;
    return result;
}

[[nodiscard]] double atmosphericCorrection(const EngineConfig& config) noexcept {
    return std::clamp(
        (99.0 / config.ambientPressureKpa)
            * std::sqrt((config.ambientTemperatureC + 273.15) / 298.15),
        0.80, 1.20);
}

[[nodiscard]] DynoPoint makeDynoPoint(
    const EngineConfig& config, const DynoWindowEstimate& estimate,
    double coordinateRpm, bool fixedBin) noexcept {
    DynoPoint point;
    point.rpm = coordinateRpm;
    point.torqueNm = estimate.meanTorqueNm;
    // A fixed RPM bin has one exact abscissa. Interpolating torque and power
    // independently violates P=T*omega and creates a visible one-point kink.
    point.powerKw = fixedBin
        ? point.torqueNm * coordinateRpm * 2.0 * std::numbers::pi
            / 60.0 / 1'000.0
        : estimate.meanPowerKw;
    point.airFuelRatio = estimate.meanTelemetry.airFuelRatio;
    point.coolantTemperatureC = estimate.meanTelemetry.coolantTemperatureC;
    point.exhaustTemperatureC = estimate.meanTelemetry.exhaustTemperatureC;
    point.ignitionAdvanceDegrees = estimate.meanTelemetry.ignitionAdvanceDegrees;
    point.atmosphericCorrectionFactor = atmosphericCorrection(config);
    point.correctedTorqueNm = point.torqueNm
        * point.atmosphericCorrectionFactor;
    point.correctedPowerKw = fixedBin
        ? point.correctedTorqueNm * coordinateRpm
            * 2.0 * std::numbers::pi / 60.0 / 1'000.0
        : point.powerKw * point.atmosphericCorrectionFactor;
    point.targetAirFuelRatio = estimate.meanTelemetry.targetAirFuelRatio;
    point.volumetricEfficiency = estimate.meanTelemetry.volumetricEfficiency;
    point.fuelFlowGramsPerSecond = estimate.meanTelemetry.fuelFlowGramsPerSecond;
    point.manifoldPressureKpa = estimate.meanTelemetry.manifoldPressureKpa;
    point.exhaustPressureKpa = estimate.meanTelemetry.exhaustPressureKpa;
    point.oilTemperatureC = estimate.meanTelemetry.oilTemperatureC;
    point.oilPressureKpa = estimate.meanTelemetry.oilPressureKpa;
    point.airFlowGramsPerSecond = estimate.meanTelemetry.airFlowGramsPerSecond;
    point.lambda = estimate.meanTelemetry.lambda;
    point.brakeSpecificFuelConsumptionGPerKwh =
        estimate.meanTelemetry.brakeSpecificFuelConsumptionGPerKwh;
    point.binRpm = fixedBin ? coordinateRpm : 0.0;
    point.windowMeanRpm = estimate.meanRpm;
    point.windowMinimumRpm = estimate.minRpm;
    point.windowMaximumRpm = estimate.maxRpm;
    point.windowDurationSeconds = estimate.durationSeconds;
    point.torqueVarianceNm2 = estimate.torqueVarianceNm2;
    point.firstCycleId = estimate.firstCycleId;
    point.lastCycleId = estimate.lastCycleId;
    point.acceptedCycleCount = static_cast<std::uint32_t>(
        std::min<std::size_t>(estimate.cycleCount,
            std::numeric_limits<std::uint32_t>::max()));
    point.qualityReasons = 0U;
    point.valid = estimate.quality == DynoEstimateQuality::ready
        && estimate.continuous && !estimate.capacityLimited;
    point.airFuelRatioValid = estimate.meanTelemetry.airFuelRatioValid;
    return point;
}

[[nodiscard]] EngineConfig normalised(EngineConfig config) {
    normaliseEngineConfig(config);
    return config;
}

[[nodiscard]] std::size_t exhaustPathIndexFor(const EngineConfig& config,
                                              const CylinderConfig& cylinder) noexcept {
    const auto path = std::find_if(config.exhaustPaths.begin(), config.exhaustPaths.end(),
        [&cylinder](const ExhaustPathConfig& item) {
            return std::find(item.cylinderIds.begin(), item.cylinderIds.end(), cylinder.id)
                != item.cylinderIds.end();
        });
    return path != config.exhaustPaths.end()
        ? static_cast<std::size_t>(std::distance(config.exhaustPaths.begin(), path)) : 0U;
}

[[nodiscard]] const ExhaustConfig& exhaustGeometryAt(const EngineConfig& config,
                                                     std::size_t pathIndex) noexcept {
    return pathIndex < config.exhaustPaths.size()
        ? config.exhaustPaths[pathIndex].geometry : config.exhaust;
}

[[nodiscard]] double circularAreaM2(double diameterMm) noexcept {
    const auto radiusM = std::max(1.0, diameterMm) * 0.0005;
    return std::numbers::pi * radiusM * radiusM;
}
}

void publishAudioFrame(RealtimeAudioState& state, const EngineState& engineState,
                       const AudioFramePublication& context) noexcept {
    const auto paused = context.paused;
    state.rpm.store(paused ? 0.0F : static_cast<float>(engineState.rpm), std::memory_order_relaxed);
    state.throttle.store(paused ? 0.0F : static_cast<float>(engineState.throttle),
                         std::memory_order_relaxed);
    state.load.store(static_cast<float>(std::max(engineState.load,
        std::clamp(context.drivelineLoad, 0.0, 1.0))), std::memory_order_relaxed);
    state.manifoldPressureKpa.store(static_cast<float>(engineState.manifoldPressureKpa),
                                    std::memory_order_relaxed);
    state.exhaustPressureKpa.store(static_cast<float>(engineState.exhaustPressureKpa),
                                   std::memory_order_relaxed);
    state.exhaustFlowGramsPerSecond.store(static_cast<float>(engineState.exhaustFlowGramsPerSecond),
                                          std::memory_order_relaxed);
    state.exhaustTemperatureC.store(static_cast<float>(std::clamp(
        engineState.exhaustTemperatureC, -50.0, 1'800.0)), std::memory_order_relaxed);
    state.boostPressureRatio.store(static_cast<float>(engineState.boostPressureRatio),
                                   std::memory_order_relaxed);
    state.mechanicalStress.store(static_cast<float>(std::clamp(
        engineState.peakPistonAccelerationG / 7'000.0, 0.0, 1.0)), std::memory_order_relaxed);
    state.peakPistonAccelerationG.store(static_cast<float>(std::max(0.0,
        engineState.peakPistonAccelerationG)), std::memory_order_relaxed);
    state.forcedInductionShaftRpm.store(static_cast<float>(std::max(0.0,
        engineState.forcedInductionShaftSpeedRpm)), std::memory_order_relaxed);
    state.wastegateOpening.store(static_cast<float>(std::clamp(
        engineState.wastegateOpening, 0.0, 1.0)), std::memory_order_relaxed);
    state.exhaustValveOpening.store(static_cast<float>(std::clamp(
        engineState.exhaustValveOpening, 0.0, 1.0)), std::memory_order_relaxed);
    state.vehicleSpeedMps.store(std::isfinite(engineState.vehicleSpeedMps)
        ? static_cast<float>(engineState.vehicleSpeedMps) : 0.0F, std::memory_order_relaxed);
    state.passByPhase.store(static_cast<int>(engineState.passByPhase), std::memory_order_relaxed);
    state.passByPositionM.store(std::isfinite(engineState.passByPositionM)
        ? static_cast<float>(engineState.passByPositionM) : 0.0F, std::memory_order_relaxed);
    state.passBySoundGain.store(std::isfinite(engineState.passBySoundGain)
        ? static_cast<float>(std::clamp(engineState.passBySoundGain, 0.0, 1.0)) : 1.0F, std::memory_order_relaxed);
    constexpr double referenceTemperatureK = 288.15;
    constexpr double referencePressureKpa = 101.325;
    // SAE-style compressor corrected flow is referenced at the compressor
    // inlet, not at the boosted manifold. A venting bypass still traverses the
    // compressor and is therefore part of its actual throughput.
    const auto inletTemperatureK = std::max(150.0,
        static_cast<double>(state.ambientTemperatureC.load(
            std::memory_order_relaxed)) + 273.15);
    const auto inletPressureKpa = std::max(1.0,
        static_cast<double>(state.ambientPressureKpa.load(
            std::memory_order_relaxed)));
    // A surging wheel passes the charge both ways, and blows noise both ways.
    const auto correctedFlowKgPerSecond = (engineState.compressorDuctResolved
        ? std::abs(engineState.compressorDuctFlowKgPerSecond)
        : std::max(0.0, engineState.airFlowGramsPerSecond * 0.001)
            + std::max(0.0, engineState.blowOffMassFlowKgPerSecond))
        * std::sqrt(inletTemperatureK / referenceTemperatureK)
        / (inletPressureKpa / referencePressureKpa);
    state.correctedAirFlowKgPerSecond.store(
        static_cast<float>(correctedFlowKgPerSecond), std::memory_order_relaxed);
    state.compressorPowerWatts.store(static_cast<float>(std::max(
        0.0, engineState.compressorPowerKw * 1'000.0)), std::memory_order_relaxed);
    state.turbinePowerWatts.store(static_cast<float>(std::max(
        0.0, engineState.turbinePowerKw * 1'000.0)), std::memory_order_relaxed);
    state.blowOffMassFlowKgPerSecond.store(static_cast<float>(std::max(
        0.0, engineState.blowOffMassFlowKgPerSecond)), std::memory_order_relaxed);
    state.turbineInletTemperatureC.store(std::isfinite(engineState.turbineInletTemperatureC)
        ? static_cast<float>(std::clamp(engineState.turbineInletTemperatureC, -50.0, 1'800.0)) : 22.0F,
        std::memory_order_relaxed);
    state.turbineOutletPressureKpa.store(std::isfinite(engineState.turbineOutletPressureKpa)
        ? static_cast<float>(std::clamp(engineState.turbineOutletPressureKpa, 1.0, 1'000.0)) : 101.325F,
        std::memory_order_relaxed);
    // Aggregate the dominant absolute intake-runner resonance while preserving
    // its sign/phase for the induction audio layer.
    double dominantAmplitude = 0.0;
    double dominantFrequency = 0.0;
    for (std::size_t index = 0; index < engineState.cylinderStateCount; ++index) {
        const auto& cylinder = engineState.cylinderStates[index];
        if (std::abs(cylinder.intakeResonancePressureKpa) > std::abs(dominantAmplitude)) {
            dominantAmplitude = cylinder.intakeResonancePressureKpa;
            dominantFrequency = cylinder.intakeResonanceFrequencyHz;
        }
    }
    state.intakeRunnerResonanceHz.store(static_cast<float>(dominantFrequency),
                                        std::memory_order_relaxed);
    state.intakeRunnerAmplitudeKpa.store(static_cast<float>(paused ? 0.0 : dominantAmplitude),
                                         std::memory_order_relaxed);
    state.starter.store(context.starterEngaged && !paused ? 1.0F : 0.0F, std::memory_order_relaxed);
    state.timeScale.store(paused ? 0.0F : static_cast<float>(context.timeScale),
                          std::memory_order_relaxed);
}

EngineRuntime::EngineRuntime(EngineConfig config,
                             std::shared_ptr<calibration::CalibrationStore> calibrations,
                             EngineSimulatorOptions simulatorOptions,
                             std::shared_ptr<DynoRunArchive> dynoArchive)
    : config_(normalised(std::move(config))), ecu_(std::move(calibrations)),
      exhaust_(ExhaustGraph::makeForEngine(config_)),
      simulator_(config_, ecu_, physics_, eventGenerator_, exhaust_,
                 simulatorOptions), dynoAbsorber_(config_),
      driveline_(config_),
      pressureQueue_(std::make_unique<CylinderPressureQueue>()),
      exhaustAcousticQueue_(std::make_unique<ExhaustAcousticQueue>()),
      dynoArchive_(dynoArchive ? std::move(dynoArchive)
                               : std::make_shared<DynoRunArchive>()) {
    simulator_.setPressureSamplingEnabled(true);
    exhaustCellLengthM_ = simulatorOptions.exhaustTargetCellLengthM.value_or(
        EngineSimulator::productionExhaustCellLengthM(config_));
    // The audio lanes follow the engine: before anything is published.
    audioState_.sizeFor(config_.cylinders.size(), config_.exhaustPaths.size());
    applyAudioVoicing(config_.audioVoicing);
    audioState_.cylinderCount.store(static_cast<float>(config_.cylinders.size()), std::memory_order_relaxed);
    audioState_.redlineRpm.store(static_cast<float>(config_.redlineRpm), std::memory_order_relaxed);
    publishCylinderTelemetry(config_);
    const auto bankSeparation = config_.layout == EngineLayout::vLayout ? 1.0F
        : (config_.layout == EngineLayout::flat ? 0.92F : (config_.layout == EngineLayout::radial ? 0.74F : 0.0F));
    audioState_.bankSeparation.store(bankSeparation, std::memory_order_relaxed);
    for (std::size_t index = 0;
         index < config_.cylinders.size() && index < audioState_.cylinderPan.size(); ++index) {
        const auto& cylinder = config_.cylinders[index];
        audioState_.cylinderId[index].store(cylinder.id, std::memory_order_relaxed);
        float pan = 0.0F;
        const auto bank = std::find_if(config_.banks.begin(), config_.banks.end(), [&cylinder](const auto& item) {
            return item.id == cylinder.bankId
                || std::find(item.cylinderIds.begin(), item.cylinderIds.end(), cylinder.id) != item.cylinderIds.end();
        });
        if (config_.layout == EngineLayout::radial)
            pan = static_cast<float>(std::sin(cylinder.bankOffsetDegrees * std::numbers::pi / 180.0) * 0.74);
        else if (bank != config_.banks.end() && std::abs(bank->angleDegrees) > 0.1)
            pan = static_cast<float>(std::sin(bank->angleDegrees * std::numbers::pi / 180.0) * 0.78);
        else if (config_.cylinders.size() > 1)
            pan = static_cast<float>(-0.72 + 1.44 * static_cast<double>(index)
                / static_cast<double>(config_.cylinders.size() - 1));
        audioState_.cylinderPan[index].store(std::clamp(pan, -0.82F, 0.82F), std::memory_order_relaxed);
    }
    audioState_.ambientPressureKpa.store(static_cast<float>(config_.ambientPressureKpa),
                                         std::memory_order_relaxed);
    audioState_.ambientTemperatureC.store(static_cast<float>(config_.ambientTemperatureC),
                                          std::memory_order_relaxed);
    publishExhaustTelemetry(config_, exhaust_);
    audioState_.boostPressureRatio.store(static_cast<float>(config_.forcedInduction.enabled
        ? config_.forcedInduction.pressureRatio : 1.0), std::memory_order_relaxed);
    audioState_.forcedInductionKind.store(config_.forcedInduction.enabled
        ? (config_.forcedInduction.type == ForcedInductionType::supercharger ? 2 : 1) : 0,
        std::memory_order_relaxed);
}
void EngineRuntime::publishExhaustTelemetry(const EngineConfig& config,
                                            const ExhaustGraph& graph) noexcept {
    const auto pathCount = std::clamp<std::size_t>(config.exhaustPaths.empty()
        ? 1U : config.exhaustPaths.size(), 1U, audioState_.exhaustPathGain.size());
    audioState_.exhaustPathCount.store(static_cast<std::uint32_t>(pathCount), std::memory_order_relaxed);
    const auto exhaustSoundSpeedMps = std::clamp(graph.referenceWaveSpeedMps(), 300.0, 900.0);
    const auto exhaustSoundSpeedMmPerSecond = exhaustSoundSpeedMps * 1'000.0;
    audioState_.exhaustReferenceSoundSpeedMps.store(
        static_cast<float>(exhaustSoundSpeedMps), std::memory_order_relaxed);
    audioState_.exhaustTemperatureC.store(
        static_cast<float>(config.ambientTemperatureC), std::memory_order_relaxed);
    // These route averages remain part of RealtimeAudioState for compatibility
    // with graph-less producers. Production audio receives the exhaust graph directly
    // and compiles every duct, junction and outlet instead of consuming this
    // reduced path geometry.
    // Called from the constructor only: the allocations are at engine load.
    const auto pathLanes = audioState_.exhaustPathGain.size();
    std::vector<double> pathLengthSum(pathLanes, 0.0);
    std::vector<double> pathRestrictionSum(pathLanes, 0.0);
    std::vector<std::size_t> pathCylinderCount(pathLanes, 0U);

    // Publish the energy-combined route transmission for firing-event metadata
    // and for the graph-less/reconstructed audio fallback. The SI valve-flow
    // source entering a compiled physical waveguide does not consume this
    // arbitrary gain: its amplitude follows the simulated pressure and flow,
    // while the passive topology supplies the transfer function.
    for (std::size_t index = 0;
         index < config.cylinders.size() && index < audioState_.cylinderExhaustGain.size(); ++index) {
        const auto& cylinder = config.cylinders[index];
        const auto acoustics = graph.acousticsForCylinder(cylinder.id);
        const auto fallbackPathIndex = exhaustPathIndexFor(config, cylinder);
        const auto compiledPathIndex = acoustics.routeCount > 0
            ? static_cast<std::size_t>(acoustics.pathIndex) : fallbackPathIndex;
        const auto pathIndex = std::min(compiledPathIndex, pathCount - 1U);
        audioState_.cylinderExhaustPathIndex[index].store(static_cast<std::uint32_t>(pathIndex),
                                                          std::memory_order_relaxed);
        audioState_.cylinderExhaustGain[index].store(static_cast<float>(std::clamp(
            acoustics.transmissionGain, 0.0, 8.0)), std::memory_order_relaxed);

        const auto& fallbackGeometry = exhaustGeometryAt(config, pathIndex);
        const auto flowProperties = graph.cylinderFlowProperties(cylinder.id);
        const auto runnerAreaM2 = flowProperties.inletAreaM2 > 1.0e-8
            ? flowProperties.inletAreaM2
            : circularAreaM2(fallbackGeometry.primaryDiameterMm);
        audioState_.cylinderExhaustAreaM2[index].store(
            static_cast<float>(std::clamp(runnerAreaM2, 1.0e-5, 0.040)),
            std::memory_order_relaxed);
        const auto fallbackRunnerLengthMm = cylinder.exhaustPrimaryLengthMm > 0.0
            ? cylinder.exhaustPrimaryLengthMm : fallbackGeometry.primaryLengthMm;
        const auto runnerLengthMm = flowProperties.runnerLengthMm > 0.0
            ? flowProperties.runnerLengthMm : fallbackRunnerLengthMm;
        const auto runnerDelaySeconds = std::max(0.0, runnerLengthMm)
            / exhaustSoundSpeedMmPerSecond;
        audioState_.runnerDelaySeconds[index].store(
            static_cast<float>(std::clamp(runnerDelaySeconds, 0.0, 0.080)),
            std::memory_order_relaxed);

        if (acoustics.routeCount > 0) {
            // The per-cylinder line above already propagates through the
            // primary.  The shared outlet line starts at the collector, so its
            // delay must contain only the remaining route length.
            pathLengthSum[pathIndex] += std::max(0.0,
                acoustics.meanLengthMm - runnerLengthMm);
            pathRestrictionSum[pathIndex] += acoustics.equivalentRestriction;
            ++pathCylinderCount[pathIndex];
        }
    }

    for (std::size_t pathIndex = 0; pathIndex < pathLanes; ++pathIndex) {
        const auto& geometry = exhaustGeometryAt(config, pathIndex);
        const auto flowProperties = graph.pathFlowProperties(pathIndex);
        const auto outletAreaM2 = flowProperties.effectiveOutletAreaM2 > 1.0e-8
            ? flowProperties.effectiveOutletAreaM2
            : circularAreaM2(geometry.outletDiameterMm)
                * std::clamp(geometry.outletDischargeCoefficient, 0.05, 1.5);
        audioState_.exhaustPathOutletAreaM2[pathIndex].store(
            static_cast<float>(std::clamp(outletAreaM2, 1.0e-5, 0.080)),
            std::memory_order_relaxed);
        auto openness = std::clamp(
            (geometry.outletDiameterMm / std::max(20.0, geometry.collectorDiameterMm))
                * (1.0 - geometry.mufflerRestriction * 0.72), 0.15, 1.45);
        auto pathLengthMm = 120.0 + 450.0 + 180.0;
        if (pathCylinderCount[pathIndex] > 0) {
            const auto count = static_cast<double>(pathCylinderCount[pathIndex]);
            pathLengthMm = pathLengthSum[pathIndex] / count;
            const auto equivalentRestriction = pathRestrictionSum[pathIndex] / count;
            // K is dimensionless: acoustic conductance is proportional to
            // 1/sqrt(1 + K). The factor keeps legacy presets close to their old
            // diameter heuristic while custom catalysts/mufflers close the path.
            openness = std::clamp(1.0 / std::sqrt(1.0 + 1.35 * equivalentRestriction),
                                  0.15, 1.45);
        }
        // One-way collector-to-outlet propagation. The bidirectional delay
        // line naturally makes a reflected wave's full trip twice this value.
        const auto reflectionSeconds = std::clamp(
            pathLengthMm / exhaustSoundSpeedMmPerSecond, 0.001, 0.080);
        audioState_.exhaustPathOpenness[pathIndex].store(
            static_cast<float>(openness), std::memory_order_relaxed);
        audioState_.exhaustPathReflectionSeconds[pathIndex].store(
            static_cast<float>(reflectionSeconds), std::memory_order_relaxed);
        // The chamber sits on the collector-to-outlet duct, so the duct area it
        // steps up from is the collector's. Geometry is published as the bare
        // expansion ratio and traversal time; turning those into scattering
        // coefficients is the audio layer's job, and Runtime cannot include an
        // audio header anyway -- Audio links Runtime, not the reverse. Both
        // fields must be present: a chamber with no length is not a chamber,
        // and neither is one with no expansion.
        const auto ductAreaM2 = circularAreaM2(geometry.collectorDiameterMm);
        const auto chamberAreaM2 = circularAreaM2(geometry.mufflerChamberDiameterMm);
        const auto chamberTraversalSeconds = geometry.mufflerChamberLengthMm
            / exhaustSoundSpeedMmPerSecond;
        const auto chamberConfigured = geometry.mufflerChamberDiameterMm > 1.0
            && geometry.mufflerChamberLengthMm > 1.0 && ductAreaM2 > 1.0e-9;
        audioState_.exhaustPathMufflerExpansionRatio[pathIndex].store(
            chamberConfigured
                ? static_cast<float>(std::clamp(chamberAreaM2 / ductAreaM2, 0.05, 100.0))
                : 0.0F,
            std::memory_order_relaxed);
        audioState_.exhaustPathMufflerTraversalSeconds[pathIndex].store(
            chamberConfigured
                ? static_cast<float>(std::clamp(chamberTraversalSeconds, 0.0, 0.020))
                : 0.0F,
            std::memory_order_relaxed);
        // All configured gain is already present per cylinder (and in each
        // firing event). Leaving the path at unity removes the historical
        // audioVolume double multiplication.
        audioState_.exhaustPathGain[pathIndex].store(1.0F, std::memory_order_relaxed);
    }
    audioState_.exhaustOpenness.store(audioState_.exhaustPathOpenness[0].load(std::memory_order_relaxed),
                                      std::memory_order_relaxed);
    audioState_.exhaustReflectionSeconds.store(
        audioState_.exhaustPathReflectionSeconds[0].load(std::memory_order_relaxed),
        std::memory_order_relaxed);
}

void EngineRuntime::renameEngine(std::string name) {
    // The simulation thread reads the name only when a dyno run starts, under
    // this lock.
    const std::scoped_lock lock(dynoMutex_);
    config_.name = std::move(name);
}

bool EngineRuntime::applyLiveExhaust(const EngineConfig& edited,
                                     std::optional<double> targetCellLengthM) {
    const auto cellLengthM = targetCellLengthM.value_or(exhaustCellLengthM_);
    if (!std::isfinite(cellLengthM)) return false;
    // The running engine with the edited exhaust: the graph also reads the
    // cylinders and the observer, which stay the running ones.
    auto change = std::make_unique<LiveExhaustChange>();
    change->config = config_;
    change->config.exhaust = edited.exhaust;
    change->config.exhaustPaths = edited.exhaustPaths;
    change->config.exhaustValve = edited.exhaustValve;
    change->config.solver.exhaustOutletRefinementMm = edited.solver.exhaustOutletRefinementMm;
    try {
        normaliseEngineConfig(change->config);
        if (validateEngineConfig(change->config)) return false;
        // Paths driving other turbochargers take a restart (the simulator
        // shares the turbine faces out when it builds the network).
        const auto paths = std::min(change->config.exhaustPaths.size(), config_.exhaustPaths.size());
        for (std::size_t index = 0; index < paths; ++index)
            if (change->config.exhaustPaths[index].turbocharger != config_.exhaustPaths[index].turbocharger)
                return false;
        change->graph = ExhaustGraph::makeForEngine(change->config);
    } catch (const std::exception&) {
        return false;
    }
    change->network = simulator_.buildLiveExhaustNetwork(change->config, cellLengthM);
    if (!change->network) return false;
    // The simulation thread never reads these fields of config_.
    config_.exhaust = change->config.exhaust;
    config_.exhaustPaths = change->config.exhaustPaths;
    config_.exhaustValve = change->config.exhaustValve;
    config_.solver.exhaustOutletRefinementMm = change->config.solver.exhaustOutletRefinementMm;
    exhaustCellLengthM_ = cellLengthM;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingExhaustChange_, change);
    }
    liveExhaustChangesRequested_.fetch_add(1, std::memory_order_release);
    // `change` now holds a request the simulation thread never took, if any;
    // it is freed here, on the caller's thread.
    return true;
}

void EngineRuntime::publishCylinderTelemetry(const EngineConfig& config) noexcept {
    const auto displacement = engineDisplacementLitres(config);
    double boreSum = 0.0;
    double strokeSum = 0.0;
    for (const auto& cylinder : config.cylinders) {
        boreSum += cylinder.boreMm;
        strokeSum += cylinder.strokeMm;
    }
    const auto cylinderCount = std::max<std::size_t>(1, config.cylinders.size());
    const auto meanBore = boreSum / static_cast<double>(cylinderCount);
    const auto meanStroke = strokeSum / static_cast<double>(cylinderCount);
    audioState_.displacementLitres.store(static_cast<float>(displacement), std::memory_order_relaxed);
    audioState_.cylinderDisplacementLitres.store(static_cast<float>(displacement / static_cast<double>(cylinderCount)), std::memory_order_relaxed);
    audioState_.boreStrokeRatio.store(static_cast<float>(meanBore / std::max(1.0, meanStroke)), std::memory_order_relaxed);
    audioState_.meanBoreMm.store(static_cast<float>(std::max(20.0, meanBore)), std::memory_order_relaxed);
    engineInertiaKgM2_ = effectiveRotatingInertiaKgM2(config);
}

bool EngineRuntime::applyLiveCylinderResize(const EngineConfig& edited, double rampSeconds) {
    if (!std::isfinite(rampSeconds) || rampSeconds < 0.0
        || edited.cylinders.size() != config_.cylinders.size()
        || edited.crankJournals.size() != config_.crankJournals.size())
        return false;
    auto change = std::make_unique<LiveCylinderResize>();
    change->config = config_;
    change->rampSeconds = rampSeconds;
    for (std::size_t index = 0; index < edited.cylinders.size(); ++index) {
        const auto& source = edited.cylinders[index];
        auto& cylinder = change->config.cylinders[index];
        if (source.id != cylinder.id || source.crankJournalId != cylinder.crankJournalId) return false;
        cylinder.boreMm = source.boreMm;
        cylinder.strokeMm = source.strokeMm;
        cylinder.deckHeightMm = source.deckHeightMm;
        cylinder.connectingRodMm = source.connectingRodMm;
        cylinder.compressionRatio = source.compressionRatio;
    }
    for (std::size_t index = 0; index < edited.crankJournals.size(); ++index) {
        if (edited.crankJournals[index].id != change->config.crankJournals[index].id) return false;
        change->config.crankJournals[index].throwMm = edited.crankJournals[index].throwMm;
    }
    try {
        normaliseEngineConfig(change->config);
        if (validateEngineConfig(change->config)) return false;
    } catch (const std::exception&) {
        return false;
    }
    if (change->config.cylinders.size() != config_.cylinders.size()
        || change->config.crankJournals.size() != config_.crankJournals.size())
        return false;
    // Field by field: the simulation thread reads these vectors' sizes, never
    // these fields, so they must not be reallocated.
    for (std::size_t index = 0; index < config_.cylinders.size(); ++index) {
        const auto& source = change->config.cylinders[index];
        auto& cylinder = config_.cylinders[index];
        cylinder.boreMm = source.boreMm;
        cylinder.strokeMm = source.strokeMm;
        cylinder.deckHeightMm = source.deckHeightMm;
        cylinder.connectingRodMm = source.connectingRodMm;
        cylinder.compressionRatio = source.compressionRatio;
    }
    for (std::size_t index = 0; index < config_.crankJournals.size(); ++index)
        config_.crankJournals[index].throwMm = change->config.crankJournals[index].throwMm;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingCylinderResize_, change);
    }
    liveCylinderResizesRequested_.fetch_add(1, std::memory_order_release);
    return true;
}

bool EngineRuntime::applyLiveSettings(const EngineConfig& edited) {
    auto change = std::make_unique<LiveSettingsChange>();
    change->config = config_;
    change->config.injection = edited.injection;
    change->config.forcedInduction = edited.forcedInduction;
    change->config.ignition = edited.ignition;
    change->config.exhaustAfterfire = edited.exhaustAfterfire;
    change->config.crankshafts = edited.crankshafts;
    change->config.rotatingInertiaKgM2 = edited.rotatingInertiaKgM2;
    change->config.starterFreeSpeedRpm = edited.starterFreeSpeedRpm;
    change->config.ambientPressureKpa = edited.ambientPressureKpa;
    change->config.ambientTemperatureC = edited.ambientTemperatureC;
    change->config.transmission = edited.transmission;
    change->config.vehicle = edited.vehicle;
    change->config.thermal = edited.thermal;
    change->config.octaneRating = edited.octaneRating;
    change->config.nitrous = edited.nitrous;
    try {
        normaliseEngineConfig(change->config);
        if (validateEngineConfig(change->config)) return false;
    } catch (const std::exception&) {
        return false;
    }
    if (!EngineSimulator::settingsReplaceable(config_, change->config)) return false;
    // The simulation thread never reads these fields of config_: it reads
    // the simulator's copy, which the change replaces between two frames
    // (it read the clutch capacity here as the UI wrote it: audit DR-04).
    // The crankshafts keep their storage.
    config_.injection = change->config.injection;
    config_.forcedInduction = change->config.forcedInduction;
    config_.ignition = change->config.ignition;
    config_.exhaustAfterfire = change->config.exhaustAfterfire;
    for (std::size_t index = 0; index < config_.crankshafts.size(); ++index)
        config_.crankshafts[index] = change->config.crankshafts[index];
    config_.rotatingInertiaKgM2 = change->config.rotatingInertiaKgM2;
    config_.starterFreeSpeedRpm = change->config.starterFreeSpeedRpm;
    config_.ambientPressureKpa = change->config.ambientPressureKpa;
    config_.ambientTemperatureC = change->config.ambientTemperatureC;
    // Same gear count: the ratios are copied into the existing storage.
    config_.transmission = change->config.transmission;
    config_.vehicle = change->config.vehicle;
    config_.thermal = change->config.thermal;
    config_.octaneRating = change->config.octaneRating;
    config_.nitrous = change->config.nitrous;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingSettingsChange_, change);
    }
    liveSettingsChangesRequested_.fetch_add(1, std::memory_order_release);
    return true;
}

bool EngineRuntime::applyLiveCamshafts(const EngineConfig& edited, double rampSeconds) {
    if (!std::isfinite(rampSeconds) || rampSeconds < 0.0 || edited.banks.size() != config_.banks.size())
        return false;
    auto change = std::make_unique<LiveCamshaftChange>();
    change->config = config_;
    change->rampSeconds = rampSeconds;
    change->config.camshafts = edited.camshafts;
    for (std::size_t index = 0; index < config_.banks.size(); ++index) {
        if (edited.banks[index].id != config_.banks[index].id) return false;
        change->config.banks[index].camshafts = edited.banks[index].camshafts;
    }
    try {
        normaliseEngineConfig(change->config);
        if (validateEngineConfig(change->config)) return false;
    } catch (const std::exception&) {
        return false;
    }
    if (!EngineSimulator::camshaftsReplaceable(config_, change->config)) return false;
    // The simulation thread never reads these fields of config_.
    config_.camshafts = change->config.camshafts;
    for (std::size_t index = 0; index < config_.banks.size(); ++index)
        config_.banks[index].camshafts = change->config.banks[index].camshafts;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingCamshaftChange_, change);
    }
    liveCamshaftChangesRequested_.fetch_add(1, std::memory_order_release);
    return true;
}

void EngineRuntime::consumeLiveCamshaftChange() noexcept {
    const auto requested = liveCamshaftChangesRequested_.load(std::memory_order_acquire);
    if (requested == liveCamshaftChangesConsumed_) return;
    liveCamshaftChangesConsumed_ = requested;
    std::unique_ptr<LiveCamshaftChange> change;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingCamshaftChange_, change);
    }
    try {
        if (!change || !simulator_.beginCamshaftChange(change->config, change->rampSeconds)) return;
    } catch (const std::exception&) {
        return;
    }
    liveCamshaftChangesApplied_.fetch_add(1, std::memory_order_release);
}

bool EngineRuntime::applyLiveIntake(const EngineConfig& edited) {
    if (edited.cylinders.size() != config_.cylinders.size()) return false;
    auto change = std::make_unique<LiveIntakeChange>();
    change->config = config_;
    change->config.intake = edited.intake;
    change->config.intakePaths = edited.intakePaths;
    change->config.plenumVolumeLitres = edited.plenumVolumeLitres;
    change->config.throttleDiameterMm = edited.throttleDiameterMm;
    change->config.throttleClosingTimeConstantS = edited.throttleClosingTimeConstantS;
    change->config.throttleOpeningTimeConstantS = edited.throttleOpeningTimeConstantS;
    for (std::size_t index = 0; index < config_.cylinders.size(); ++index) {
        auto& cylinder = change->config.cylinders[index];
        cylinder.intakeRunnerLengthMm = edited.cylinders[index].intakeRunnerLengthMm;
        cylinder.intakeRunnerDiameterMm = edited.cylinders[index].intakeRunnerDiameterMm;
    }
    try {
        normaliseEngineConfig(change->config);
        if (validateEngineConfig(change->config)) return false;
    } catch (const std::exception&) {
        return false;
    }
    if (!EngineSimulator::intakeReplaceable(config_, change->config)) return false;
    change->intake = simulator_.buildLiveIntake(change->config);
    if (!change->intake) return false;
    // The simulation thread never reads these fields of config_.
    config_.intake = change->config.intake;
    config_.intakePaths = change->config.intakePaths;
    config_.plenumVolumeLitres = change->config.plenumVolumeLitres;
    config_.throttleDiameterMm = change->config.throttleDiameterMm;
    config_.throttleClosingTimeConstantS = change->config.throttleClosingTimeConstantS;
    config_.throttleOpeningTimeConstantS = change->config.throttleOpeningTimeConstantS;
    for (std::size_t index = 0; index < config_.cylinders.size(); ++index) {
        const auto& source = change->config.cylinders[index];
        config_.cylinders[index].intakeRunnerLengthMm = source.intakeRunnerLengthMm;
        config_.cylinders[index].intakeRunnerDiameterMm = source.intakeRunnerDiameterMm;
    }
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingIntakeChange_, change);
    }
    liveIntakeChangesRequested_.fetch_add(1, std::memory_order_release);
    return true;
}

void EngineRuntime::consumeLiveIntakeChange() noexcept {
    const auto requested = liveIntakeChangesRequested_.load(std::memory_order_acquire);
    if (requested == liveIntakeChangesConsumed_) return;
    liveIntakeChangesConsumed_ = requested;
    std::unique_ptr<LiveIntakeChange> change;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingIntakeChange_, change);
    }
    if (!change || !change->intake || !simulator_.replaceIntake(*change->intake, change->config)) return;
    liveIntakeChangesApplied_.fetch_add(1, std::memory_order_release);
    // The previous runners leave with `change`, between two frames.
}

void EngineRuntime::consumeLiveSettingsChange() noexcept {
    const auto requested = liveSettingsChangesRequested_.load(std::memory_order_acquire);
    if (requested == liveSettingsChangesConsumed_) return;
    liveSettingsChangesConsumed_ = requested;
    std::unique_ptr<LiveSettingsChange> change;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingSettingsChange_, change);
    }
    if (!change || !simulator_.replaceSettings(change->config)) return;
    // A new flywheel: the clutch and the vehicle feel it too.
    engineInertiaKgM2_ = effectiveRotatingInertiaKgM2(simulator_.config());
    driveline_.setEngineInertia(engineInertiaKgM2_);
    (void)driveline_.replaceVehicle(simulator_.config().transmission, simulator_.config().vehicle);
    driveline_.setAtmosphere(simulator_.config().ambientPressureKpa, simulator_.config().ambientTemperatureC);
    audioState_.ambientPressureKpa.store(static_cast<float>(simulator_.config().ambientPressureKpa),
                                         std::memory_order_relaxed);
    audioState_.ambientTemperatureC.store(static_cast<float>(simulator_.config().ambientTemperatureC),
                                          std::memory_order_relaxed);
    liveSettingsChangesApplied_.fetch_add(1, std::memory_order_release);
    // The previous settings leave with `change`, between two frames.
}

void EngineRuntime::consumeLiveCylinderResize() noexcept {
    const auto requested = liveCylinderResizesRequested_.load(std::memory_order_acquire);
    if (requested != liveCylinderResizesConsumed_) {
        liveCylinderResizesConsumed_ = requested;
        std::unique_ptr<LiveCylinderResize> change;
        {
            const std::scoped_lock lock(liveExhaustMutex_);
            std::swap(pendingCylinderResize_, change);
        }
        try {
            if (change) (void) simulator_.beginCylinderResize(change->config, change->rampSeconds);
        } catch (const std::exception&) {
        }
    }
    const auto revision = simulator_.cylinderGeometryRevision();
    if (revision == consumedCylinderGeometryRevision_) return;
    consumedCylinderGeometryRevision_ = revision;
    const auto& running = simulator_.config();
    publishCylinderTelemetry(running);
    driveline_.setEngineInertia(engineInertiaKgM2_);
    // The absorber is sized from the displacement; a run in progress keeps
    // the controller it started with.
    if (!dynoActive_) dynoAbsorber_ = DynoAbsorberController(running);
    cylinderGeometryRevision_.store(revision, std::memory_order_release);
}

void EngineRuntime::consumeLiveExhaustChange() noexcept {
    const auto requested = liveExhaustChangesRequested_.load(std::memory_order_acquire);
    if (requested == liveExhaustChangesConsumed_) return;
    liveExhaustChangesConsumed_ = requested;
    std::unique_ptr<LiveExhaustChange> change;
    {
        const std::scoped_lock lock(liveExhaustMutex_);
        std::swap(pendingExhaustChange_, change);
    }
    if (!change) return;
    try {
        if (!simulator_.replaceExhaustNetwork(change->network, change->config)) return;
    } catch (const std::exception&) {
        return;
    }
    // The simulator holds a reference to exhaust_; swapping keeps it valid.
    std::swap(exhaust_, change->graph);
    publishExhaustTelemetry(change->config, exhaust_);
    liveExhaustChangesApplied_.fetch_add(1, std::memory_order_release);
    // The previous network and graph are freed here, between two frames.
}

EngineRuntime::~EngineRuntime() { stop(); }

void EngineRuntime::start() {
    if (!thread_.joinable()) thread_ = std::jthread([this](std::stop_token token) { run(token); });
}
void EngineRuntime::stop() {
    dynoRequestedRunning_.store(false, std::memory_order_release);
    if (thread_.joinable()) { thread_.request_stop(); thread_.join(); }
    if (dynoActive_)
        finishDynoSession(
            DynoRunStatus::cancelled,
            DynoStopReason::runtimeStopped);
    else if (dynoSessionActive_.exchange(false, std::memory_order_acq_rel)) {
        dynoStartPublished_.store(false, std::memory_order_release);
        {
            const std::scoped_lock lock(dynoMutex_);
            pendingDynoCalibration_.reset();
        }
        dynoRunStatus_.store(
            DynoRunStatus::cancelled, std::memory_order_release);
    }
}
EngineState EngineRuntime::snapshot() const {
    const std::scoped_lock lock(snapshotMutex_);
    return snapshot_;
}

void EngineRuntime::requestGasField(double crankAngleDegrees) noexcept {
    gasFieldRequestDegrees_.store(std::isfinite(crankAngleDegrees) ? crankAngleDegrees : -1.0,
                                  std::memory_order_relaxed);
    gasFieldRequestSequence_.fetch_add(1, std::memory_order_release);
}

void EngineRuntime::requestGasProbe(std::int32_t element, std::uint8_t sample) noexcept {
    gasProbeRequest_.store(element < 0 ? -1 : static_cast<std::int64_t>(element) * 256 + sample, std::memory_order_relaxed);
    gasProbeRequestSequence_.fetch_add(1, std::memory_order_release);
}

bool EngineRuntime::latestGasProbe(GasProbeTrace& out) const {
    const std::scoped_lock lock(gasProbeMutex_);
    if (gasProbeMailbox_.sequence == 0 || gasProbeMailbox_.sequence == out.sequence) return false;
    out = gasProbeMailbox_;
    return true;
}

bool EngineRuntime::latestGasField(GasFieldSnapshot& out) const {
    const std::scoped_lock lock(gasFieldMutex_);
    if (gasFieldMailbox_.sequence == 0 || gasFieldMailbox_.sequence == out.sequence) return false;
    out = gasFieldMailbox_;
    return true;
}

void EngineRuntime::applyAudioPhysicsCalibration(
    const AudioPhysicsCalibration& calibration) noexcept {
    {
        const std::scoped_lock lock(audioPhysicsCalibrationMutex_);
        pendingAudioPhysicsCalibration_ = calibration;
    }
    audioPhysicsCalibrationRevision_.fetch_add(1, std::memory_order_release);
}

void EngineRuntime::applyAudioVoicing(const AudioVoicingConfig& voicing) noexcept {
    setAudioVolume(voicing.volume);
    setAudioConvolution(voicing.convolution);
    setHighFrequencyGain(voicing.highFrequencyGain);
    setLowFrequencyGain(voicing.lowFrequencyGain);
    setLowFrequencyNoise(voicing.lowFrequencyNoise);
    setHighFrequencyNoise(voicing.highFrequencyNoise);
    setCombustionGain(voicing.combustionGain);
    setExhaustGain(voicing.exhaustGain);
    setIntakeGain(voicing.intakeGain);
    setMechanicalGain(voicing.mechanicalGain);
    setStereoWidth(voicing.stereoWidth);
    setOutletJetGain(voicing.outletJetGain);
    setSaturationDrive(voicing.saturationDrive);
    setSaturationPlacement(voicing.saturationPlacement);
    audioState_.monitorMode.store(static_cast<int>(voicing.monitorMode),
                                  std::memory_order_relaxed);
}

void EngineRuntime::setGear(int gear) noexcept {
    // A change between two forward gears is the driver taking the gearbox
    // over: an automatic one goes to manual. Selecting first from neutral
    // (or reverse) is how an automatic one is driven away, and keeps it.
    if (gear >= 0 && gear_.load(std::memory_order_relaxed) >= 0)
        automaticShiftingRequest_.store(0, std::memory_order_release);
    const auto maxGear = static_cast<int>(config_.transmission.gearRatios.size()) - 1;
    const auto selected = std::clamp(gear, -2, maxGear);
    gear_.store(selected, std::memory_order_relaxed);
    gearCommandGeneration_.fetch_add(1, std::memory_order_release);
}

void EngineRuntime::shiftUp() noexcept {
    setGear(gear_.load(std::memory_order_relaxed) + 1);
}

void EngineRuntime::shiftDown() noexcept {
    setGear(gear_.load(std::memory_order_relaxed) - 1);
}

void EngineRuntime::adjustDynoHoldRpm(double delta) noexcept {
    setDynoHoldRpm(dynoHoldRpm_.load(std::memory_order_relaxed) + delta);
}

void EngineRuntime::setDynoMode(DynoMode value) noexcept {
    if (dynoSessionActive_.load(std::memory_order_acquire)) return;
    configuredDynoMode_.store(value, std::memory_order_relaxed);
}

void EngineRuntime::setDynoHoldEnabled(bool value) noexcept {
    if (value) setDynoMode(DynoMode::hold);
    else if (dynoMode() == DynoMode::hold)
        setDynoMode(DynoMode::steppedCalibration);
}

void EngineRuntime::setDynoRampEnabled(bool value) noexcept {
    if (value) setDynoMode(DynoMode::continuousRamp);
    else if (dynoMode() == DynoMode::continuousRamp)
        setDynoMode(DynoMode::steppedCalibration);
}

void EngineRuntime::setDynoHoldRpm(double value) noexcept {
    if (!std::isfinite(value)) return;
    const auto maximumHoldRpm = sweepCeilingRpm(config_,
        activeRevLimitRpm(config_, *ecu_.calibrationStore()->snapshot()));
    dynoHoldRpm_.store(
        std::clamp(value, std::max(500.0, config_.idleRpm * 0.6), maximumHoldRpm),
        std::memory_order_relaxed);
}

void EngineRuntime::startPassByRun(const PassByRunSettings& settings) {
    {
        const std::scoped_lock lock(passByMutex_);
        pendingPassBy_ = sanitised(settings);
    }
    ignition_.store(true);
    passByStartRequests_.fetch_add(1, std::memory_order_release);
}

void EngineRuntime::updateDriveline(double dtSeconds, const EngineState& engineState,
                                    double requestedLoad) noexcept {
    drivelineOutput_ = advanceVehicle(driveline_, dtSeconds, engineState, requestedLoad,
        frameDriver_).drive;
    engagedGear_ = drivelineOutput_.engagedGear;
    effectiveClutchPressure_ = drivelineOutput_.clutchPressure;
    engineClutchTorqueNm_ = drivelineOutput_.engineReactionTorqueNm;
    engineCouplingTorqueNm_ = drivelineOutput_.engineCouplingTorqueNm;
    drivelineReflectedInertiaKgM2_ =
        drivelineOutput_.reflectedRotatingInertiaKgM2;
    drivelineLoadTorqueNm_ = drivelineOutput_.clutchTorqueNm;
    wheelTorqueNm_ = drivelineOutput_.wheelTorqueNm;
    clutchSlipRpm_ = drivelineOutput_.clutchSlipRpm;
    vehicleSpeedMps_ = drivelineOutput_.vehicleSpeedMps;
    vehicleDistanceM_ = drivelineOutput_.vehicleDistanceM;
    shiftProgress_ = drivelineOutput_.shiftProgress;
    shiftInProgress_ = drivelineOutput_.shiftInProgress;
}

void EngineRuntime::startDyno() {
    DynoSessionConfig config;
    config.mode = dynoMode();
    config.holdRpm = dynoHoldRpm_.load(std::memory_order_relaxed);
    config.rampRateRpmPerSecond =
        dynoRampRpmPerSecond_.load(std::memory_order_relaxed);
    config.maximumDurationSeconds =
        dynoMaximumDurationSeconds_.load(std::memory_order_relaxed);
    startDyno(config);
}

void EngineRuntime::startDyno(DynoSessionConfig config) {
    auto expected = false;
    if (!dynoSessionActive_.compare_exchange_strong(
            expected, true, std::memory_order_acq_rel))
        return;
    dynoStartPublished_.store(false, std::memory_order_release);
    // The calibration this run will measure: its rev limit sets the sweep.
    auto acceptedCalibration = ecu_.calibrationStore()->snapshot();
    const auto revLimitRpm = activeRevLimitRpm(config_, *acceptedCalibration);
    const auto defaultEntryRpm = sweepEntryRpm(config_, revLimitRpm);
    const auto safeCeilingRpm = sweepCeilingRpm(config_, revLimitRpm);
    config.sweepEntryRpm = std::isfinite(config.sweepEntryRpm)
            && config.sweepEntryRpm > 0.0
        ? std::clamp(config.sweepEntryRpm, 500.0, safeCeilingRpm)
        : defaultEntryRpm;
    config.sweepCeilingRpm = std::isfinite(config.sweepCeilingRpm)
            && config.sweepCeilingRpm > 0.0
        ? std::clamp(config.sweepCeilingRpm,
            config.sweepEntryRpm, safeCeilingRpm)
        : safeCeilingRpm;
    config.holdRpm = std::isfinite(config.holdRpm)
        ? std::clamp(config.holdRpm,
            std::max(500.0, config_.idleRpm * 0.6), safeCeilingRpm)
        : dynoHoldRpm_.load(std::memory_order_relaxed);
    config.rampRateRpmPerSecond = std::isfinite(
            config.rampRateRpmPerSecond)
        ? std::clamp(config.rampRateRpmPerSecond, 50.0, 2'000.0)
        : 500.0;
    config.binWidthRpm = std::isfinite(config.binWidthRpm)
        ? std::clamp(config.binWidthRpm, 10.0, 250.0) : 50.0;
    config.rollingWindowSeconds = std::isfinite(
            config.rollingWindowSeconds)
        ? std::clamp(config.rollingWindowSeconds, 0.10, 1.0) : 0.25;
    config.maximumDurationSeconds = std::isfinite(
            config.maximumDurationSeconds)
        ? std::clamp(config.maximumDurationSeconds, 30.0, 300.0) : 60.0;
    {
        const std::scoped_lock lock(dynoMutex_);
        pendingDynoConfig_ = config;
        // Acceptance, not the next 240 Hz tick, defines the metrology
        // boundary. Keep this immutable object alive even if the tuner
        // publishes another revision before beginDynoSession() runs.
        pendingDynoCalibration_ = std::move(acceptedCalibration);
    }
    dynoRunStatus_.store(DynoRunStatus::running,
                         std::memory_order_release);
    dynoRequestedRunning_.store(true, std::memory_order_release);
    dynoStartPublished_.store(true, std::memory_order_release);
}

void EngineRuntime::stopDyno() {
    dynoRequestedRunning_.store(false, std::memory_order_release);
}

void EngineRuntime::beginDynoSession() {
    if (dynoActive_) return;
    dynoStartPublished_.store(false, std::memory_order_release);
    {
        const std::scoped_lock lock(dynoMutex_);
        activeDynoConfig_ = pendingDynoConfig_;
        const auto calibrationRevision = ecu_.pinCalibrationSnapshot(
            std::move(pendingDynoCalibration_));
        currentRun_ = {};
        currentRun_.id = dynoArchive_->reserveRunId();
        currentRun_.engineName = config_.name;
        currentRun_.sessionConfig = activeDynoConfig_;
        currentRun_.status = DynoRunStatus::running;
        currentRun_.calibrationRevision = calibrationRevision;
        dynoCalibrationRevision_ = calibrationRevision;
        currentRun_.startedAtSimulationSeconds =
            simulator_.state().simulationTimeSeconds;
        const auto expectedPointCount = static_cast<std::size_t>(std::ceil(
            std::max(0.0, activeDynoConfig_.sweepCeilingRpm
                - activeDynoConfig_.sweepEntryRpm)
            / std::max(1.0, activeDynoConfig_.binWidthRpm))) + 2U;
        currentRun_.points.reserve(expectedPointCount);
    }
    dynoElapsed_ = 0.0;
    dynoStartupElapsed_ = 0.0;
    nextSampleRpm_ = activeDynoConfig_.sweepEntryRpm;
    dynoTargetRpm_ = nextSampleRpm_;
    dynoPreparationDestinationRpm_ =
        activeDynoConfig_.mode == DynoMode::hold
        ? activeDynoConfig_.holdRpm
        : nextSampleRpm_;
    const auto runningThreshold =
        std::max(650.0, config_.idleRpm * 0.82);
    const auto currentRpm = simulator_.state().rpm;
    dynoPreparationTargetRpm_ = currentRpm >= runningThreshold
        ? currentRpm : dynoPreparationDestinationRpm_;
    dynoPullDownRequired_ = currentRpm
        > dynoPreparationDestinationRpm_ + 150.0;
    dynoThrottleCommand_ = 0.18;
    dynoRecoveryCount_ = 0;
    dynoRecoverySettledSeconds_ = 0.0;
    dynoControllerFailed_ = false;
    dynoShaftFilteredRpm_ = currentRpm;
    dynoBrakeTorqueNm_ = 0.0;
    dynoAbsorber_.reset(
        simulator_.state().rpm, simulator_.state().torqueNm);
    dynoAbsorberOutput_ = {};
    dynoEstimator_ = DynoEstimator(
        activeDynoConfig_.rollingWindowSeconds);
    dynoTuning_ = {};
    previousRampEstimate_.reset();
    lastCompletedBrakeCycleTorqueNm_ = 0.0;
    latestDynoQualityReasons_ = DynoQualityReason::notPrepared;
    pendingDynoInvalidReasons_ = DynoQualityReason::none;
    hasCompletedBrakeCycleTorque_ = false;
    dynoCycleTainted_ = true;
    dynoGateAllowsProgress_ = false;
    dynoRampPrimed_ = false;
    savedIgnition_ = ignition_.load();
    savedStarter_ = starter_.load();
    savedThrottle_ = throttle_.load();
    savedLoad_ = load_.load();
    ignition_.store(true);
    starter_.store(currentRpm < runningThreshold);
    throttle_.store(0.18);
    dynoSweeping_ = false;
    dynoCompleted_ = false;
    dynoActive_ = true;
    dynoRunStatus_.store(DynoRunStatus::running,
                         std::memory_order_release);
}

void EngineRuntime::takeTunedCalibration() {
    if (!dynoActive_ || activeDynoConfig_.mode != DynoMode::hold
        || ecu_.calibrationStore()->snapshot()->revision() == dynoCalibrationRevision_)
        return;
    dynoCalibrationRevision_ = ecu_.pinCalibrationSnapshot();
    dynoTuning_.edited();
    // As a moved setpoint does: no window spans two sets of tables.
    dynoEstimator_.breakContinuity();
    previousRampEstimate_.reset();
    dynoCycleTainted_ = true;
    dynoGateAllowsProgress_ = false;
    const std::scoped_lock lock(dynoMutex_);
    currentRun_.tuningEditCount = dynoTuning_.readout().editCount;
}

void EngineRuntime::finishDynoSession(
    DynoRunStatus status, DynoStopReason reason) {
    if (!dynoActive_) return;
    {
        const std::scoped_lock lock(dynoMutex_);
        currentRun_.status = status;
        currentRun_.stopReason = reason;
        currentRun_.endedAtSimulationSeconds =
            simulator_.state().simulationTimeSeconds;
        (void)dynoArchive_->append(currentRun_);
        currentRun_ = {};
    }
    ignition_.store(savedIgnition_);
    starter_.store(savedStarter_);
    throttle_.store(savedThrottle_);
    load_.store(savedLoad_);
    ecu_.releasePinnedCalibrationSnapshot();
    dynoActive_ = false;
    dynoRequestedRunning_.store(false, std::memory_order_release);
    dynoStartPublished_.store(false, std::memory_order_release);
    dynoRunStatus_.store(status, std::memory_order_release);
    dynoSessionActive_.store(false, std::memory_order_release);
}

DynoRun EngineRuntime::currentDynoRun() const {
    const std::scoped_lock lock(dynoMutex_);
    return currentRun_;
}

std::vector<DynoRun> EngineRuntime::dynoHistory() const {
    return dynoArchive_->snapshot();
}

void EngineRuntime::deleteDynoRun(std::uint64_t id) {
    (void)dynoArchive_->erase(id);
}

std::optional<std::string> EngineRuntime::failure() const {
    if (!failed_.load(std::memory_order_acquire)) return std::nullopt;
    return std::string(failureText_.data());
}

void EngineRuntime::run(std::stop_token stopToken) noexcept {
    // An exception leaving a thread ends the program, edits and all (audit
    // LOG-05): it ends the simulation only.
    try {
        simulate(std::move(stopToken));
    } catch (const std::exception& error) {
        stopAfterFailure(error.what());
    } catch (...) {
        stopAfterFailure("an unknown error");
    }
}

void EngineRuntime::stopAfterFailure(const char* reason) noexcept {
    for (std::size_t index = 0; index + 1U < failureText_.size() && reason[index] != 0; ++index)
        failureText_[index] = reason[index];
    try {
        // A run left open would refuse every other engine.
        finishDynoSession(DynoRunStatus::cancelled, DynoStopReason::runtimeStopped);
    } catch (...) {
        dynoActive_ = false;
        dynoRequestedRunning_.store(false, std::memory_order_release);
        dynoSessionActive_.store(false, std::memory_order_release);
    }
    try {
        // The engine is at rest: its last speed would stay on the dials.
        const std::scoped_lock lock(snapshotMutex_);
        snapshot_.rpm = 0.0;
        snapshot_.torqueNm = 0.0;
        snapshot_.powerKw = 0.0;
    } catch (...) {
    }
    failed_.store(true, std::memory_order_release);
}

void EngineRuntime::simulate(std::stop_token stopToken) {
    using Clock = std::chrono::steady_clock;
    constexpr auto baseStep = std::chrono::duration<double>(1.0 / 240.0);
    // The physics thread is the one that must not miss its deadline: the
    // diagnostics real-time factor, and with it every audible symptom of a
    // late step, is measured here. Windows grants the raise outright. POSIX
    // only grants a real-time policy to a privileged process, so the attempt
    // is made and its failure ignored: an unprivileged Linux run keeps
    // SCHED_OTHER and can report a lower real-time factor than Windows for
    // the same engine, which is a scheduling difference, not a slower solver.
    // Priority alone does not keep a thread on a fast core: Windows 11 on a
    // hybrid processor places threads by QoS, and may clock a process it
    // judges in the background down to EcoQoS (ThreadScheduling.hpp).
    platform::requestLatencyCriticalProcess();
    const auto scheduling = platform::requestLatencyCriticalThread();
    physicsThreadCpuSets_.store(scheduling.heldToCpuSets, std::memory_order_relaxed);
    physicsThreadThrottlingOptOut_.store(scheduling.throttlingOptOut, std::memory_order_relaxed);
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#elif defined(__unix__) || defined(__APPLE__)
    {
        sched_param parameters {};
        parameters.sched_priority = (sched_get_priority_min(SCHED_RR)
            + sched_get_priority_max(SCHED_RR)) / 2;
        (void)pthread_setschedparam(pthread_self(), SCHED_RR, &parameters);
    }
#endif
    const auto clockEpoch = Clock::now();
    auto deadline = clockEpoch;
    // Delivered pace of this thread, published for the UI. Counting ITERATIONS
    // rather than simulated seconds is deliberate: `simulationDt` carries
    // `timeScale_` and goes to zero on pause, so a user who asked for slow
    // motion, or who paused, would otherwise be shown the same reading as an
    // engine the machine cannot keep up with. One iteration always owes one
    // `baseStep` of wall time, whatever it chose to simulate inside it.
    auto paceWindowStart = clockEpoch;
    auto paceWindowIterations = std::uint64_t { 0 };
    constexpr auto paceWindowSeconds = 0.25;
    auto consumedGearGeneration = std::uint64_t { 0 };
    auto consumedGearCommand = gear_.load(std::memory_order_relaxed);
    auto consumedAudioPhysicsRevision = std::uint64_t { 0 };
    double nextPressurePublishTime = 0.0;
    // The decimation decides per frame, on its first chunk: a frame of
    // several chunks (an engine above 32 cylinders) is forwarded whole.
    bool publishingPressureFrame = false;
    MonotonicPublicationTimeline publicationTimeline;
    RealtimeLoadGovernor loadGovernor;
    const auto normalIntakeWallHeatIntervalSeconds =
        simulator_.intakeWallHeatUpdateIntervalSeconds();
    const auto protectedIntakeWallHeatIntervalSeconds =
        std::max(normalIntakeWallHeatIntervalSeconds, 600.0e-6);
    simulator_.setIntakeWallHeatUpdateIntervalSeconds(
        normalIntakeWallHeatIntervalSeconds);
    realtimeLoadProtectionActive_.store(false, std::memory_order_relaxed);
    constexpr double maximumPressurePublishRateHz = 96'000.0;
    constexpr double minimumPressurePublishInterval = 1.0 / maximumPressurePublishRateHz;
    // Half the renderer's shortest look-ahead (RealtimeEngineAudio::prepare,
    // 20 ms): a frame published later than this after its start is restamped
    // so its samples still arrive ahead of the audio cursor.
    constexpr double maximumPublicationAgeSeconds = 0.010;
    while (!stopToken.stop_requested()) {
        if (failNextStep_.load(std::memory_order_relaxed)) throw std::runtime_error("a failure asked for by a test");
        const auto iterationStart = Clock::now();
        const auto realtimeSeconds = std::chrono::duration<double>(iterationStart - clockEpoch).count();
        audioState_.producerTimeNanoseconds.store(static_cast<std::uint64_t>(std::max(0.0, realtimeSeconds) * 1.0e9),
                                                  std::memory_order_release);
        deadline += std::chrono::duration_cast<Clock::duration>(baseStep);
        {
            const auto simulatedNow = simulator_.state().simulationTimeSeconds;
            if (const auto at = scheduledStarterReleaseSeconds_.load(std::memory_order_relaxed);
                at >= 0.0 && simulatedNow >= at) {
                scheduledStarterReleaseSeconds_.store(-1.0, std::memory_order_relaxed);
                starter_.store(false);
            }
            if (const auto at = scheduledDynoStartSeconds_.load(std::memory_order_relaxed);
                at >= 0.0 && simulatedNow >= at) {
                scheduledDynoStartSeconds_.store(-1.0, std::memory_order_relaxed);
                startDyno();
            }
        }
        const auto dynoDesired = dynoRequestedRunning_.load(std::memory_order_acquire);
        if (dynoDesired && !dynoActive_) beginDynoSession();
        else if (!dynoDesired && dynoActive_) {
            auto hasValidHoldPoint = false;
            if (activeDynoConfig_.mode == DynoMode::hold) {
                const std::scoped_lock lock(dynoMutex_);
                hasValidHoldPoint = std::ranges::any_of(
                    currentRun_.points,
                    [](const DynoPoint& point) { return point.valid; });
            }
            finishDynoSession(
                hasValidHoldPoint ? DynoRunStatus::completed
                                  : DynoRunStatus::cancelled,
                hasValidHoldPoint ? DynoStopReason::operatorFinished
                                  : DynoStopReason::operatorCancelled);
        } else if (!dynoDesired
                   && dynoSessionActive_.load(std::memory_order_acquire)
                   && dynoStartPublished_.load(std::memory_order_acquire)
                   && !dynoRequestedRunning_.load(std::memory_order_acquire)) {
            // startDyno()/stopDyno() may both be called between two simulation
            // ticks. No session ever began, so there is no fabricated empty run
            // to archive, but the public state must still leave `running`.
            // The request is read again after the published flag: a start
            // that completed since dynoDesired was read is not a stop.
            dynoStartPublished_.store(false, std::memory_order_release);
            dynoRunStatus_.store(
                DynoRunStatus::cancelled, std::memory_order_release);
            {
                const std::scoped_lock lock(dynoMutex_);
                pendingDynoCalibration_.reset();
            }
            dynoSessionActive_.store(false, std::memory_order_release);
        }
        takeTunedCalibration();
        const auto isPaused = paused_.load(std::memory_order_relaxed) && !dynoActive_;
        const auto simulationScale = dynoActive_
            ? 1.0 : std::clamp(timeScale_.load(std::memory_order_relaxed), 0.0, 8.0);
        const auto simulationDt = isPaused ? 0.0 : baseStep.count() * simulationScale;
        auto requestedLoad = std::clamp(load_.load(), 0.0, 1.0);
        double dynoElapsed = 0.0;
        double dynoStartupElapsed = 0.0;
        if (dynoActive_) {
            dynoStartupElapsed_ += baseStep.count();
            dynoStartupElapsed = dynoStartupElapsed_;
            const auto& dynoState = simulator_.state();
            const auto runningThreshold =
                std::max(650.0, config_.idleRpm * 0.82);
            const auto recoveryThreshold =
                std::max(350.0, config_.idleRpm * 0.55);
            {
                // The shaft speed a stall decision reads: the frame mean
                // through the absorber's own 8 rad/s speed filter.
                const auto observedRpm = dynoState.frameAveragedRpm > 0.0
                    ? dynoState.frameAveragedRpm : dynoState.rpm;
                if (std::isfinite(observedRpm))
                    dynoShaftFilteredRpm_ += (std::max(0.0, observedRpm)
                        - dynoShaftFilteredRpm_)
                        * (1.0 - std::exp(-baseStep.count() * 8.0));
            }
            if (!dynoSweeping_) {
                if (activeDynoConfig_.mode == DynoMode::hold)
                    dynoPreparationDestinationRpm_ =
                        dynoHoldRpm_.load(std::memory_order_relaxed);

                // "Stopped" asks the cycle-scale speed too, not one firing
                // dip of the end-of-frame speed. A CP2 pressed during such a
                // dip was once given the starter, 0.18 throttle and a reset
                // brake while it ran at ~2,500 rpm; the throttle transient
                // set the brake swinging until it stalled (journal
                // 2026-12-03). After a recovery the line
                // is the stall line: a light twin near 1,300 rpm dips under
                // the running line within every cycle, so the approach
                // restarted from 1,148 rpm on each dip and never climbed,
                // and a hold below the running line never counted as running.
                const auto engineStopped = dynoState.rpm < runningThreshold
                    && (dynoRecoveryCount_ == 0
                        ? dynoShaftFilteredRpm_ < runningThreshold
                        : dynoShaftFilteredRpm_ < recoveryThreshold);
                // An engine the brake cannot settle again after a recovery
                // (a CP2 at full throttle held at 1,200 rpm, under its idle)
                // ends in the fault, not in 60 s of "Recovering" and a
                // start-up timeout.
                constexpr double recoverySettleDeadlineSeconds = 10.0;
                if (dynoRecoveryCount_ > 0
                    && dynoStartupElapsed_ >= recoverySettleDeadlineSeconds)
                    dynoControllerFailed_ = true;
                if (engineStopped) {
                    // A stopped engine is started without an absorber load.
                    // Re-resetting here also discards any brake integral left
                    // by a failed approach before the starter tries again.
                    starter_.store(true);
                    dynoThrottleCommand_ = 0.18;
                    dynoBrakeTorqueNm_ = 0.0;
                    dynoAbsorber_.reset(dynoState.rpm, 0.0);
                    dynoAbsorberOutput_ = {};
                    // After a recovery the brake's approach starts where the
                    // engine will catch, not at the speed it stalled at: a
                    // target below the running line would pull it back down.
                    if (dynoRecoveryCount_ > 0) {
                        dynoPreparationTargetRpm_ = runningThreshold;
                        dynoRecoverySettledSeconds_ = 0.0;
                    }
                } else {
                    starter_.store(false);
                    // Never connect an already-running engine directly to the
                    // 1,000 rpm point. Slew the absorber command down from the
                    // actual shaft speed, just like an operator progressively
                    // loads a water/eddy-current brake before beginning a run.
                    constexpr double preparationSlewRpmPerSecond = 700.0;
                    dynoPreparationTargetRpm_ = moveTowards(
                        dynoPreparationTargetRpm_,
                        dynoPreparationDestinationRpm_,
                        preparationSlewRpmPerSecond * baseStep.count());
                    // Once the engine has caught, keep the run at the same
                    // WOT operating condition used for every measured point.
                    // Trying to stage at part throttle fights the ECU's idle
                    // bypass on small engines and makes the one-way absorber
                    // alternately contact and release. The progressively
                    // slewed brake target already provides the gentle entry.
                    dynoThrottleCommand_ = 1.0;
                    dynoAbsorberOutput_ = dynoAbsorber_.advance(
                        baseStep.count(), dynoPreparationTargetRpm_,
                        dynoState, 1'000.0);
                    dynoBrakeTorqueNm_ =
                        dynoAbsorberOutput_.brakeTorqueNm;
                    // Starting below the first point follows the already
                    // validated WOT acquisition path immediately. Preparation
                    // exists specifically for the dangerous case: connecting
                    // a high-revving shaft to a 1,000 rpm target. In that case
                    // wait until the slewed controller has brought the filtered
                    // shaft close, then hand over to the precise 60 rpm hold.
                    const auto pullDownComplete =
                        std::abs(dynoPreparationTargetRpm_
                            - dynoPreparationDestinationRpm_) <= 1.0
                        && dynoAbsorberOutput_.filteredRpm
                            <= dynoPreparationDestinationRpm_ + 100.0;
                    // A recovered engine was handed straight back to the
                    // sweep the frame it crossed the running line, at full
                    // throttle and against the target it had just fallen
                    // from, so a brake oscillation that stalled it once could
                    // stall it again on every retry (293 recoveries, journal
                    // 2026-10-23). It now climbs under the slewed brake and
                    // must hold within 100 rpm of the target for a second.
                    auto recoverySettled = true;
                    if (dynoRecoveryCount_ > 0) {
                        constexpr double recoverySettleSeconds = 1.0;
                        const auto nearDestination =
                            std::abs(dynoPreparationTargetRpm_
                                - dynoPreparationDestinationRpm_) <= 1.0
                            && std::abs(dynoAbsorberOutput_.filteredRpm
                                - dynoPreparationDestinationRpm_) <= 100.0;
                        dynoRecoverySettledSeconds_ = nearDestination
                            ? dynoRecoverySettledSeconds_ + baseStep.count()
                            : 0.0;
                        recoverySettled = dynoRecoverySettledSeconds_
                            >= recoverySettleSeconds - 1.0e-9;
                    }
                    if (recoverySettled
                        && (!dynoPullDownRequired_ || pullDownComplete)) {
                        dynoSweeping_ = true;
                        nextSampleRpm_ =
                            dynoPreparationDestinationRpm_;
                        dynoTargetRpm_ = nextSampleRpm_;
                        dynoBrakeTorqueNm_ = 0.0;
                        dynoAbsorber_.reset(
                            dynoState.rpm,
                            dynoState.cycleAveragedTorqueNm);
                        dynoAbsorberOutput_ = {};
                        dynoEstimator_.reset();
                        previousRampEstimate_.reset();
                        hasCompletedBrakeCycleTorque_ = false;
                        dynoCycleTainted_ = true;
                        dynoGateAllowsProgress_ = false;
                        dynoRampPrimed_ = false;
                        pendingDynoInvalidReasons_ =
                            DynoQualityReason::none;
                        starter_.store(false);
                        dynoThrottleCommand_ = 1.0;
                    }
                }
                requestedLoad = 0.0;
            }
            if (dynoSweeping_) {
                dynoElapsed_ += baseStep.count();
                dynoElapsed = dynoElapsed_;
                if (activeDynoConfig_.mode == DynoMode::hold) {
                    // Wheel changes in hold mode are rate limited too; a large
                    // setpoint change cannot become another brake step. A
                    // moving setpoint also starts a fresh measurement window:
                    // torque from the old hold must never be relabelled at the
                    // new target.
                    constexpr double holdSlewRpmPerSecond = 700.0;
                    const auto previousTargetRpm = dynoTargetRpm_;
                    dynoTargetRpm_ = moveTowards(
                        dynoTargetRpm_,
                        dynoHoldRpm_.load(std::memory_order_relaxed),
                        holdSlewRpmPerSecond * baseStep.count());
                    if (std::abs(dynoTargetRpm_ - previousTargetRpm) > 1.0e-9) {
                        dynoTuning_.restart();
                        dynoEstimator_.breakContinuity();
                        previousRampEstimate_.reset();
                        dynoCycleTainted_ = true;
                        dynoGateAllowsProgress_ = false;
                    }
                } else if (activeDynoConfig_.mode
                           == DynoMode::continuousRamp) {
                    // The target is frozen exactly until one complete rolling
                    // window has primed the pull, and on every rejected frame.
                    // The former `target /= 1 + dt` path was not a pause: at
                    // normal speeds it could command a multi-thousand-rpm/s
                    // fall after one weak cycle and invalidate the next bins.
                    if (dynoRampReferenceReady(dynoRampPrimed_,
                            previousRampEstimate_.has_value())
                        && dynoGateAllowsProgress_) {
                        const auto rampCeilingRpm =
                            activeDynoConfig_.sweepCeilingRpm;
                        dynoTargetRpm_ = std::min(rampCeilingRpm,
                            dynoTargetRpm_
                                + activeDynoConfig_.rampRateRpmPerSecond
                                    * baseStep.count());
                    }
                }
                // A stall is the cycle-scale speed falling, not one firing
                // dip: a CP2 held at 1,200 rpm swings hundreds of rpm at the
                // end of its frames, and each dip under 770 was a "stall" (197
                // recoveries in 20 s held at 840, journal 2026-12-03). The
                // end-of-frame speed must still be under the line too, so
                // this fires only where the former test did.
                if (dynoState.rpm < recoveryThreshold
                    && dynoShaftFilteredRpm_ < recoveryThreshold) {
                    // An unexpected weak point must not turn into a permanent
                    // stall. Release the brake, restart if required, and
                    // approach the same target progressively before retrying.
                    dynoSweeping_ = false;
                    ++dynoRecoveryCount_;
                    // The safety net: an engine the brake keeps stalling is
                    // not retried forever. The run ends as a controller
                    // failure the user sees, after this frame's restart.
                    constexpr std::uint32_t maximumDynoRecoveries = 5;
                    if (dynoRecoveryCount_ > maximumDynoRecoveries)
                        dynoControllerFailed_ = true;
                    dynoStartupElapsed_ = 0.0;
                    dynoStartupElapsed = 0.0;
                    dynoPreparationDestinationRpm_ = dynoTargetRpm_;
                    dynoPreparationTargetRpm_ =
                        std::max(dynoState.rpm, runningThreshold);
                    dynoRecoverySettledSeconds_ = 0.0;
                    dynoPullDownRequired_ = false;
                    dynoBrakeTorqueNm_ = 0.0;
                    dynoAbsorber_.reset(dynoState.rpm, 0.0);
                    dynoAbsorberOutput_ = {};
                    dynoEstimator_.breakContinuity();
                    dynoTuning_.interrupted();
                    previousRampEstimate_.reset();
                    hasCompletedBrakeCycleTorque_ = false;
                    dynoCycleTainted_ = true;
                    dynoGateAllowsProgress_ = false;
                    pendingDynoInvalidReasons_ |=
                        DynoQualityReason::recoveryActive;
                    dynoThrottleCommand_ = 0.18;
                    starter_.store(true);
                } else {
                    dynoThrottleCommand_ = 1.0;
                }
                requestedLoad = 0.0;
            }
        }
        if (const auto automatic = automaticShiftingRequest_.exchange(-1, std::memory_order_acq_rel);
            automatic >= 0)
            driveline_.setAutomaticShifting(automatic == 1);
        const auto gearGeneration = gearCommandGeneration_.load(std::memory_order_acquire);
        if (gearGeneration != consumedGearGeneration) {
            consumedGearCommand = gear_.load(std::memory_order_relaxed);
            driveline_.requestGear(consumedGearCommand);
            consumedGearGeneration = gearGeneration;
        }
        // The driver's pedals, with the cruise control's throttle merged in
        // once per frame: the driveline and the arbiter see the same inputs.
        frameDriver_ = driverInputs();
        if (const auto toggles = cruiseToggleRequests_.load(std::memory_order_acquire);
            toggles != cruiseTogglesConsumed_) {
            if ((toggles - cruiseTogglesConsumed_) % 2 == 1) {
                if (cruise_.engaged()) cruise_.cancel();
                else if (!dynoActive_ && driveline_.requestedGear() >= 0)
                    cruise_.engage(vehicleSpeedMps_, frameDriver_.throttle);
            }
            cruiseTogglesConsumed_ = toggles;
        }
        if (dynoActive_) cruise_.cancel();
        if (cruise_.engaged())
            frameDriver_ = cruise_.apply(simulationDt, vehicleSpeedMps_, frameDriver_,
                                         driveline_.requestedGear() >= 0);
        // A pass-by run's driver takes the pedals and the gears.
        {
            const auto restoreShifting = [&] {
                if (passByRestoreAutomatic_) driveline_.setAutomaticShifting(*passByRestoreAutomatic_);
                passByRestoreAutomatic_.reset();
            };
            if (const auto stops = passByStopRequests_.load(std::memory_order_acquire);
                stops != passByStopsConsumed_) {
                passByStopsConsumed_ = stops;
                passByDriver_.stop();
                restoreShifting();
            }
            if (const auto starts = passByStartRequests_.load(std::memory_order_acquire);
                starts != passByStartsConsumed_) {
                passByStartsConsumed_ = starts;
                PassByRunSettings settings;
                {
                    const std::scoped_lock lock(passByMutex_);
                    settings = pendingPassBy_;
                }
                restoreShifting();
                // A held gear is the driver's: the gearbox stops choosing.
                if (settings.gear > 0 && driveline_.automaticShifting()) {
                    passByRestoreAutomatic_ = true;
                    driveline_.setAutomaticShifting(false);
                }
                const auto calibration = ecu_.calibrationStore()->snapshot();
                PassByVehicle vehicle;
                vehicle.idleRpm = config_.idleRpm;
                vehicle.ceilingRpm = std::min(config_.redlineRpm, activeRevLimitRpm(simulator_.config(), *calibration));
                vehicle.gearCount = static_cast<int>(simulator_.config().transmission.gearRatios.size());
                vehicle.automaticGearbox = driveline_.automaticShifting();
                vehicle.launchControlFitted = calibration->scalarOr(calibration::keys::launchLimit, 0.0) > 0.0;
                passByDriver_.start(settings, vehicle);
            }
            if (dynoActive_ && passByDriver_.phase() != PassByPhase::off) {
                passByDriver_.stop();
                restoreShifting();
            }
            passByStarter_ = false;
            if (passByDriver_.driving() && simulationDt > 0.0) {
                cruise_.cancel();
                PassByObservation observation;
                observation.speedMps = vehicleSpeedMps_;
                observation.rpm = simulator_.state().rpm;
                observation.requestedGear = driveline_.requestedGear();
                observation.engagedGear = engagedGear_;
                observation.shiftInProgress = shiftInProgress_;
                const auto command = passByDriver_.step(simulationDt, observation);
                const auto engineBrakeStage = frameDriver_.engineBrakeStage;
                frameDriver_ = command.inputs;
                frameDriver_.engineBrakeStage = engineBrakeStage;
                if (command.requestGear) driveline_.requestGear(*command.requestGear);
                if (command.shiftUp) driveline_.shiftUp();
                passByStarter_ = command.starter;
                if (!passByDriver_.driving()) restoreShifting();
            }
        }
        if (!dynoActive_ && simulationDt > 0.0) {
            updateDriveline(simulationDt, simulator_.state(), requestedLoad);
            // Reflect automatic shifts without ever overwriting a concurrent UI
            // command. A new generation is consumed on the next simulation tick.
            if (gearCommandGeneration_.load(std::memory_order_acquire) == consumedGearGeneration) {
                const auto modelRequest = driveline_.requestedGear();
                auto expected = consumedGearCommand;
                if (gear_.compare_exchange_strong(expected, modelRequest,
                                                  std::memory_order_relaxed,
                                                  std::memory_order_relaxed))
                    consumedGearCommand = modelRequest;
            }
        }
        const auto requestedAudioPhysicsRevision =
            audioPhysicsCalibrationRevision_.load(std::memory_order_acquire);
        if (requestedAudioPhysicsRevision != consumedAudioPhysicsRevision) {
            AudioPhysicsCalibration calibration;
            {
                const std::scoped_lock lock(audioPhysicsCalibrationMutex_);
                calibration = pendingAudioPhysicsCalibration_;
            }
            simulator_.applyAudioPhysicsCalibration(calibration);
            consumedAudioPhysicsRevision = requestedAudioPhysicsRevision;
        }
        consumeLiveExhaustChange();
        consumeLiveCylinderResize();
        consumeLiveSettingsChange();
        consumeLiveIntakeChange();
        consumeLiveCamshaftChange();
        // The bench holds the engine on the dyno; otherwise the driver and
        // the driveline's own devices are arbitrated in one place.
        EngineControls controls;
        controls.ignitionEnabled = ignition_.load();
        controls.starterEngaged = starterCutout_.engaged(starter_.load() || passByStarter_, controls.ignitionEnabled,
                                                         simulator_.state().rpm, simulator_.config());
        controls.exhaustValveMode = exhaustValveMode_.load(std::memory_order_relaxed);
        controls.nitrousArmed = nitrousArmed_.load(std::memory_order_relaxed);
        controls.nitrousButton = nitrousButton_.load(std::memory_order_relaxed);
        controls.nitrousRefills = nitrousRefills_.load(std::memory_order_relaxed);
        if (dynoActive_) {
            controls.throttle = std::max(dynoThrottleCommand_, 0.0);
            controls.load = requestedLoad;
            controls.dynamometerTorqueNm = dynoBrakeTorqueNm_;
            controls.coolingAirSpeedMps = dynoCellFanAirSpeedMps;
        } else {
            VehicleStep vehicle { drivelineOutput_ };
            DriverCommandArbiter::arbitrate(frameDriver_, vehicle);
            applyVehicleStep(controls, vehicle);
        }
        // The 3-D view's gas field: tracked at the angle it shows, or taken
        // as it is when it shows real time. Nothing runs once it stops asking.
        const auto gasFieldRequest = gasFieldRequestSequence_.load(std::memory_order_acquire);
        const auto gasFieldDegrees = gasFieldRequestDegrees_.load(std::memory_order_relaxed);
        const auto gasFieldRequested = gasFieldRequest != gasFieldServedRequest_;
        gasFieldServedRequest_ = gasFieldRequest;
        gasFieldIdleFrames_ = gasFieldRequested ? 0 : gasFieldIdleFrames_ + 1;
        if (gasFieldIdleFrames_ > 60 || gasFieldDegrees < 0.0)
            simulator_.stopGasFieldTracking();
        else
            simulator_.trackGasFieldAngle(gasFieldDegrees);
        // The inspector's oscilloscope, the same way.
        const auto gasProbeRequest = gasProbeRequestSequence_.load(std::memory_order_acquire);
        const auto gasProbePlace = gasProbeRequest_.load(std::memory_order_relaxed);
        gasProbeIdleFrames_ = gasProbeRequest != gasProbeServedRequest_ ? 0 : gasProbeIdleFrames_ + 1;
        gasProbeServedRequest_ = gasProbeRequest;
        if (gasProbeIdleFrames_ > 60 || gasProbePlace < 0)
            simulator_.stopGasProbe();
        else
            simulator_.probeGasField(static_cast<std::int32_t>(gasProbePlace / 256),
                                     static_cast<std::uint8_t>(gasProbePlace % 256));
        auto frame = simulationDt > 0.0 ? simulator_.step(simulationDt, controls) : SimulationFrame { simulator_.state() };
        // The run's place goes to the audio (publishAudioFrame, below) with
        // this frame: filled with the driveline's figures further down, it
        // reached the audio as no run at all.
        frame.state.passByPhase = static_cast<std::uint8_t>(passByDriver_.phase());
        frame.state.passByPositionM = passByDriver_.positionM();
        frame.state.passBySeconds = passByDriver_.runSeconds();
        frame.state.passBySoundGain = passByDriver_.soundGain();
        if (gasFieldRequested && gasFieldDegrees < 0.0 && simulationDt > 0.0)
            simulator_.captureGasFieldNow();
        if (simulator_.gasField().sequence != gasFieldPublished_) {
            // Never wait for the view: a frame it holds the lock is skipped.
            const std::unique_lock lock(gasFieldMutex_, std::try_to_lock);
            if (lock.owns_lock()) {
                gasFieldMailbox_ = simulator_.gasField();
                gasFieldPublished_ = gasFieldMailbox_.sequence;
            }
        }
        if (simulator_.gasProbe().element >= 0 && simulator_.gasProbe().sequence != gasProbePublished_) {
            const std::unique_lock lock(gasProbeMutex_, std::try_to_lock);
            if (lock.owns_lock()) {
                gasProbeMailbox_ = simulator_.gasProbe();
                gasProbePublished_ = gasProbeMailbox_.sequence;
            }
        }
        if (simulationDt > 0.0) {
            const auto simulationStart = frame.state.simulationTimeSeconds - simulationDt;
            const auto publicationWindow = publicationTimeline.beginWindow(
                realtimeSeconds, baseStep.count(),
                std::chrono::duration<double>(Clock::now() - clockEpoch).count(),
                maximumPublicationAgeSeconds);
            for (std::size_t index = 0; index < frame.firingEventCount; ++index) {
                frame.firingEvents[index].timeSeconds = publicationWindow.mapSimulationTime(
                    frame.firingEvents[index].timeSeconds, simulationStart, simulationDt);
            }
            CylinderPressureSample pressureSample;
            while (simulator_.tryPopCylinderPressureSample(pressureSample)) {
                pressureSample.timeSeconds = publicationWindow.mapSimulationTime(
                    pressureSample.timeSeconds, simulationStart, simulationDt);
                if (pressureSample.chunkIndex == 0)
                    publishingPressureFrame =
                        pressureSample.timeSeconds + 1.0e-12 >= nextPressurePublishTime;
                if (publishingPressureFrame) {
                    if (!pressureQueue_->tryPush(pressureSample))
                        droppedPressureSamples_.fetch_add(1, std::memory_order_relaxed);
                    if (pressureSample.chunkIndex + 1U >= pressureSample.chunkCount)
                        nextPressurePublishTime = pressureSample.timeSeconds + minimumPressurePublishInterval;
                }
            }
            ExhaustAcousticSample acousticSample;
            while (simulator_.tryPopExhaustAcousticSample(acousticSample)) {
                acousticSample.timeSeconds = publicationWindow.mapSimulationTime(
                    acousticSample.timeSeconds, simulationStart, simulationDt);
                for (std::size_t eventIndex = 0;
                     eventIndex < acousticSample.reactionEventCount; ++eventIndex) {
                    acousticSample.reactionEvents[eventIndex].timeSeconds =
                        publicationWindow.mapSimulationTime(
                            acousticSample.reactionEvents[eventIndex].timeSeconds,
                            simulationStart, simulationDt);
                }
                if (!exhaustAcousticQueue_->tryPush(acousticSample))
                    droppedExhaustAcousticSamples_.fetch_add(
                        1, std::memory_order_relaxed);
            }
            if (frame.droppedCylinderPressureSampleCount > 0)
                droppedPressureSamples_.fetch_add(frame.droppedCylinderPressureSampleCount,
                                                  std::memory_order_relaxed);
            if (frame.droppedExhaustAcousticSampleCount > 0)
                droppedExhaustAcousticSamples_.fetch_add(
                    frame.droppedExhaustAcousticSampleCount,
                    std::memory_order_relaxed);
        }
        publishAudioFrame(audioState_, frame.state, {
            isPaused, controls.starterEngaged,
            std::abs(engineClutchTorqueNm_)
                / std::max(20.0, simulator_.config().transmission.maxClutchTorqueNm),
            dynoActive_ ? 1.0 : timeScale_.load(std::memory_order_relaxed) });
        if (dynoActive_ && dynoSweeping_) {
            // Observe the POST-step shaft state. The old acquisition gate used
            // the pre-step absorber output with post-step engine telemetry;
            // moving this controller update here keeps contact, acceleration,
            // limiter state and completed-cycle events on one time boundary.
            // A ramp accepts up to the gate's explicit tracking-error band.
            // Keep the captured one-way brake engaged over that same band;
            // releasing it at the 60 rpm steady-state threshold forced a full
            // 0.25 s re-prime almost every 50 rpm bin despite an otherwise
            // valid 500 rpm/s pull.
            const auto dynoContactBandRpm =
                activeDynoConfig_.mode == DynoMode::continuousRamp
                ? dynoQualityGate_.config().rampMaximumSpeedErrorRpm
                : dynoQualityGate_.config().steadyMaximumSpeedErrorRpm;
            dynoAbsorberOutput_ = dynoAbsorber_.advance(
                baseStep.count(), dynoTargetRpm_, frame.state,
                dynoContactBandRpm);
            dynoBrakeTorqueNm_ = dynoAbsorberOutput_.brakeTorqueNm;

            const auto acquisitionMode = activeDynoConfig_.mode;
            const auto holding = acquisitionMode == DynoMode::hold;
            const auto rampingSweep =
                acquisitionMode == DynoMode::continuousRamp;
            const auto rampRate =
                activeDynoConfig_.rampRateRpmPerSecond;
            const auto gateInput = [&](double cycleTorqueNm,
                                       double measuredRpm,
                                       bool cycleContinuous) noexcept {
                DynoQualityGateInput input;
                input.mode = acquisitionMode;
                input.targetRpm = dynoTargetRpm_;
                input.measuredRpm = measuredRpm;
                input.rampRateRpmPerSecond = rampRate;
                input.measuredCycleTorqueNm = cycleTorqueNm;
                input.prepared = true;
                input.protocolReady = true;
                input.recoveryActive = false;
                input.cycleContinuous = cycleContinuous;
                input.rampPrimed = dynoRampReferenceReady(
                    dynoRampPrimed_, previousRampEstimate_.has_value());
                return input;
            };
            const auto storePoint = [&](const DynoPoint& point,
                                        bool replaceHoldPoint) {
                const std::scoped_lock lock(dynoMutex_);
                if (replaceHoldPoint && !currentRun_.points.empty())
                    currentRun_.points.front() = point;
                else
                    currentRun_.points.push_back(point);
                if (!point.valid) return;
                if (replaceHoldPoint) {
                    currentRun_.points.resize(1);
                    currentRun_.calibrationRevision = dynoCalibrationRevision_;
                    currentRun_.peakTorqueNm = point.torqueNm;
                    currentRun_.peakPowerKw = point.powerKw;
                    currentRun_.peakCorrectedTorqueNm = point.correctedTorqueNm;
                    currentRun_.peakCorrectedPowerKw = point.correctedPowerKw;
                } else {
                    currentRun_.peakTorqueNm = std::max(
                        currentRun_.peakTorqueNm, point.torqueNm);
                    currentRun_.peakPowerKw = std::max(
                        currentRun_.peakPowerKw, point.powerKw);
                    currentRun_.peakCorrectedTorqueNm = std::max(
                        currentRun_.peakCorrectedTorqueNm,
                        point.correctedTorqueNm);
                    currentRun_.peakCorrectedPowerKw = std::max(
                        currentRun_.peakCorrectedPowerKw,
                        point.correctedPowerKw);
                }
            };

            if (frame.droppedCompletedBrakeCycleSampleCount > 0) {
                droppedBrakeCycleSamples_.fetch_add(
                    frame.droppedCompletedBrakeCycleSampleCount,
                    std::memory_order_relaxed);
                dynoEstimator_.breakContinuity();
                previousRampEstimate_.reset();
                dynoCycleTainted_ = true;
                dynoGateAllowsProgress_ = false;
                latestDynoQualityReasons_ |=
                    DynoQualityReason::discontinuousCycle;
                pendingDynoInvalidReasons_ |=
                    DynoQualityReason::discontinuousCycle;
            }

            // Every rejected observation taints its complete cycle, including
            // a tracking excursion which recovers before the cycle boundary;
            // they also freeze a ramp immediately instead of waiting for its
            // boundary event. Cycle continuity itself is evaluated at the
            // boundary below, hence `true` in this instantaneous observation.
            const auto liveGate = dynoQualityGate_.evaluate(
                gateInput(hasCompletedBrakeCycleTorque_
                        ? lastCompletedBrakeCycleTorqueNm_ : 0.0,
                    dynoAbsorberOutput_.filteredRpm,
                    true),
                frame.state, dynoAbsorberOutput_);
            latestDynoQualityReasons_ = liveGate.reasons;
            if (!liveGate.accepted()) {
                dynoGateAllowsProgress_ = false;
                if (liveGate.taintsCycle()) {
                    dynoCycleTainted_ = true;
                    pendingDynoInvalidReasons_ |= liveGate.reasons;
                }
            } else {
                dynoGateAllowsProgress_ = !rampingSweep
                    || (!dynoCycleTainted_
                        && dynoRampReferenceReady(dynoRampPrimed_,
                            previousRampEstimate_.has_value())
                        && dynoEstimator_.estimate().quality
                            == DynoEstimateQuality::ready);
            }

            for (std::size_t sampleIndex = 0;
                 sampleIndex < frame.completedBrakeCycleSampleCount;
                 ++sampleIndex) {
                const auto& cycle =
                    frame.completedBrakeCycleSamples[sampleIndex];
                const auto update = dynoEstimator_.push(
                    cycle, dynoTelemetry(frame.state));
                lastCompletedBrakeCycleTorqueNm_ = cycle.meanTorqueNm;
                hasCompletedBrakeCycleTorque_ = cycle.numericallyValid;
                const auto cycleSequenceContinuous =
                    update.acceptance == DynoCycleAcceptance::accepted
                    && !dynoCycleTainted_;
                const auto cycleGate = dynoQualityGate_.evaluate(
                    gateInput(cycle.meanTorqueNm,
                              update.estimate.meanRpm > 0.0
                                ? update.estimate.meanRpm
                                : cycle.meanRpm,
                              cycleSequenceContinuous),
                    frame.state, dynoAbsorberOutput_);
                latestDynoQualityReasons_ = cycleGate.reasons;
                dynoCycleTainted_ = false;
                if (update.acceptance != DynoCycleAcceptance::accepted
                    || !cycleGate.accepted()) {
                    pendingDynoInvalidReasons_ |= cycleGate.reasons;
                    dynoEstimator_.breakContinuity();
                    previousRampEstimate_.reset();
                    dynoGateAllowsProgress_ = false;
                    if (rampingSweep && dynoRampPrimed_) {
                        // A failed observation is not a zero-torque data point.
                        // Hold the next unmeasured grid speed and reacquire it
                        // from a new continuous window. Advancing the bin index
                        // here permanently baked contact/limiter transients into
                        // the archived curve as isolated holes or spikes.
                        dynoTargetRpm_ = std::min(
                            nextSampleRpm_, activeDynoConfig_.sweepCeilingRpm);
                    }
                    continue;
                }

                if (holding)
                    dynoTuning_.push(cycle.meanTorqueNm * atmosphericCorrection(config_),
                                     cycle.durationSeconds);
                const auto estimate = update.estimate;
                if (estimate.quality != DynoEstimateQuality::ready
                    || estimate.capacityLimited) {
                    dynoGateAllowsProgress_ = !rampingSweep;
                    continue;
                }
                dynoGateAllowsProgress_ = true;
                const auto ceilingRpm =
                    activeDynoConfig_.sweepCeilingRpm;

                if (rampingSweep) {
                    const auto binWidthRpm =
                        activeDynoConfig_.binWidthRpm;
                    if (!dynoRampPrimed_) {
                        const auto entryRpm =
                            activeDynoConfig_.sweepEntryRpm;
                        // Priming is a steady hold, even though the following
                        // acquisition is transient. Do not label a window up
                        // to 150 rpm away as the entry point.
                        if (std::abs(estimate.meanRpm - entryRpm)
                            > 0.5 * binWidthRpm)
                            continue;
                        storePoint(makeDynoPoint(
                            config_, estimate, entryRpm, true), false);
                        dynoRampPrimed_ = true;
                        nextSampleRpm_ = entryRpm + binWidthRpm;
                        previousRampEstimate_ = estimate;
                        pendingDynoInvalidReasons_ =
                            DynoQualityReason::none;
                        continue;
                    }
                    if (!previousRampEstimate_) {
                        // Recovery deliberately holds `nextSampleRpm_`. Admit a
                        // fresh point only once a complete rolling window is
                        // centred on that unmeasured bin; rejected intervals
                        // remain quality telemetry, never curve coordinates.
                        if (std::abs(estimate.meanRpm - nextSampleRpm_)
                                > 0.5 * binWidthRpm)
                            continue;
                        storePoint(makeDynoPoint(
                            config_, estimate, nextSampleRpm_, true), false);
                        previousRampEstimate_ = estimate;
                        nextSampleRpm_ += binWidthRpm;
                        pendingDynoInvalidReasons_ =
                            DynoQualityReason::none;
                        continue;
                    }
                    const auto previous = *previousRampEstimate_;
                    const auto rpmDelta = estimate.meanRpm - previous.meanRpm;
                    if (rpmDelta > 1.0e-9) {
                        while (nextSampleRpm_ <= ceilingRpm + 1.0e-9
                               && nextSampleRpm_
                                    <= estimate.meanRpm + 1.0e-9) {
                            if (nextSampleRpm_
                                < previous.meanRpm - 1.0e-9) {
                                // Rotor overshoot cannot be relabelled as the
                                // missed lower-speed bin. Reacquire that bin.
                                dynoTargetRpm_ = nextSampleRpm_;
                                dynoEstimator_.breakContinuity();
                                previousRampEstimate_.reset();
                                dynoGateAllowsProgress_ = false;
                                break;
                            } else {
                                const auto fraction =
                                    (nextSampleRpm_ - previous.meanRpm)
                                    / rpmDelta;
                                const auto atBin = interpolateEstimate(
                                    previous, estimate, fraction,
                                    nextSampleRpm_);
                                storePoint(makeDynoPoint(
                                    config_, atBin,
                                    nextSampleRpm_, true), false);
                            }
                            nextSampleRpm_ += binWidthRpm;
                        }
                        if (previousRampEstimate_) {
                            previousRampEstimate_ = estimate;
                            pendingDynoInvalidReasons_ =
                                DynoQualityReason::none;
                        }
                    }
                    if (dynoTargetRpm_ >= ceilingRpm - 1.0e-9
                        && nextSampleRpm_ > ceilingRpm + 1.0e-9)
                        dynoCompleted_.store(
                            true, std::memory_order_relaxed);
                    continue;
                }

                const auto point = makeDynoPoint(
                    config_, estimate, estimate.meanRpm, false);
                if (holding) {
                    // Hold is one live aggregate, not an ever-growing curve at
                    // a repeated abscissa. The UI may later render its temporal
                    // stability separately without inventing torque/RPM data.
                    storePoint(point, true);
                    continue;
                }

                storePoint(point, false);
                if (dynoTargetRpm_ >= ceilingRpm - 1.0e-6) {
                    dynoCompleted_.store(true, std::memory_order_relaxed);
                } else {
                    dynoTargetRpm_ = std::min(
                        ceilingRpm, dynoTargetRpm_ + 250.0);
                    nextSampleRpm_ = dynoTargetRpm_;
                    dynoEstimator_.reset();
                    previousRampEstimate_.reset();
                    dynoCycleTainted_ = true;
                    dynoGateAllowsProgress_ = false;
                }
                // A high-speed diagnostic step can theoretically contain more
                // than one cycle; every remaining sample belongs to the old
                // setpoint and must not leak into the new stepped window.
                break;
            }
        }
        for (std::size_t index = 0; index < frame.firingEventCount; ++index)
            if (!eventQueue_.tryPush(frame.firingEvents[index])) droppedEvents_.fetch_add(1, std::memory_order_relaxed);
        if (frame.droppedFiringEventCount > 0)
            droppedEvents_.fetch_add(frame.droppedFiringEventCount, std::memory_order_relaxed);
        {
            frame.state.gear = engagedGear_;
            frame.state.continuouslyVariable = driveline_.continuouslyVariable();
            frame.state.gearCount = frame.state.continuouslyVariable
                ? 1 : static_cast<int>(simulator_.config().transmission.gearRatios.size());
            frame.state.gearboxRatio = drivelineOutput_.gearboxRatio;
            frame.state.clutchPressure = effectiveClutchPressure_;
            frame.state.vehicleSpeedMps = vehicleSpeedMps_;
            frame.state.vehicleDistanceM = vehicleDistanceM_;
            frame.state.fuelEconomyLitresPer100Km = vehicleDistanceM_ > 10.0
                ? frame.state.fuelConsumedLitres * 100'000.0 / vehicleDistanceM_ : 0.0;
            if (const auto resets = tripResetRequests_.load(std::memory_order_acquire);
                resets != tripResetsConsumed_) {
                tripStartDistanceM_ = vehicleDistanceM_;
                tripStartFuelLitres_ = frame.state.fuelConsumedLitres;
                tripResetsConsumed_ = resets;
            }
            frame.state.fuelFlowLitresPerHour = frame.state.fuelFlowGramsPerSecond * 3.6
                / config_.fuelProperties.densityKgPerL;
            // Instant economy needs a road speed; below walking pace a
            // litres-per-hour figure says more and the UI shows that instead.
            frame.state.instantFuelEconomyLitresPer100Km = vehicleSpeedMps_ >= 1.0
                ? frame.state.fuelFlowLitresPerHour / (vehicleSpeedMps_ * 3.6) * 100.0 : 0.0;
            frame.state.tripDistanceM = std::max(0.0, vehicleDistanceM_ - tripStartDistanceM_);
            frame.state.tripFuelLitres = std::max(0.0,
                frame.state.fuelConsumedLitres - tripStartFuelLitres_);
            frame.state.tripFuelEconomyLitresPer100Km = frame.state.tripDistanceM >= 100.0
                ? frame.state.tripFuelLitres * 100'000.0 / frame.state.tripDistanceM : 0.0;
            frame.state.automaticShifting = driveline_.automaticShifting();
            frame.state.cruiseEngaged = cruise_.engaged();
            frame.state.cruiseSetSpeedMps = cruise_.setSpeedMps();
            frame.state.wheelTorqueNm = wheelTorqueNm_;
            frame.state.drivelineLoadTorqueNm = drivelineLoadTorqueNm_;
            frame.state.clutchTorqueNm = -engineClutchTorqueNm_;
            frame.state.clutchSlipRpm = clutchSlipRpm_;
            frame.state.drivelineReflectedInertiaKgM2 =
                drivelineReflectedInertiaKgM2_;
            frame.state.shiftProgress = shiftProgress_;
            frame.state.shiftInProgress = shiftInProgress_;
            frame.state.brakePressure = drivelineOutput_.brakePressure;
            frame.state.brakeForceN = drivelineOutput_.brakeForceN;
            frame.state.requestedRoadLoad = drivelineOutput_.requestedLoad;
            frame.state.roadLoadForceN = drivelineOutput_.roadLoadForceN;
            frame.state.tireLongitudinalForceN = drivelineOutput_.tireForceN;
            frame.state.drivenAxleNormalForceN =
                drivelineOutput_.drivenAxleNormalForceN;
            frame.state.longitudinalAccelerationMps2 =
                drivelineOutput_.longitudinalAccelerationMps2;
            frame.state.tractionLimited = drivelineOutput_.tractionLimited;
            frame.state.clutchTemperatureC = drivelineOutput_.clutchTemperatureC;
            frame.state.clutchDissipatedEnergyJoules = drivelineOutput_.clutchDissipatedEnergyJoules;
            frame.state.clutchPowerLossKw = drivelineOutput_.clutchPowerLossKw;
            frame.state.drivelineStoredEnergyJoules = drivelineOutput_.storedEnergyJoules
                + 0.5 * engineInertiaKgM2_
                    * frame.state.angularVelocityRadPerSecond * frame.state.angularVelocityRadPerSecond;
            frame.state.drivelineEnergyResidualJoules = drivelineOutput_.energyResidualJoules;
            const auto displayedDynoMode = dynoActive_
                ? activeDynoConfig_.mode : dynoMode();
            frame.state.dynoMode = displayedDynoMode;
            frame.state.dynoRunStatus = dynoRunStatus_.load(
                std::memory_order_acquire);
            frame.state.dynoPhase = !dynoActive_
                ? (frame.state.dynoRunStatus == DynoRunStatus::idle
                    ? DynoPhase::idle : DynoPhase::terminal)
                : (!dynoSweeping_.load(std::memory_order_relaxed)
                    ? (dynoRecoveryCount_ > 0
                        ? DynoPhase::recovery : DynoPhase::preparing)
                    : DynoPhase::acquiring);
            frame.state.dynoHoldRpm = dynoHoldRpm_.load(
                std::memory_order_relaxed);
            frame.state.dynoHoldEnabled =
                displayedDynoMode == DynoMode::hold;
            frame.state.dynoRampEnabled =
                displayedDynoMode == DynoMode::continuousRamp;
            frame.state.dynoRampRpmPerSecond = dynoActive_
                ? activeDynoConfig_.rampRateRpmPerSecond
                : dynoRampRpmPerSecond_.load(std::memory_order_relaxed);
            frame.state.dynoActive = dynoActive_;
            frame.state.dynoPreparing = dynoActive_
                && !dynoSweeping_.load(std::memory_order_relaxed);
            frame.state.dynoTargetRpm = frame.state.dynoPreparing
                ? dynoPreparationDestinationRpm_ : dynoTargetRpm_;
            frame.state.dynoControllerTargetRpm = frame.state.dynoPreparing
                ? dynoPreparationTargetRpm_ : dynoTargetRpm_;
            frame.state.dynoFilteredAccelerationRpmPerSecond =
                dynoAbsorberOutput_.filteredAccelerationRpmPerSecond;
            frame.state.dynoBrakeTorqueNm = dynoBrakeTorqueNm_;
            frame.state.dynoBrakeContactFraction =
                dynoAbsorberOutput_.contactFraction;
            frame.state.dynoAbsorberSaturatedLow =
                dynoAbsorberOutput_.saturatedLow;
            frame.state.dynoAbsorberSaturatedHigh =
                dynoAbsorberOutput_.saturatedHigh;
            frame.state.dynoQualityReasons =
                static_cast<std::uint32_t>(latestDynoQualityReasons_);
            frame.state.dynoTuning = dynoActive_ && displayedDynoMode == DynoMode::hold
                ? dynoTuning_.readout() : DynoTuningReadout {};
            const auto& dynoEstimate = dynoEstimator_.estimate();
            frame.state.dynoMeasurementReady =
                dynoEstimate.quality == DynoEstimateQuality::ready
                && dynoEstimate.continuous
                && !dynoEstimate.capacityLimited;
            frame.state.dynoAcceptedCycleCount =
                static_cast<std::uint32_t>(std::min<std::size_t>(
                    dynoEstimate.cycleCount,
                    std::numeric_limits<std::uint32_t>::max()));
            frame.state.dynoWindowDurationSeconds =
                dynoEstimate.durationSeconds;
            frame.state.dynoWindowMeanRpm = dynoEstimate.meanRpm;
            frame.state.dynoWindowMinimumRpm = dynoEstimate.minRpm;
            frame.state.dynoWindowMaximumRpm = dynoEstimate.maxRpm;
            const auto sweepStartRpm = dynoActive_
                ? activeDynoConfig_.sweepEntryRpm
                : sweepEntryRpm(config_, frame.state.activeRevLimitRpm);
            const auto sweepCeiling = dynoActive_
                ? activeDynoConfig_.sweepCeilingRpm
                : sweepCeilingRpm(config_, frame.state.activeRevLimitRpm);
            const auto sweepRangeRpm = std::max(
                1.0, sweepCeiling - sweepStartRpm);
            frame.state.dynoProgress = displayedDynoMode == DynoMode::hold
                ? (frame.state.dynoPreparing ? 0.0 : 1.0)
                : std::clamp((dynoTargetRpm_ - sweepStartRpm)
                    / sweepRangeRpm, 0.0, 1.0);
            frame.state.dynoRecoveryCount = dynoRecoveryCount_;
            const std::scoped_lock lock(snapshotMutex_);
            snapshot_ = frame.state;
        }
        const auto maximumDynoDurationSeconds = dynoActive_
            ? activeDynoConfig_.maximumDurationSeconds
            : dynoMaximumDurationSeconds_.load(std::memory_order_relaxed);
        const auto dynoStartupTimedOut = !dynoSweeping_.load(std::memory_order_relaxed)
            && dynoStartupElapsed >= maximumDynoDurationSeconds;
        if (dynoActive_ && dynoCompleted_.load(std::memory_order_relaxed)) {
            dynoRequestedRunning_.store(false, std::memory_order_release);
            finishDynoSession(
                DynoRunStatus::completed,
                DynoStopReason::sweepCeilingReached);
        } else if (dynoActive_ && dynoControllerFailed_) {
            dynoRequestedRunning_.store(false, std::memory_order_release);
            finishDynoSession(
                DynoRunStatus::invalid,
                DynoStopReason::controllerFailure);
        } else if (dynoActive_ && dynoStartupTimedOut) {
            dynoRequestedRunning_.store(false, std::memory_order_release);
            finishDynoSession(
                DynoRunStatus::timedOut,
                DynoStopReason::startupTimeout);
        } else if (dynoActive_ && activeDynoConfig_.mode != DynoMode::hold
                   && dynoElapsed >= maximumDynoDurationSeconds) {
            // A held speed lasts until its operator ends it.
            dynoRequestedRunning_.store(false, std::memory_order_release);
            finishDynoSession(
                DynoRunStatus::timedOut,
                DynoStopReason::acquisitionTimeout);
        }
        const auto now = Clock::now();
        const auto workFraction =
            std::chrono::duration<double>(now - iterationStart).count()
            / baseStep.count();
        const auto producerTime = std::chrono::duration<double>(now - clockEpoch).count();
        audioState_.producerTimeNanoseconds.store(static_cast<std::uint64_t>(std::max(0.0, producerTime) * 1.0e9),
                                                  std::memory_order_release);
        // Accounted before the free-run escape below, so the instrumentation
        // mode reports capacity by the same arithmetic the throttled mode
        // reports delivery -- the throttle is the only difference between them.
        ++paceWindowIterations;
        if (const auto paceElapsed =
                std::chrono::duration<double>(now - paceWindowStart).count();
            paceElapsed >= paceWindowSeconds) {
            realtimeFactor_.store(
                static_cast<double>(paceWindowIterations) * baseStep.count()
                    / paceElapsed,
                std::memory_order_relaxed);
            paceWindowStart = now;
            paceWindowIterations = 0;
        }
        // Instrumentation escape hatch (see setRealtimeThrottleEnabled): with
        // the throttle off the loop free-runs, so the realtime factor stops
        // saturating at 1.0 and reads as capacity instead. The deadline is
        // carried forward to `now` so the overrun counter does not fill with
        // self-inflicted lateness that means nothing in this mode.
        if (!realtimeThrottleEnabled_.load(std::memory_order_relaxed)) {
            if (loadGovernor.reset()) {
                simulator_.setIntakeWallHeatUpdateIntervalSeconds(
                    normalIntakeWallHeatIntervalSeconds);
                realtimeLoadProtectionActive_.store(
                    false, std::memory_order_relaxed);
            }
            deadline = now;
            continue;
        }
        const auto missedDeadline = now > deadline;
        const auto protectionAllowed =
            realtimeLoadProtectionEnabled_.load(std::memory_order_relaxed)
            && !dynoActive_ && !isPaused;
        if (!protectionAllowed) {
            if (loadGovernor.reset()) {
                simulator_.setIntakeWallHeatUpdateIntervalSeconds(
                    normalIntakeWallHeatIntervalSeconds);
                realtimeLoadProtectionActive_.store(
                    false, std::memory_order_relaxed);
            }
        } else if (loadGovernor.observe(missedDeadline, workFraction)) {
            simulator_.setIntakeWallHeatUpdateIntervalSeconds(
                loadGovernor.active()
                    ? protectedIntakeWallHeatIntervalSeconds
                    : normalIntakeWallHeatIntervalSeconds);
            realtimeLoadProtectionActive_.store(
                loadGovernor.active(), std::memory_order_relaxed);
            if (loadGovernor.active())
                realtimeLoadProtectionActivations_.fetch_add(
                    1, std::memory_order_relaxed);
        }
        if (missedDeadline) {
            timingOverruns_.fetch_add(1, std::memory_order_relaxed);
            const auto lateness = std::chrono::duration<double>(now - deadline).count();
            auto previousMaximum = maximumTimingLatenessSeconds_.load(std::memory_order_relaxed);
            while (lateness > previousMaximum
                && !maximumTimingLatenessSeconds_.compare_exchange_weak(
                    previousMaximum, lateness, std::memory_order_relaxed)) {}
        }
        if (now > deadline + std::chrono::duration_cast<Clock::duration>(baseStep * 4.0)) {
            deadline = now;
        }
        std::this_thread::sleep_until(deadline);
    }
}
} // namespace enginelab
