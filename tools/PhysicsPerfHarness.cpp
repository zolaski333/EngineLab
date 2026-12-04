#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/SavedEngines.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/foundation/EngineTypes.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/simulation/DynoAbsorberController.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
struct StepMetrics final {
    double actualRpm {};
    double meanMicroseconds {};
    double p50Microseconds {};
    double p95Microseconds {};
    double maximumMicroseconds {};
    double meanSubsteps {};
    double meanExhaustTemperatureC {};
    double meanImepBar {};
    double peakCylinderPressureBar {};
    double meanLambda {};
    double meanTorqueNm {};
    double meanPowerKw {};
    double meanVolumetricEfficiency {};
    double meanManifoldKpa {};
    double meanExhaustKpa {};
    double meanIntakeRunnerKpa {};
    double meanIntakeMgPerCycle {};
    double meanTrappedMg {};
    double meanResidualFraction {};
    double meanAirMgPerCycle {};
};

bool containsCaseInsensitive(const std::string& text, const std::string& filter) {
    const auto lower = [](unsigned char value) { return static_cast<char>(std::tolower(value)); };
    std::string loweredText(text.size(), '\0');
    std::string loweredFilter(filter.size(), '\0');
    std::transform(text.begin(), text.end(), loweredText.begin(), lower);
    std::transform(filter.begin(), filter.end(), loweredFilter.begin(), lower);
    return loweredText.find(loweredFilter) != std::string::npos;
}

StepMetrics measurePoint(
    enginelab::EngineSimulator& simulator,
    const enginelab::EngineConfig& config, double targetRpm) {
    constexpr double dt = 1.0 / 240.0;
    constexpr int settleSteps = static_cast<int>(5.0 / dt);
    constexpr int sampleSteps = static_cast<int>(1.25 / dt);
    enginelab::DynoAbsorberController absorber(config);
    absorber.reset(
        simulator.state().rpm, simulator.state().torqueNm);
    std::vector<double> timings;
    timings.reserve(sampleSteps);
    auto rpmSum = 0.0;
    auto substepSum = 0.0;
    auto exhaustSum = 0.0;
    auto imepSum = 0.0;
    auto lambdaSum = 0.0;
    auto peakCylinderBar = 0.0;
    auto torqueSum = 0.0;
    auto powerSum = 0.0;
    auto veSum = 0.0;
    auto mapSum = 0.0, exhSum = 0.0, runnerSum = 0.0;
    auto intakeMgSum = 0.0, trappedSum = 0.0, residualSum = 0.0, airMgSum = 0.0;
    auto cylSamples = 0.0;
    for (int step = 0; step < settleSteps + sampleSteps; ++step) {
        const auto absorberOutput = absorber.advance(
            dt, targetRpm, simulator.state());
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = simulator.state().rpm < 550.0;
        controls.throttle = 1.0;
        controls.dynamometerTorqueNm =
            absorberOutput.brakeTorqueNm;
        const auto begin = std::chrono::steady_clock::now();
        const auto frame = simulator.step(dt, controls);
        const auto end = std::chrono::steady_clock::now();
        if (step >= settleSteps) {
            timings.push_back(std::chrono::duration<double, std::micro>(end - begin).count());
            rpmSum += frame.state.rpm;
            substepSum += static_cast<double>(frame.state.solverSubsteps);
            exhaustSum += frame.state.exhaustTemperatureC;
            imepSum += frame.state.indicatedMeanEffectivePressureBar;
            lambdaSum += frame.state.lambda;
            torqueSum += frame.state.cycleAveragedTorqueNm;
            powerSum += frame.state.cycleAveragedPowerKw;
            veSum += frame.state.volumetricEfficiency;
            mapSum += frame.state.manifoldPressureKpa;
            exhSum += frame.state.exhaustPressureKpa;
            runnerSum += frame.state.intakeRunnerPressureKpa;
            airMgSum += frame.state.airMassMgPerCycle;
            for (std::size_t c = 0; c < frame.state.cylinderStateCount; ++c) {
                intakeMgSum += frame.state.cylinderStates[c].intakeFlowMgPerCycle;
                trappedSum += frame.state.cylinderStates[c].trappedMassMg;
                residualSum += frame.state.cylinderStates[c].residualGasFraction;
                cylSamples += 1.0;
            }
            for (std::size_t c = 0; c < frame.state.cylinderStateCount; ++c)
                peakCylinderBar = std::max(peakCylinderBar,
                    frame.state.cylinderStates[c].pressureEstimateBar);
        }
    }
    std::sort(timings.begin(), timings.end());
    auto mean = 0.0;
    for (const auto timing : timings) mean += timing;
    mean /= static_cast<double>(timings.size());
    const auto percentile = [&timings](double fraction) {
        const auto index = static_cast<std::size_t>(fraction * static_cast<double>(timings.size() - 1));
        return timings[index];
    };
    return {
        rpmSum / static_cast<double>(timings.size()),
        mean,
        percentile(0.50),
        percentile(0.95),
        timings.back(),
        substepSum / static_cast<double>(timings.size()),
        exhaustSum / static_cast<double>(timings.size()),
        imepSum / static_cast<double>(timings.size()),
        peakCylinderBar,
        lambdaSum / static_cast<double>(timings.size()),
        torqueSum / static_cast<double>(timings.size()),
        powerSum / static_cast<double>(timings.size()),
        veSum / static_cast<double>(timings.size()),
        mapSum / static_cast<double>(timings.size()),
        exhSum / static_cast<double>(timings.size()),
        runnerSum / static_cast<double>(timings.size()),
        intakeMgSum / std::max(1.0, cylSamples),
        trappedSum / std::max(1.0, cylSamples),
        residualSum / std::max(1.0, cylSamples),
        airMgSum / static_cast<double>(timings.size())
    };
}


