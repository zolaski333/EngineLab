// Active limits: the rev limit the ECU applies now (its calibration's, not the
// authored one) and the bitmask of what holds the engine back this frame. The
// dyno's sweep and the over-rev damage will read the first; the app and the
// drive-scenario harness show the second.

#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/ecu/EcuMapExplanation.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/runtime/EngineRuntime.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace {
using enginelab::ActiveLimit;
using enginelab::hasActiveLimit;
constexpr double stepSeconds = 1.0 / 240.0;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void publishRevLimit(enginelab::SimpleEcuModel& ecu, double rpm) {
    auto draft = enginelab::calibration::makeDraft(*ecu.calibrationStore()->snapshot());
    auto limiter = *draft.find(enginelab::calibration::keys::revLimit);
    std::get<enginelab::calibration::ScalarCalibration>(limiter).value = rpm;
    draft.set(std::move(limiter));
    require(ecu.calibrationStore()->publish(draft).published, "a rev limit must publish");
    ecu.beginFrame();
}

void checkEcu() {
    const auto config = enginelab::makeDefaultInlineFour();
    enginelab::SimpleEcuModel ecu;
    ecu.initialiseCalibration(config);
    ecu.beginFrame();
    require(enginelab::activeRevLimitRpm(config, *ecu.calibrationStore()->snapshot())
                == config.ignition.revLimitRpm,
        "without a tune the active rev limit is the authored one");
    require(enginelab::displayRedlineRpm(config, *ecu.calibrationStore()->snapshot()) == config.redlineRpm,
        "without a tune the tachometer keeps the authored redline");

    publishRevLimit(ecu, 2'500.0);
    require(enginelab::activeRevLimitRpm(config, *ecu.calibrationStore()->snapshot()) == 2'500.0,
        "a tuned rev limit replaces the authored one");
    require(enginelab::displayRedlineRpm(config, *ecu.calibrationStore()->snapshot()) == 2'500.0,
        "a tuned rev limit moves the tachometer's redline to it");

    enginelab::EngineState state;
    state.rpm = 1'800.0;
    state.manifoldPressureKpa = config.ambientPressureKpa * 0.6;
    state.coolantTemperatureC = 90.0;
    state.simulationTimeSeconds = 1.0;
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    controls.throttle = 0.3;
    const auto quiet = ecu.evaluate(config, state, controls);
    require(quiet.revLimitRpm == 2'500.0, "the command carries the rev limit it applied");
    require(quiet.activeLimits == 0U, "a warm engine below its limit, without knock, is not limited");

    state.rpm = 2'600.0;
    const auto limited = ecu.evaluate(config, state, controls);
    require(!limited.sparkEnabled && hasActiveLimit(limited.activeLimits, ActiveLimit::revLimiter),
        "at the tuned limit the ECU cuts and says the rev limiter holds the engine");

    state.rpm = 1'800.0;
    // Knock control integrates: 0.05 s at knock 0.2 pulls 1.2 deg, and clean
    // running gives back a degree a second.
    const auto holdKnock = [&](double knock, double seconds) {
        enginelab::EcuCommand command;
        for (auto step = 0; step < static_cast<int>(seconds * 1'000.0); ++step) {
            state.simulationTimeSeconds += 1.0e-3;
            state.knockLevel = knock;
            command = ecu.evaluate(config, state, controls);
        }
        return command;
    };
    require(hasActiveLimit(holdKnock(0.2, 0.05).activeLimits, ActiveLimit::knockRetard),
        "knock control pulling spark is reported");
    require(!hasActiveLimit(holdKnock(0.01, 0.75).activeLimits, ActiveLimit::knockRetard),
        "a retard below half a degree is not reported");

    state.knockLevel = 0.0;
    state.coolantTemperatureC = 115.0;
    require(hasActiveLimit(ecu.evaluate(config, state, controls).activeLimits, ActiveLimit::coolantProtection),
        "a hot engine's protection retard is reported");
}

// A map calibrated against knock: at the pressure its limit was measured at
// the spark is the limit, at part load the map, halfway between, half the gap.
void checkKnockLimitCurve() {
    auto config = enginelab::makeDefaultInlineFour();
    const auto advanceAt = [](const enginelab::EngineConfig& engine, double manifoldPressureKpa) {
        enginelab::SimpleEcuModel ecu;
        ecu.initialiseCalibration(engine);
        ecu.beginFrame();
        enginelab::EngineState state;
        state.rpm = 3'000.0;
        state.manifoldPressureKpa = manifoldPressureKpa;
        state.coolantTemperatureC = 90.0;
        state.simulationTimeSeconds = 1.0;
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        controls.throttle = 1.0;
        return ecu.evaluate(engine, state, controls).ignitionAdvanceDegrees;
    };
    const auto full = config.ambientPressureKpa * 0.97;
    const auto partLoad = config.ambientPressureKpa * 0.5;
    const auto mapFull = advanceAt(config, full);
    const auto mapPartLoad = advanceAt(config, partLoad);
    require(mapFull > 12.0, "the default map is well advanced at 3,000 rpm");
    config.ignition.knockLimitCurve = { { 2'000.0, 4.0, full }, { 4'000.0, 8.0, full } };
    require(std::abs(advanceAt(config, full) - 6.0) < 1.0e-9,
        "at the limit's own pressure the spark is the limit, interpolated in speed");
    require(advanceAt(config, partLoad) == mapPartLoad, "part load keeps its map");
    const auto onset = 0.7 * full;
    const auto midway = 0.5 * (onset + full);
    const auto mapMidway = advanceAt(enginelab::makeDefaultInlineFour(), midway);
    require(std::abs(advanceAt(config, midway) - (mapMidway - 0.5 * (mapMidway - 6.0))) < 1.0e-9,
        "halfway from the onset, half the gap to the limit");
}

// The ECU tuner's "map, applied, why": the map as read plus each correction
// is the spark and the mixture the ECU commands, on each kind of engine.
void checkMapReadout() {
    auto config = enginelab::makeDefaultInlineFour();
    const auto full = config.ambientPressureKpa * 0.97;
    config.ignition.knockLimitCurve = { { 2'000.0, 20.0, full }, { 4'000.0, 24.0, full } };
    config.fuelProperties.stoichiometricAirFuelRatio = 9.0;
    enginelab::SimpleEcuModel ecu;
    ecu.initialiseCalibration(config);
    ecu.beginFrame();
    enginelab::EngineState state;
    state.rpm = 3'000.0;
    state.manifoldPressureKpa = full;
    state.coolantTemperatureC = 90.0;
    state.simulationTimeSeconds = 1.0;
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    controls.throttle = 1.0;
    ecu.setIgnitionTrimDegrees(1.5);
    ecu.setAirFuelRatioTrim(-0.5);
    controls.shiftSparkRetardDegrees = 2.0;
    enginelab::EcuCommand command;
    for (auto step = 0; step < 50; ++step) {
        state.simulationTimeSeconds += 1.0e-3;
        state.knockLevel = 0.2;
        command = ecu.evaluate(config, state, controls);
    }
    state.coolantTemperatureC = 112.0;
    state.simulationTimeSeconds += 1.0e-3;
    command = ecu.evaluate(config, state, controls);
    const auto& readout = command.mapReadout;
    const auto near = [](double a, double b) { return std::abs(a - b) < 1.0e-9; };
    const auto snapshot = ecu.calibrationStore()->snapshot();
    using namespace enginelab::calibration;
    const AxisCoordinate speed { AxisQuantity::engineSpeed, CalibrationUnit::revolutionsPerMinute, state.rpm };
    const AxisCoordinate load { AxisQuantity::normalizedLoad, CalibrationUnit::ratio, 0.97 };
    require(near(readout.load, 0.97), "the map is read at the manifold pressure over ambient");
    require(near(readout.mapAdvanceDegrees, *snapshot->sampleTable(keys::ignitionAdvance, speed, load)),
        "the readout's spark is the map's");
    require(near(readout.mapAirFuelRatio, *snapshot->sampleTable(keys::targetAirFuelRatio, speed, load) * 9.0 / 14.7),
        "the readout's mixture is the map's, in the fuel's own AFR");
    require(readout.knockLimitRetardDegrees > 1.0 && readout.knockControlRetardDegrees > 1.0
            && near(readout.shiftRetardDegrees, 2.0) && near(readout.coolantRetardDegrees, 0.8)
            && near(readout.sparkTrimDegrees, 1.5), "each spark correction is reported");
    require(near(readout.mapAdvanceDegrees + readout.sparkTrimDegrees - readout.knockLimitRetardDegrees
                     - readout.knockControlRetardDegrees - readout.shiftRetardDegrees - readout.coolantRetardDegrees,
                 command.ignitionAdvanceDegrees), "the map and its corrections add up to the spark applied");
    require(near(readout.mapAirFuelRatio + readout.airFuelRatioTrim - readout.coolantEnrichmentAfr,
                 command.targetAirFuelRatio) && readout.airFuelRatioTrim < 0.0 && readout.coolantEnrichmentAfr > 0.0,
        "and to the mixture asked for");

    // The same in words, the largest correction first, for the page shown.
    state.runningState = enginelab::RunningState::running;
    state.ignitionAdvanceDegrees = command.ignitionAdvanceDegrees;
    state.targetAirFuelRatio = command.targetAirFuelRatio;
    state.ecuMapReadout = readout;
    const auto spark = enginelab::explainAppliedValue(keys::ignitionAdvance, config, state);
    const auto has = [](const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; };
    require(has(spark, "applied") && has(spark, "knock limit") && has(spark, "knock control") && has(spark, "gear change \xe2\x88\x92" "2.0")
            && has(spark, "live trim +1.5") && !has(spark, "nitrous") && !has(spark, "own range"),
        "the spark's line names each correction there is: " + spark);
    const auto mixture = enginelab::explainAppliedValue(keys::targetAirFuelRatio, config, state);
    require(has(mixture, "live trim") && has(mixture, "hot coolant") && !has(mixture, "knock"),
        "the mixture's line names its own: " + mixture);
    state.antiLagActive = true;
    require(has(enginelab::explainAppliedValue(keys::ignitionAdvance, config, state), "anti-lag sets the spark"),
        "anti-lag replaces the map, and the line says so");
    state.antiLagActive = false;
    auto carburetted = config;
    carburetted.intake.carburettor.enabled = true;
    for (auto& path : carburetted.intakePaths) path.geometry.carburettor.enabled = true;
    require(has(enginelab::explainAppliedValue(keys::targetAirFuelRatio, carburetted, state), "carburettors meter"),
        "a carburetted engine's mixture map is said to be unused");
    auto plain = state;
    plain.ecuMapReadout = {};
    plain.ecuMapReadout.mapAdvanceDegrees = plain.ignitionAdvanceDegrees = 21.0;
    require(has(enginelab::explainAppliedValue(keys::ignitionAdvance, config, plain), "Map 21.0\xc2\xb0, applied as it reads"),
        "without a correction the map is applied as it reads");
    plain.runningState = enginelab::RunningState::stopped;
    require(enginelab::explainAppliedValue(keys::ignitionAdvance, config, plain).empty(), "a stopped engine applies nothing");

    // A two-stroke's crankcase and a diesel's manifold say nothing of the
    // load their maps are read at.
    state.load = 0.4;
    controls.throttle = 0.7;
    config.cycle = enginelab::EngineCycle::twoStroke;
    require(near(ecu.evaluate(config, state, controls).mapReadout.load, 0.4), "a two-stroke's load is its delivered charge");
    config.cycle = enginelab::EngineCycle::fourStroke;
    config.fuel = enginelab::FuelType::diesel;
    require(near(ecu.evaluate(config, state, controls).mapReadout.load, 0.7), "a diesel's load is its pedal");
    require(near(highestMapLoad(config, makeDefaultEcuCalibration(config)), 1.0), "and never over 1");

    // The rows an engine can reach follow its boost target.
    config = enginelab::makeDefaultInlineFour();
    config.forcedInduction.enabled = false;
    const auto unboosted = highestMapLoad(config, makeDefaultEcuCalibration(config));
    require(unboosted > 1.0 && unboosted < 1.25, "without a compressor the load stops at about ambient");
    config.forcedInduction.enabled = true;
    config.forcedInduction.type = enginelab::ForcedInductionType::turbocharger;
    config.forcedInduction.wastegatePressureRatio = 2.0;
    auto tables = makeDefaultEcuCalibration(config);
    const auto boosted = highestMapLoad(config, tables);
    require(boosted > 2.0 && boosted < 2.3, "a turbocharged engine's follows its boost target");
    auto target = std::get<CalibrationCurve1D>(*tables.find(keys::boostTargetGauge));
    for (auto& value : target.values) value += 100.0;
    tables.set(target);
    require(highestMapLoad(config, tables) > boosted + 1.0, "and rises with it");
}

struct Engine final {
    explicit Engine(const enginelab::EngineConfig& config)
        : exhaust(enginelab::ExhaustGraph::makeForEngine(config)),
          simulator(config, ecu, physics, events, exhaust) {}
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    enginelab::ExhaustGraph exhaust;
    enginelab::EngineSimulator simulator;
};

const enginelab::EngineConfig& findEngine(const enginelab::EngineCatalogLoadResult& catalog,
                                          std::string_view fragment) {
    const auto found = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [&](const auto& entry) { return entry.config.name.find(fragment) != std::string::npos; });
    require(found != catalog.entries.end(), "the engine must exist in the catalogue");
    return found->config;
}

/** Start, then run at full throttle, optionally held near a speed by a
 * proportional brake. Returns every limit bit seen once at full throttle. */
std::uint32_t fullThrottleLimits(Engine& engine, const enginelab::EngineConfig& config,
                                 double holdRpm, double seconds, double& activeRevLimit,
                                 bool& wastegateMatchesBit) {
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    for (int index = 0; index < static_cast<int>(3.0 / stepSeconds); ++index) {
        controls.starterEngaged = engine.simulator.state().rpm < config.idleRpm * 0.85 && index * stepSeconds < 2.0;
        (void)engine.simulator.step(stepSeconds, controls);
    }
    controls.starterEngaged = false;
    controls.throttle = 1.0;
    std::uint32_t seen = 0U;
    wastegateMatchesBit = true;
    for (int index = 0; index < static_cast<int>(seconds / stepSeconds); ++index) {
        const auto rpm = engine.simulator.state().rpm;
        controls.dynamometerTorqueNm = holdRpm > 0.0 ? std::clamp(4.0 * (rpm - holdRpm), 0.0, 2'000.0) : 0.0;
        const auto frame = engine.simulator.step(stepSeconds, controls);
        const auto& state = frame.state;
        seen |= state.activeLimits;
        activeRevLimit = state.activeRevLimitRpm;
        wastegateMatchesBit = wastegateMatchesBit
            && (state.wastegateOpening > 0.02) == hasActiveLimit(state.activeLimits, ActiveLimit::boostAtTarget);
    }
    return seen;
}

void checkSimulator(const enginelab::EngineCatalogLoadResult& catalog) {
    // A petrol engine revving free at full throttle meets its limiter.
    const auto& cp2 = findEngine(catalog, "CP2 MT-07");
    {
        auto engine = std::make_unique<Engine>(cp2);
        double activeRevLimit = 0.0;
        bool wastegateMatches = true;
        const auto seen = fullThrottleLimits(*engine, cp2, 0.0, 4.0, activeRevLimit, wastegateMatches);
        require(hasActiveLimit(seen, ActiveLimit::revLimiter), "a free-revving CP2 is held by its rev limiter");
        require(activeRevLimit == cp2.ignition.revLimitRpm, "the state publishes the authored limit untuned");
        require(!hasActiveLimit(seen, ActiveLimit::dieselSmokeLimit)
                && !hasActiveLimit(seen, ActiveLimit::dieselQuantityLimit)
                && !hasActiveLimit(seen, ActiveLimit::boostAtTarget),
            "a petrol, naturally aspirated engine reports no diesel or boost limit");
    }
    {
        auto engine = std::make_unique<Engine>(cp2);
        engine->ecu.initialiseCalibration(cp2);
        publishRevLimit(engine->ecu, 6'000.0);
        double activeRevLimit = 0.0;
        bool wastegateMatches = true;
        (void)fullThrottleLimits(*engine, cp2, 0.0, 4.0, activeRevLimit, wastegateMatches);
        require(activeRevLimit == 6'000.0, "the state publishes the tuned limit");
        require(engine->simulator.state().rpm < 6'400.0, "the tuned limiter holds the engine");
    }

    // A turbo diesel held at full load: one of its two fuel ceilings caps it
    // and its wastegate regulates the boost.
    const auto& tdi = findEngine(catalog, "2.0 TDI");
    require(tdi.fuel == enginelab::FuelType::diesel, "the TDI is a diesel");
    auto engine = std::make_unique<Engine>(tdi);
    double activeRevLimit = 0.0;
    bool wastegateMatches = true;
    const auto seen = fullThrottleLimits(*engine, tdi, 2'500.0, 8.0, activeRevLimit, wastegateMatches);
    require(hasActiveLimit(seen, ActiveLimit::dieselSmokeLimit)
            || hasActiveLimit(seen, ActiveLimit::dieselQuantityLimit),
        "a diesel at full load is capped by its smoke or quantity limit");
    require(wastegateMatches, "the boost-at-target bit follows the wastegate");
    require(hasActiveLimit(seen, ActiveLimit::boostAtTarget), "the TDI's wastegate regulates at full load");

    // Saturated injectors are judged on a completed cycle: read mid-window,
    // an injector that is still open has been open for all of the window so
    // far, and every engine looked saturated whenever a frame ended there.
    // The CP2's own 20 g/s are far from the limit; at 2 g/s it makes 46 N.m
    // instead of 60 at 5,900 rpm (LiveSettingsTests).
    for (const auto flowMgPerSecond : { 0.0, 2'000.0 }) {
        auto config = cp2;
        if (flowMgPerSecond > 0.0) config.injection.injectorFlowMgPerSecond = flowMgPerSecond;
        auto held = std::make_unique<Engine>(config);
        const auto limits = fullThrottleLimits(*held, config, 6'000.0, 4.0, activeRevLimit, wastegateMatches);
        std::printf("  CP2 at 6,000 rpm, injectors %s: saturated %s\n",
            flowMgPerSecond > 0.0 ? "2 g/s" : "its own", hasActiveLimit(limits, ActiveLimit::injectorSaturated) ? "yes" : "no");
        require(hasActiveLimit(limits, ActiveLimit::injectorSaturated) == (flowMgPerSecond > 0.0),
            flowMgPerSecond > 0.0 ? "undersized injectors report saturation"
                                  : "injectors well inside their capacity do not report saturation");
    }
}
/** Launch control on the simulator, not the ECU alone: standing in first at
 * full throttle the engine holds the launch speed; out of gear, or rolling,
 * it revs on. The simulator's state never carried the gear, so the ECU saw
 * none and launch control never armed (owner report 2026-10-30). */
void checkLaunchControl(const enginelab::EngineConfig& cp2) {
    const auto launchRpm = 4'000.0;
    require(cp2.ignition.revLimitRpm > launchRpm + 2'000.0, "the CP2's limiter is well above the launch speed");
    const auto peakRpm = [&](int gear, double speedMps) {
        auto engine = std::make_unique<Engine>(cp2);
        engine->ecu.initialiseCalibration(cp2);
        auto draft = enginelab::calibration::makeDraft(*engine->ecu.calibrationStore()->snapshot());
        auto launch = *draft.find(enginelab::calibration::keys::launchLimit);
        std::get<enginelab::calibration::ScalarCalibration>(launch).value = launchRpm;
        draft.set(std::move(launch));
        require(engine->ecu.calibrationStore()->publish(draft).published, "a launch speed must publish");
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        for (int index = 0; index < static_cast<int>(3.0 / stepSeconds); ++index) {
            controls.starterEngaged = engine->simulator.state().rpm < cp2.idleRpm * 0.85 && index * stepSeconds < 2.0;
            (void)engine->simulator.step(stepSeconds, controls);
        }
        controls.starterEngaged = false;
        controls.throttle = 1.0;
        controls.engagedGear = gear;
        controls.vehicleSpeedMps = speedMps;
        double peak = 0.0;
        std::uint32_t seen = 0U;
        for (int index = 0; index < static_cast<int>(3.0 / stepSeconds); ++index) {
            const auto frame = engine->simulator.step(stepSeconds, controls);
            peak = std::max(peak, frame.state.rpm);
            seen |= frame.state.activeLimits;
        }
        std::printf("  gear %d at %.1f m/s, launch %.0f rpm: peak %.0f rpm, launch bit %s\n", gear, speedMps,
            launchRpm, peak, hasActiveLimit(seen, ActiveLimit::launchControl) ? "yes" : "no");
        return std::pair { peak, hasActiveLimit(seen, ActiveLimit::launchControl) };
    };
    const auto [standing, standingBit] = peakRpm(0, 0.0);
    require(standing < launchRpm + 400.0 && standingBit,
        "standing in first at full throttle, launch control holds the launch speed");
    require(peakRpm(-1, 0.0).first > launchRpm + 1'000.0, "out of gear (the dyno) it does not arm");
    require(peakRpm(0, 3.0).first > launchRpm + 1'000.0, "rolling past 5 km/h it lets go");
}

/** Damage from over-revving a CP2 motored at `targetRpm` for 3 s: the
 * engine is driven, as by a missed downshift. */
double motoredDamage(const enginelab::EngineConfig& config, double revLimitRpm, double targetRpm) {
    auto engine = std::make_unique<Engine>(config);
    if (revLimitRpm > 0.0) {
        engine->ecu.initialiseCalibration(config);
        publishRevLimit(engine->ecu, revLimitRpm);
    }
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    for (int index = 0; index < static_cast<int>(2.0 / stepSeconds); ++index) {
        controls.starterEngaged = engine->simulator.state().rpm < config.idleRpm * 0.85 && index * stepSeconds < 1.5;
        (void)engine->simulator.step(stepSeconds, controls);
    }
    controls.starterEngaged = false;
    double heldRpm = 0.0;
    for (int index = 0; index < static_cast<int>(3.0 / stepSeconds); ++index) {
        const auto rpm = engine->simulator.state().rpm;
        // Positive external torque drives the crank.
        controls.externalTorqueNm = std::clamp(0.2 * (targetRpm - rpm), -400.0, 400.0);
        heldRpm = engine->simulator.step(stepSeconds, controls).state.rpm;
    }
    const auto damage = engine->simulator.state().damage;
    std::printf("  motored at %.0f rpm (held %.0f), limit %.0f: damage %.3g\n",
        targetRpm, heldRpm, revLimitRpm > 0.0 ? revLimitRpm : config.ignition.revLimitRpm, damage);
    require(std::abs(heldRpm - targetRpm) < 0.05 * targetRpm, "the motoring brake must hold its speed");
    return damage;
}

void checkOverrevDamage(const enginelab::EngineConfig& cp2) {
    require(cp2.redlineRpm < cp2.ignition.revLimitRpm, "the CP2's limiter sits above its redline");
    // Between the redline and the limiter: not an over-rev any more.
    require(motoredDamage(cp2, 0.0, 0.5 * (cp2.redlineRpm + cp2.ignition.revLimitRpm)) == 0.0,
        "running between the redline and the limiter does not damage the engine");
    // Past a lowered limiter, well under the redline: an over-rev.
    require(motoredDamage(cp2, 6'000.0, 7'000.0) > 0.0,
        "driven past a lowered limiter, the engine is damaged");
}

/** The ceiling of a dyno run the runtime accepts, with an optional tune. */
double dynoCeiling(const enginelab::EngineConfig& config, double revLimitRpm) {
    auto runtime = std::make_unique<enginelab::EngineRuntime>(config);
    if (revLimitRpm > 0.0) {
        auto draft = enginelab::calibration::makeDraft(*runtime->calibrationStore()->snapshot());
        auto limiter = *draft.find(enginelab::calibration::keys::revLimit);
        std::get<enginelab::calibration::ScalarCalibration>(limiter).value = revLimitRpm;
        draft.set(std::move(limiter));
        require(runtime->calibrationStore()->publish(draft).published, "a rev limit must publish");
    }
    runtime->setIgnitionEnabled(true);
    runtime->start();
    runtime->startDyno();
    auto run = runtime->currentDynoRun();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (run.engineName.empty() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        run = runtime->currentDynoRun();
    }
    runtime->stopDyno();
    runtime->stop();
    require(!run.engineName.empty(), "the dyno run must start");
    std::printf("  dyno, limit %.0f: sweep ceiling %.0f rpm\n",
        revLimitRpm > 0.0 ? revLimitRpm : config.ignition.revLimitRpm, run.sessionConfig.sweepCeilingRpm);
    return run.sessionConfig.sweepCeilingRpm;
}

void checkDynoCeiling(const enginelab::EngineConfig& cp2) {
    const auto authored = std::min(0.95 * std::min(cp2.redlineRpm, cp2.ignition.revLimitRpm),
                                   cp2.ignition.revLimitRpm - 300.0);
    require(std::abs(dynoCeiling(cp2, 0.0) - authored) < 1.0e-6,
        "untuned, the dyno keeps its validated ceiling");
    require(std::abs(dynoCeiling(cp2, 7'000.0) - 0.95 * 7'000.0) < 1.0e-6,
        "a lowered limiter lowers the dyno's ceiling");
    require(std::abs(dynoCeiling(cp2, 12'000.0) - 0.95 * 12'000.0) < 1.0e-6,
        "a raised limiter raises the dyno's ceiling past the redline");
}
} // namespace

int main() {
    try {
        checkEcu();
        checkKnockLimitCurve();
        checkMapReadout();
        const auto catalog = enginelab::loadEngineCatalog(std::filesystem::path(ENGINELAB_CATALOG_ROOT));
        require(catalog.errors.empty(), "the catalogue must load");
        checkSimulator(catalog);
        const auto& cp2 = findEngine(catalog, "CP2 MT-07");
        std::printf("launch control on the running engine\n");
        checkLaunchControl(cp2);
        std::printf("over-rev damage against the active limiter\n");
        checkOverrevDamage(cp2);
        std::printf("dyno ceiling from the active limiter\n");
        checkDynoCeiling(cp2);
        std::printf("active limits: all checks passed\n");
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