/**
 * Dump one cylinder's gas-exchange cycle at crank resolution (`--trace rpm`).
 *
 * The swept CSV above reports cycle averages, and a cycle average cannot tell a
 * healthy engine from one that fills with hot gas: it reports what went in, not
 * what state it was in. This mode settles the engine at a speed under the same
 * wide-open dyno as measurePoint(), then continues at 1/48 of the frame step so
 * consecutive rows are ~2 deg of crank apart, and prints the charge state on
 * both sides of the intake valve.
 *
 * Reading it: the columns that matter are `irt_c` (intake runner charge
 * temperature) against `cyl_mass_mg` (trapped mass). Filling failures show up
 * there as a density problem long before they show up as a pressure one -- the
 * runner sitting at 333 degC while the manifold reads a healthy 96 kPa is what
 * exposed the jet-momentum defect in physics-audit.md (archive/docs-2026-09 tag).
 *
 * The `residual` column is NOT a residual. It is
 * `CylinderState::residualGasFraction`, the INSTANTANEOUS burned mole fraction,
 * which reads ~1.0 for the whole expansion stroke -- the field carries that
 * meaning for the stall diagnostic and keeps it. The trapped residual is
 * `residual_at_spark` (`residualGasFractionAtSpark`), sampled at ignition when
 * nothing has burned yet. Heywood ch. 6.4 puts it at 3-7 % at wide-open
 * throttle and near 20 % at idle, where the pressure ratio across the overlap
 * is adverse; measure the idle figure with `--trace 1 --idle`, never with a
 * `--trace <low rpm>` dyno hold, which is WOT lugging.
 *
 * The intake side is `irp_kpa` / `irt_c`. `exh_runner_kpa` is the *exhaust*
 * runner: `CylinderState::runnerPressureKpa` carries the exhaust runner despite
 * its neutral name, because it is filled positionally from
 * `exhaustRunnerPressureKpa_` in EngineSimulator's aggregate initialiser. It was
 * named `runner_kpa` here and reading it as the intake port is how one audit
 * concluded the intake runner was 30 kPa over ambient when it is within 5 kPa
 * of it. `res_kpa` is the HelmholtzRunnerModel amplitude actually applied as the
 * intake ram bias -- read it before touching `coupling_gain`.
 *
 * `col_mps` is the runner column's valve-plane velocity, mdot_valve/(rho*A_runner),
 * and `ram_kpa` the stagnation head rho*u^2/2 it carries. Both are diagnostics --
 * nothing reads them for flow. Read them as a PAIR against `lift_mm`: a charging
 * head only counts where the valve still has appreciable area, and note that this
 * one peaks at FULL LIFT and is ~3 % of peak once the valve seats, which is why
 * biasing the fill with it expels charge rather than trapping it. Compare their
 * magnitude at idle against the tuned speed before believing any forcing built on
 * them -- and see physics-audit.md (archive/docs-2026-09 tag), which records three refuted formulations.
 * Use `--idle` for the low point, not `--throttle`: at a dyno-held rpm the load
 * controller answers a low throttle request with high load, the ECU raises
 * effectiveThrottle to meet it, and the manifold lands within 1 kPa of WOT. Idle
 * -- shut throttle, no load, the engine finding its own speed -- is the condition
 * that broke the Radial R5, so it is the one that has to be measured, and only
 * `--idle` reproduces it.
 *
 * Note the fine step is a diagnostic instrument, not the delivered cadence: it
 * changes the solver substep structure, so read trends and ratios from it and
 * take absolute figures from the swept CSV.
 */
bool traceEngine(const enginelab::EngineConfig& baseConfig, double targetRpm,
                 double throttle, bool freeIdle, bool watchSettle,
                 double exhaustCellMm, double settleSeconds) {
    auto config = baseConfig;
    enginelab::normaliseEngineConfig(config);
    const auto kinematicsReference =
        enginelab::buildEngineKinematicsReference(config);
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    enginelab::EngineSimulatorOptions options;
    if (exhaustCellMm > 0.0) options.exhaustTargetCellLengthM = exhaustCellMm / 1000.0;
    enginelab::EngineSimulator simulator(config, ecu, physics, events, exhaust, options);
    constexpr double dt = 1.0 / 240.0;
    enginelab::DynoAbsorberController absorber(config);
    absorber.reset(
        simulator.state().rpm, simulator.state().torqueNm);
    // `--idle` reproduces EngineLab.IdleStabilityRegression's phase 2 exactly:
    // starter until the engine catches, then shut throttle and NO load, so the
    // engine finds its own idle. It exists because the dyno drive below cannot
    // produce an idle at all -- the load controller commands whatever load holds
    // the target rpm, the ECU answers that load by raising effectiveThrottle, and
    // the manifold ends up within 1 kPa of the WOT value. A trace at 1300 rpm is
    // WOT lugging. Reading it as an idle would let a forcing term that is violent
    // at genuine idle look harmless.
    const auto drive = [&](double stepDt) {
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        if (freeIdle) {
            controls.starterEngaged = simulator.state().rpm < config.idleRpm * 0.85;
            controls.throttle = 0.0;
            controls.load = 0.0;
            return simulator.step(stepDt, controls);
        }
        const auto absorberOutput = absorber.advance(
            stepDt, targetRpm, simulator.state());
        controls.starterEngaged = simulator.state().rpm < 550.0;
        controls.throttle = throttle;
        controls.dynamometerTorqueNm =
            absorberOutput.brakeTorqueNm;
        return simulator.step(stepDt, controls);
    };
    // `--watch` prints the settle itself at ~10 Hz: the transient an end-state
    // trace can never show (a flooded idle is a death spiral; the seed is in
    // the first seconds, not in the state it converges to).
    if (watchSettle)
        std::cout << "t_s,rpm,map_kpa,throttle,afr,fuel_mg,misfire,irt_c,net_nm,cylp_bar,"
                     "boost,wastegate,shaft_krpm,turbine_kw,back_kpa,cycle_nm,compressor_kw,"
                     "target_afr,rev_limit_rpm,soft_limiter,hard_limiter\n";
    // A dyno trace starts as DynoSweepHarness starts every engine: 1.5 s of
    // starter at 55 % throttle, then 0.5 s on its own, before the hold. A
    // start at full throttle never caught a V3 with a 23 mm tail pipe (974
    // rpm; audit 2026-11-24, O-2) that the sweep runs at every speed, and the
    // trace dumped that stalled engine's cycle as if it were the point asked.
    if (!freeIdle) {
        for (int step = 0; step < static_cast<int>(2.0 / dt); ++step) {
            const auto time = static_cast<double>(step) * dt;
            (void)simulator.step(dt, { true, time < 1.5, 0.55, 0.0 });
        }
        absorber.reset(simulator.state().rpm, simulator.state().torqueNm);
    }
    // `--settle S` holds longer before the cycle is dumped: a turbo diesel's
    // boost is still rising after the default 4 s.
    const auto holdSeconds = settleSeconds > 0.0 ? settleSeconds : freeIdle ? 12.0 : 4.0;
    for (int step = 0; step < static_cast<int>(holdSeconds / dt); ++step) {
        const auto frame = drive(dt);
        if (watchSettle && step % 6 == 0) {
            const auto& c = frame.state.cylinderStates[0];
            std::cout << static_cast<double>(step) * dt << ',' << frame.state.rpm
                      << ',' << frame.state.manifoldPressureKpa
                      << ',' << frame.state.throttle
                      << ',' << c.airFuelRatio << ',' << c.deliveredFuelMgPerCycle
                      << ',' << frame.state.misfireRate
                      << ',' << c.intakeRunnerTemperatureC
                      << ',' << frame.state.netTorqueNm
                      << ',' << c.pressureEstimateBar
                      << ',' << frame.state.boostPressureRatio
                      << ',' << frame.state.wastegateOpening
                      << ',' << frame.state.forcedInductionShaftSpeedRpm * 1.0e-3
                      << ',' << frame.state.turbinePowerKw
                      << ',' << frame.state.exhaustBackPressureKpa
                      << ',' << frame.state.cycleAveragedTorqueNm
                      << ',' << frame.state.compressorPowerKw
                      << ',' << frame.state.targetAirFuelRatio << ',' << frame.state.activeRevLimitRpm
                      << ',' << frame.state.ecuSoftRevLimiterActive
                      << ',' << frame.state.ecuHardRevLimiterActive << '\n';
        }
    }
    // A dyno trace of an engine that is not at the speed asked is not that
    // point: say so and dump nothing.
    if (!freeIdle && std::abs(simulator.state().rpm - targetRpm) > 0.1 * targetRpm) {
        std::cerr << "trace: the engine runs at " << simulator.state().rpm
                  << " rpm after the hold, not the " << targetRpm << " asked; no cycle dumped\n";
        return false;
    }
    for (std::size_t index = 0;
         index < simulator.state().cylinderStateCount; ++index) {
        const auto& cylinder = simulator.state().cylinderStates[index];
        std::cerr << "trace cylinder " << cylinder.id
                  << ": phase=" << cylinder.cyclePhaseDegrees
                  << " piston_travel_mm=" << cylinder.pistonTravelMm
                  << " geometric_tdc_deg="
                  << kinematicsReference.topDeadCentreAngleDegrees[index]
                  << " trapped_fresh_air_mg=" << cylinder.trappedFreshAirMassMg
                  << " delivered_fresh_air_mg="
                  << cylinder.deliveredFreshAirMassMgPerCycle << '\n';
    }
    std::cout << "phase,rpm,cyl_p_bar,cyl_t_c,cyl_mass_mg,exh_runner_kpa,lift_mm,"
                 "intake_v_mps,intake_mg,residual,exh_gps,net_hz,limited,irt_c,irp_kpa,"
                 "exh_lift_mm,exh_cda_mm2,exh_valve_gps,res_kpa,res_hz,ram_kpa,"
                 "col_mps,afr,fuel_mg,oxygen_mmol,burned_mmol,flame_mps,"
                 "burned_fraction,combustion_efficiency,phi_at_spark,"
                 "residual_at_spark,"
                 "compression_ignition,soc_deg,burn_ms,sharpness,"
                 "liquid_spray_mg,dispersing_spray_mg,injector_capacity,"
                 // The runner's port state (intake_v_mps, irt_c, irp_kpa,
                 // col_mps) is set when the intake network is flushed, every
                 // 400 us in production: finer than that a row holds the last
                 // flush's values. intake_flushes says which rows are fresh
                 // (audit 2026-11-24, O-4: read as a staircase).
                 "intake_flushes,scavenging_efficiency,residual_zone_mg\n";
    const auto fineDt = dt / 48.0;
    const auto cycleSeconds = 120.0 / std::max(1.0, simulator.state().rpm);
    const auto fineSteps = static_cast<int>(1.2 * cycleSeconds / fineDt);
    for (int step = 0; step < fineSteps; ++step) {
        const auto frame = drive(fineDt);
        const auto& c = frame.state.cylinderStates[0];
        std::cout << c.cyclePhaseDegrees << ',' << frame.state.rpm << ',' << c.pressureEstimateBar
                  << ',' << c.gasTemperatureC << ',' << c.trappedMassMg
                  << ',' << c.runnerPressureKpa << ',' << c.intakeValveLiftMm
                  << ',' << c.intakeVelocityMps << ',' << c.intakeFlowMgPerCycle
                  << ',' << c.residualGasFraction
                  << ',' << frame.state.exhaustFlowGramsPerSecond
                  << ',' << frame.state.exhaustNetworkSubstepFrequencyHz
                  << ',' << (frame.state.solverResolutionLimited ? 1 : 0)
                  << ',' << c.intakeRunnerTemperatureC
                  << ',' << c.intakeRunnerChargePressureKpa
                  << ',' << c.exhaustValveLiftMm
                  << ',' << c.exhaustValveConductanceAreaM2 * 1.0e6
                  << ',' << c.exhaustMassFlowKgPerSecond * 1.0e3
                  << ',' << c.intakeResonancePressureKpa
                  << ',' << c.intakeResonanceFrequencyHz
                  << ',' << c.intakePortRamPressureKpa
                  << ',' << c.intakePortColumnVelocityMps
                  << ',' << c.airFuelRatio
                  << ',' << c.deliveredFuelMgPerCycle
                  << ',' << c.oxygenMoles * 1'000.0
                  << ',' << c.burnedMoles * 1'000.0
                  << ',' << c.flameSpeedMps
                  << ',' << c.burnedFraction
                  << ',' << c.combustionEfficiency
                  << ',' << c.equivalenceRatioAtSpark
                  << ',' << c.residualGasFractionAtSpark
                  << ',' << (c.compressionIgnition ? 1 : 0)
                  << ',' << c.combustionStartPhaseDegrees
                  << ',' << c.combustionDurationMs
                  << ',' << c.combustionSharpness
                  << ',' << c.directLiquidSprayFuelMg
                  << ',' << c.directDispersingFuelMg
                  << ',' << c.injectorCapacityRatio
                  << ',' << frame.state.intakeCouplingFlushCount
                  << ',' << c.trappedScavengingEfficiency
                  << ',' << c.residualZoneMassMg << '\n';
    }
    return true;
}

/**
 * A free idle's firing, spark by spark (`--idle-firing seconds`).
 *
 * Starter until the engine catches, then shut throttle and no load, as
 * `--trace 1 --idle` and EngineLab.IdleStabilityRegression do; after
 * `--settle` seconds it counts, over the given seconds, the sparks commanded
 * and the misfires among them, and prints one line per engine: speed (mean,
 * standard deviation, lowest), the share of sparks that fired, the longest run
 * of consecutive misfires, the mean Heywood burned-gas fraction at the spark
 * (`diluentFractionAtSpark`, fresh air and fuel excluded) and the first 80
 * sparks as a pattern, `F` fired and `.` misfired. Engine-wide counters, so a
 * multi-cylinder pattern interleaves its cylinders.
 */
void traceIdleFiring(const enginelab::EngineConfig& baseConfig, double seconds, double settleSeconds) {
    auto config = baseConfig;
    enginelab::normaliseEngineConfig(config);
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    auto simulator = std::make_unique<enginelab::EngineSimulator>(config, ecu, physics, events, exhaust);
    constexpr double dt = 1.0 / 240.0;
    const auto drive = [&] {
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = simulator->state().rpm < config.idleRpm * 0.85
            && simulator->state().simulationTimeSeconds < 4.0;
        controls.throttle = 0.0;
        controls.load = 0.0;
        return simulator->step(dt, controls);
    };
    for (auto t = 0.0; t < settleSeconds; t += dt) drive();
    auto sparks = simulator->state().commandedSparkEventCount;
    auto misfires = simulator->state().misfireEventCount;
    const auto firstSparks = sparks;
    const auto firstMisfires = misfires;
    std::string pattern;
    double rpmSum = 0.0, rpmSquares = 0.0, rpmLowest = 1.0e9, diluentSum = 0.0;
    std::size_t samples = 0, diluentSamples = 0, misfireRun = 0, longestMisfireRun = 0;
    for (auto t = 0.0; t < seconds; t += dt) {
        const auto frame = drive();
        const auto rpm = frame.state.rpm;
        rpmSum += rpm;
        rpmSquares += rpm * rpm;
        rpmLowest = std::min(rpmLowest, rpm);
        ++samples;
        const auto newSparks = frame.state.commandedSparkEventCount - sparks;
        auto newMisfires = frame.state.misfireEventCount - misfires;
        sparks = frame.state.commandedSparkEventCount;
        misfires = frame.state.misfireEventCount;
        if (newSparks == 0) continue;
        // The state holds a fixed number of cylinder slots: read the engine's.
        for (std::size_t index = 0; index < config.cylinders.size(); ++index) {
            diluentSum += frame.state.cylinderStates[index].diluentFractionAtSpark;
            ++diluentSamples;
        }
        for (std::uint64_t spark = 0; spark < newSparks; ++spark) {
            const auto misfired = newMisfires > 0;
            if (misfired) --newMisfires;
            misfireRun = misfired ? misfireRun + 1 : 0;
            longestMisfireRun = std::max(longestMisfireRun, misfireRun);
            if (pattern.size() < 80) pattern += misfired ? '.' : 'F';
        }
    }
    const auto sparkCount = static_cast<double>(sparks - firstSparks);
    const auto misfireCount = static_cast<double>(misfires - firstMisfires);
    const auto samplesCount = static_cast<double>(std::max<std::size_t>(1, samples));
    const auto mean = rpmSum / samplesCount;
    const auto deviation = std::sqrt(std::max(0.0, rpmSquares / samplesCount - mean * mean));
    std::cout << std::quoted(config.name) << ',' << (config.cycle == enginelab::EngineCycle::twoStroke ? 2 : 4)
              << ',' << config.idleRpm << ',' << mean << ',' << deviation << ',' << rpmLowest
              << ',' << sparkCount << ',' << (sparkCount > 0.0 ? 1.0 - misfireCount / sparkCount : 0.0)
              << ',' << longestMisfireRun
              << ',' << diluentSum / static_cast<double>(std::max<std::size_t>(1, diluentSamples))
              << ',' << pattern << '\n';
    std::cout.flush();
}

/**
 * Free-rev a hot engine at a FIXED throttle with no load (`--freerev 0..1`).
 *
 * This is the condition a user actually operates in the application and which
 * no other mode here reproduces. `--trace` is a dyno hold, so its load
 * controller answers a part-throttle request by commanding brake torque until
 * the ECU reopens the plate, and the manifold lands within 1 kPa of WOT: a
 * part-load complaint measured there is measured at full load. `--idle` shuts
 * the throttle entirely. Neither can show a defect whose trigger is *the
 * engine accelerating through a speed at a partial opening*.
 *
 * It reports the per-cylinder injector-capacity ratio as a MEAN and a MIN,
 * because the diagnostic in the application averages it and a single-cylinder
 * excursion is therefore invisible in the delivered warning; and the ECU's
 * commanded AFR beside the achieved one, so mixture tracking is readable
 * without a second run.
 *
 * READ THE RPM COLUMN BEFORE BELIEVING ANY ROW. With no load, a healthy engine
 * at any appreciable opening accelerates until the rev limiter stops it, and
 * then STAYS there for the rest of the run. That is faithful to the condition
 * being reproduced -- it is what blipping in neutral does -- but it makes the
 * steady part of a wide-open run a limiter measurement, and every quantity
 * derived from combustion is contaminated there (a cut spark zeroes the
 * published combustion efficiency, and the fuel request drops to zero on the
 * cut cycles). Sitting on the limiter, this harness reported the LS3 at AFR
 * 15.1 against a commanded 12.9 and the closed-loop trim pinned at its 2.20
 * ceiling; the same engine on the stepped dyno hold measures lambda 0.913
 * against a 0.88 target, i.e. three per cent, not twenty. A conclusion about
 * high-load mixture must come from the swept CSV, never from here.
 *
 * What this instrument is FOR is the part-throttle band the dyno hold cannot
 * reach, where the engine settles well below the limiter and the reading is
 * clean.
 */
void traceFreeRev(const enginelab::EngineConfig& baseConfig, double throttle,
                  double durationSeconds, double releaseSeconds, double settleSeconds) {
    auto config = baseConfig;
    enginelab::normaliseEngineConfig(config);
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    enginelab::EngineSimulator simulator(config, ecu, physics, events, exhaust);
    constexpr double dt = 1.0 / 240.0;

    // Settle a real idle first, the same way `--idle` does. Opening the
    // throttle on a cold-started engine measures the after-start flare, not
    // the part-load transient under investigation.
    for (int step = 0; step < static_cast<int>(settleSeconds / dt); ++step) {
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = simulator.state().rpm < config.idleRpm * 0.85;
        controls.throttle = 0.0;
        controls.load = 0.0;
        (void)simulator.step(dt, controls);
    }

    std::cout << "time_s,rpm,throttle_cmd,map_kpa,net_nm,afr,afr_target,lambda,"
                 "fuel_req_mg,fuel_del_mg,trim,misfire,inj_cap_mean,inj_cap_min,"
                 "knock,ve,step_ms,substeps,exhaust_substeps,intake_accepted,"
                 "intake_rejected,metered_mg,runner_vapour_mg,film_mg,cyl_afr,"
                 "trapped_air_mg,fuel_gps,air_gps\n";
    const auto steps = static_cast<int>(durationSeconds / dt);
    for (int step = 0; step < steps; ++step) {
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        // `--settle 0` traces the start itself: the starter turns the engine
        // until it holds 85 % of its idle, as the settle's own does.
        controls.starterEngaged = settleSeconds <= 0.0 && simulator.state().rpm < config.idleRpm * 0.85;
        // `--release S` shuts the throttle after S seconds: the limiter,
        // then lift-off, as a user does it.
        const auto released = releaseSeconds >= 0.0
            && static_cast<double>(step) * dt >= releaseSeconds;
        controls.throttle = released ? 0.0 : throttle;
        controls.load = 0.0;
        const auto stepStart = std::chrono::steady_clock::now();
        const auto frame = simulator.step(dt, controls);
        const auto stepMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - stepStart).count();
        const auto& state = frame.state;
        auto capacitySum = 0.0;
        auto capacityMin = 1.0;
        for (std::size_t index = 0; index < state.cylinderStateCount; ++index) {
            const auto ratio = state.cylinderStates[index].injectorCapacityRatio;
            capacitySum += ratio;
            capacityMin = std::min(capacityMin, ratio);
        }
        const auto capacityMean = state.cylinderStateCount > 0
            ? capacitySum / static_cast<double>(state.cylinderStateCount) : 1.0;
        std::cout << static_cast<double>(step) * dt << ',' << state.rpm
                  << ',' << state.throttle
                  << ',' << state.manifoldPressureKpa
                  << ',' << state.netTorqueNm
                  << ',' << state.airFuelRatio
                  << ',' << state.targetAirFuelRatio
                  << ',' << state.lambda
                  << ',' << state.cylinderStates[0].requestedFuelMgPerCycle
                  << ',' << state.cylinderStates[0].deliveredFuelMgPerCycle
                  << ',' << state.cylinderStates[0].closedLoopFuelTrim
                  << ',' << state.misfireRate
                  << ',' << capacityMean
                  << ',' << capacityMin
                  << ',' << state.knockLevel
                  << ',' << state.volumetricEfficiency
                  << ',' << stepMs
                  << ',' << state.solverSubsteps
                  << ',' << state.exhaustNetworkAcceptedSubsteps
                  << ',' << state.intakeNetworkAcceptedSubsteps
                  << ',' << state.intakeNetworkRejectedSubsteps
                  << ',' << state.cylinderStates[0].meteredFuelMgPerCycle
                  << ',' << state.cylinderStates[0].portFuelVapourInventoryMg
                  << ',' << state.cylinderStates[0].portLiquidFilmFuelMg
                  << ',' << state.cylinderStates[0].airFuelRatio
                  << ',' << state.cylinderStates[0].trappedFreshAirMassMg
                  << ',' << state.fuelFlowGramsPerSecond
                  << ',' << state.airFlowGramsPerSecond << '\n';
    }
}

/**
 * Drive a hot engine through closed-throttle fuel cut at a prescribed speed.
 *
 * This isolates exhaust thermodynamics from vehicle mass and gearing while
 * preserving the important boundary condition of in-gear overrun: the wheels
 * keep doing positive work on a non-firing engine. The virtual motoring torque
 * is derived from the completed-cycle crank torque, not from an authored EGT or
 * flow target, and the speed command falls linearly just as it does while a car
 * coasts in one gear.
 */
void traceOverrun(const enginelab::EngineConfig& baseConfig, double durationSeconds) {
    auto config = baseConfig;
    enginelab::normaliseEngineConfig(config);
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    enginelab::EngineSimulator simulator(config, ecu, physics, events, exhaust);
    constexpr double dt = 1.0 / 240.0;
    const auto hotRpm = std::min(config.redlineRpm, config.ignition.revLimitRpm) * 0.90;

    for (int step = 0; step < static_cast<int>(2.0 / dt); ++step) {
        const auto time = static_cast<double>(step) * dt;
        (void)simulator.step(dt, { true, time < 1.5, 0.72, 0.0 });
    }
    (void)measurePoint(simulator, config, hotRpm);

    std::cout << "time_s,rpm,egt_c,map_kpa,exhaust_kpa,exhaust_g_s,fuel_g_s,"
                 "lambda,cycle_torque_nm,motoring_torque_nm,gas_energy_j,"
                 "cylinder_phase_deg,cylinder_pressure_bar,cylinder_temperature_c,"
                 "cylinder_mass_mg,intake_runner_temperature_c,intake_lift_mm,"
                 "exhaust_lift_mm,limited\n";
    auto peakEgtC = simulator.state().exhaustTemperatureC;
    auto motoringTorqueNm = 0.0;
    const auto finalRpm = std::max(config.idleRpm * 2.0, hotRpm * 0.45);
    const auto stepCount = static_cast<int>(durationSeconds / dt);
    for (int step = 0; step < stepCount; ++step) {
        const auto time = static_cast<double>(step) * dt;
        const auto phase = std::clamp(time / std::max(dt, durationSeconds), 0.0, 1.0);
        const auto targetRpm = std::lerp(hotRpm, finalRpm, phase);
        const auto speedErrorRpm = targetRpm - simulator.state().rpm;
        const auto requiredTorqueNm = std::max(0.0,
            -simulator.state().cycleAveragedTorqueNm + speedErrorRpm * 0.20);
        motoringTorqueNm += (requiredTorqueNm - motoringTorqueNm)
            * (1.0 - std::exp(-dt * 18.0));

        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        controls.throttle = 0.0;
        controls.externalTorqueNm = motoringTorqueNm;
        const auto frame = simulator.step(dt, controls);
        peakEgtC = std::max(peakEgtC, frame.state.exhaustTemperatureC);
        if (step % static_cast<int>(0.25 / dt) == 0 || step + 1 == stepCount) {
            const auto& cylinder = frame.state.cylinderStates[0];
            std::cout << time << ',' << frame.state.rpm << ','
                      << frame.state.exhaustTemperatureC << ','
                      << frame.state.manifoldPressureKpa << ','
                      << frame.state.exhaustPressureKpa << ','
                      << frame.state.exhaustFlowGramsPerSecond << ','
                      << frame.state.fuelFlowGramsPerSecond << ','
                      << frame.state.lambda << ','
                      << frame.state.cycleAveragedTorqueNm << ','
                      << motoringTorqueNm << ',' << frame.state.gasInternalEnergyJoules << ','
                      << cylinder.cyclePhaseDegrees << ',' << cylinder.pressureEstimateBar << ','
                      << cylinder.gasTemperatureC << ',' << cylinder.trappedMassMg << ','
                      << cylinder.intakeRunnerTemperatureC << ','
                      << cylinder.intakeValveLiftMm << ',' << cylinder.exhaustValveLiftMm << ','
                      << (frame.state.solverResolutionLimited ? 1 : 0) << '\n';
        }
    }
    std::cerr << "overrun peak EGT: " << peakEgtC << " degC\n";
}

void measureEngine(const enginelab::EngineConfig& baseConfig, int run) {
    auto config = baseConfig;
    enginelab::normaliseEngineConfig(config);
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    enginelab::EngineSimulator simulator(config, ecu, physics, events, exhaust);
    constexpr double dt = 1.0 / 240.0;
    for (int step = 0; step < static_cast<int>(2.0 / dt); ++step) {
        const auto time = static_cast<double>(step) * dt;
        (void)simulator.step(dt, { true, time < 1.5, 0.72, 0.0 });
    }
    const auto maximumRpm = std::min(config.redlineRpm, config.ignition.revLimitRpm);
    // Near-idle is measured explicitly: it is where the exhaust-coupling
    // low-speed cap binds (firing frequency below 1/(16*cap)), so its cost
    // moves independently of the load points whenever that cap changes.
    const std::array targets {
        config.idleRpm * 1.1,
        std::max(config.idleRpm * 1.5, maximumRpm * 0.55),
        std::max(config.idleRpm * 1.5, maximumRpm * 0.90)
    };
    for (const auto target : targets) {
        const auto result = measurePoint(
            simulator, config, target);
        std::cout << std::quoted(config.name) << ',' << config.cylinders.size() << ',' << run
                  << ',' << target << ',' << result.actualRpm << ',' << result.meanMicroseconds
                  << ',' << result.p50Microseconds << ',' << result.p95Microseconds
                  << ',' << result.maximumMicroseconds << ',' << result.meanSubsteps
                  << ',' << result.meanExhaustTemperatureC << ',' << result.meanImepBar
                  << ',' << result.peakCylinderPressureBar << ',' << result.meanLambda
                  << ',' << result.meanTorqueNm << ',' << result.meanPowerKw
                  << ',' << result.meanVolumetricEfficiency
                  << ',' << result.meanManifoldKpa << ',' << result.meanExhaustKpa
                  << ',' << result.meanIntakeRunnerKpa << ',' << result.meanIntakeMgPerCycle
                  << ',' << result.meanTrappedMg << ',' << result.meanResidualFraction
                  << ',' << result.meanAirMgPerCycle << '\n';
    }
}
}

int main(int argc, char** argv) {
    std::filesystem::path catalogRoot = std::filesystem::current_path();
    std::string filter;
    // An engine the user saved (`<name>.json`), traced instead of the
    // catalogue's; its saved ECU tables are not read.
    std::filesystem::path savedEngineFile;
    auto runs = 3;
    auto traceRpm = 0.0;
    auto traceExhaustCellMm = 0.0;
    auto traceThrottle = 1.0;
    auto traceFreeIdle = false;
    auto traceWatch = false;
    auto overrunSeconds = 0.0;
    auto freeRevThrottle = -1.0;
    auto freeRevSeconds = 12.0;
    auto freeRevReleaseSeconds = -1.0;
    auto freeRevSettleSeconds = 6.0;
    auto settleGiven = false;
    auto idleFiringSeconds = 0.0;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--catalog-root" && index + 1 < argc) catalogRoot = argv[++index];
        else if (argument == "--filter" && index + 1 < argc) filter = argv[++index];
        else if (argument == "--saved-engine" && index + 1 < argc) savedEngineFile = argv[++index];
        else if (argument == "--trace" && index + 1 < argc) traceRpm = std::stod(argv[++index]);
        else if (argument == "--exhaust-cell-mm" && index + 1 < argc)
            traceExhaustCellMm = std::stod(argv[++index]);
        else if (argument == "--overrun" && index + 1 < argc) overrunSeconds = std::stod(argv[++index]);
        else if (argument == "--runs" && index + 1 < argc) runs = std::max(1, std::stoi(argv[++index]));
        else if (argument == "--throttle" && index + 1 < argc)
            traceThrottle = std::clamp(std::stod(argv[++index]), 0.0, 1.0);
        else if (argument == "--idle") traceFreeIdle = true;
        else if (argument == "--watch") traceWatch = true;
        else if (argument == "--freerev" && index + 1 < argc)
            freeRevThrottle = std::clamp(std::stod(argv[++index]), 0.0, 1.0);
        else if (argument == "--seconds" && index + 1 < argc)
            freeRevSeconds = std::max(1.0, std::stod(argv[++index]));
        else if (argument == "--release" && index + 1 < argc)
            freeRevReleaseSeconds = std::max(0.0, std::stod(argv[++index]));
        else if (argument == "--idle-firing" && index + 1 < argc)
            idleFiringSeconds = std::max(1.0, std::stod(argv[++index]));
        else if (argument == "--settle" && index + 1 < argc) {
            freeRevSettleSeconds = std::max(0.0, std::stod(argv[++index]));
            settleGiven = true;
        } else {
            std::cerr << "usage: EngineLabPhysicsPerfHarness [--catalog-root dir]"
                         " [--filter name-fragment] [--saved-engine file.json] [--runs count] [--trace rpm [--exhaust-cell-mm mm] [--settle S]]"
                         " [--throttle 0..1] [--idle] [--overrun seconds]"
                         " [--freerev 0..1 [--seconds S] [--release S]]"
                         " [--idle-firing S [--settle S]]\n";
            return EXIT_FAILURE;
        }
    }

    // --idle-firing walks the whole catalogue (or the filtered part of it).
    if (idleFiringSeconds > 0.0) {
        const auto all = enginelab::loadEngineCatalog(catalogRoot);
        std::cout << std::fixed << std::setprecision(3)
                  << "engine,strokes,idle_target,rpm,rpm_sd,rpm_min,sparks,fired,longest_misfire_run,"
                     "diluent_at_spark,pattern\n";
        for (const auto& entry : all.entries)
            if (filter.empty() || containsCaseInsensitive(entry.config.name, filter))
                traceIdleFiring(entry.config, idleFiringSeconds, freeRevSettleSeconds);
        return EXIT_SUCCESS;
    }
    std::vector<enginelab::EngineConfig> engines {
        enginelab::makeDefaultInlineTwo(), enginelab::makeDefaultV8()
    };
    const auto catalog = enginelab::loadEngineCatalog(catalogRoot);
    for (const auto& entry : catalog.entries)
        if (containsCaseInsensitive(entry.config.name, "LS3")
                || containsCaseInsensitive(entry.config.name, "Merlin")
                || (!filter.empty() && containsCaseInsensitive(entry.config.name, filter)))
            engines.push_back(entry.config);
    if (!savedEngineFile.empty()) {
        auto saved = enginelab::readSavedEngine(savedEngineFile);
        if (!saved.engine) {
            std::cerr << "saved engine: " << saved.error << '\n';
            return EXIT_FAILURE;
        }
        if (!saved.unknownKeys.empty())
            std::cerr << "saved engine: " << enginelab::unreadKeysLine(savedEngineFile, saved) << '\n';
        engines = {std::move(saved.engine->config)};
    } else if (!filter.empty())
        std::erase_if(engines, [&filter](const auto& config) {
            return !containsCaseInsensitive(config.name, filter);
        });
    if (engines.empty()) {
        std::cerr << "no matching engine\n";
        return EXIT_FAILURE;
    }

    std::cout << std::fixed << std::setprecision(3);
    // --trace, --freerev and --overrun are single-engine instruments. Without
    // --filter or --saved-engine the list above starts with the built-in
    // default twin, and that engine was traced whatever --catalog-root held:
    // an IAME X30 "stalled at 8,170 rpm" was the twin on its 8,200 rpm
    // limiter (journal 2026-11-26).
    const auto singleEngineMode = traceRpm > 0.0 || freeRevThrottle >= 0.0 || overrunSeconds > 0.0;
    if (singleEngineMode && filter.empty() && savedEngineFile.empty()) {
        std::cerr << "--trace, --freerev and --overrun trace one engine: they need --filter or --saved-engine\n";
        return EXIT_FAILURE;
    }
    if (singleEngineMode) std::cerr << "engine: " << engines.front().name << '\n';
    if (traceRpm > 0.0) {
        return traceEngine(engines.front(), traceRpm, traceThrottle, traceFreeIdle, traceWatch,
                   traceExhaustCellMm, settleGiven ? freeRevSettleSeconds : 0.0)
            ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (freeRevThrottle >= 0.0) {
        traceFreeRev(engines.front(), freeRevThrottle, freeRevSeconds,
                     freeRevReleaseSeconds, freeRevSettleSeconds);
        return EXIT_SUCCESS;
    }
    if (overrunSeconds > 0.0) {
        traceOverrun(engines.front(), overrunSeconds);
        return EXIT_SUCCESS;
    }
    std::cout << "engine,cylinders,run,target_rpm,actual_rpm,mean_us,p50_us,p95_us,max_us,mean_substeps,"
                 "exhaust_c,imep_bar,peak_cyl_bar,lambda,torque_nm,power_kw,ve,"
                 "map_kpa,exh_kpa,runner_kpa,intake_mg,trapped_mg,residual,air_mg\n";
    for (int run = 1; run <= runs; ++run)
        for (const auto& engine : engines) measureEngine(engine, run);
    return EXIT_SUCCESS;
}
