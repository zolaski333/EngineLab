// Shift styles: how a gear change is made (TransmissionConfig::shiftStyle).
//
// A real engine, ECU and driveline are coupled the way EngineRuntime couples
// them (the driveline advances on the previous frame's engine state; a blip
// opens the throttle past the driver's; a quickshifter cut reaches the ECU),
// and one shift is measured on its result, not on its implementation:
//  - a quickshifter upshift cuts the ignition for its cut length, keeps the
//    drive gap well below a clutch shift's, and lands synchronised;
//  - a dual-clutch upshift has no torque gap at all, leaves every other
//    firing unlit, in turn, its fuel burning in the exhaust, and lets the
//    engine fall in one go;
//  - a gearbox that works its own clutch launches on launch control: brake and
//    throttle hold the launch speed, letting the brake go starts the car;
//  - an auto-blipped downshift brings the engine to the new gear's speed
//    before the dogs engage, where a clutch downshift without it slips hard.
// The references are the behaviour of the real devices (an ignition cut of a
// few tens of ms, no gap for a dual clutch, a matched blip), not numbers read
// back from this simulator.

#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/physics/FlamePhysicsModel.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/runtime/DriverCommandArbiter.hpp>
#include <enginelab/runtime/DrivelineModel.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <enginelab/serialization/YamlEngineSerializer.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace {
constexpr double stepSeconds = 1.0 / 240.0;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

const enginelab::EngineConfig& findEngine(
    const enginelab::EngineCatalogLoadResult& catalog, std::string_view fragment) {
    const auto found = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [&](const auto& entry) { return entry.config.name.find(fragment) != std::string::npos; });
    require(found != catalog.entries.end(), "expected engine must exist in the catalogue");
    return found->config;
}

double rpmFromOmega(double omega) { return omega * 60.0 / (2.0 * std::numbers::pi); }

/** One engine, ECU and driveline, stepped as EngineRuntime steps them. */
class Rig final {
public:
    explicit Rig(const enginelab::EngineConfig& config)
        : config_(config), exhaust_(enginelab::ExhaustGraph::makeForEngine(config)),
          simulator_(config, ecu_, physics_, events_, exhaust_), driveline_(config) {}

    struct Tick final {
        enginelab::DrivelineOutput drive;
        enginelab::EngineState state;
    };

    Tick step(double throttle, double clutch, bool starter = false, double brake = 0.0) {
        Tick tick;
        const auto vehicle = enginelab::advanceVehicle(driveline_, stepSeconds, simulator_.state(), 0.0,
            enginelab::DriverInputs { throttle, clutch, brake });
        tick.drive = vehicle.drive;
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = starter;
        enginelab::applyVehicleStep(controls, vehicle);
        tick.state = simulator_.step(stepSeconds, controls).state;
        return tick;
    }

    /** Starts the engine, idles in neutral, then launches in first at full
     * throttle and holds it there until `rpm`. */
    void launchTo(double rpm) {
        driveline_.requestGear(-1);
        for (int index = 0; index < static_cast<int>(8.0 / stepSeconds); ++index) {
            const auto time = index * stepSeconds;
            step(0.0, 0.0, simulator_.state().rpm < config_.idleRpm * 0.85 && time < 3.0);
        }
        driveline_.requestGear(0);
        const auto launchSteps = static_cast<int>(0.9 / stepSeconds);
        for (int index = 0; index < launchSteps; ++index)
            step(1.0, static_cast<double>(index) / launchSteps);
        for (int index = 0; index < static_cast<int>(10.0 / stepSeconds); ++index) {
            const auto tick = step(1.0, 1.0);
            if (tick.state.rpm >= rpm && !tick.drive.shiftInProgress
                    && std::abs(tick.drive.clutchSlipRpm) < 2.0 * config_.transmission.clutchLockSpeedRpm)
                return;
        }
        require(false, config_.name + " must reach the shift speed in first");
    }

    /** The engine's own tables, launch control set: its speed, and by its
     * cuts (0) or its retard (1). */
    void fitLaunchControl(double rpm, double type) {
        ecu_.initialiseCalibration(config_);
        auto draft = enginelab::calibration::makeDraft(*ecu_.calibrationStore()->snapshot());
        const auto put = [&draft](std::string_view key, double value) {
            const auto* found = draft.find(key);
            require(found != nullptr, "a petrol engine's tables carry launch control and its type");
            auto entry = *found;
            std::get<enginelab::calibration::ScalarCalibration>(entry).value = value;
            draft.set(std::move(entry));
        };
        put(enginelab::calibration::keys::launchLimit, rpm);
        put(enginelab::calibration::keys::launchType, type);
        require(ecu_.calibrationStore()->publish(draft).published, "launch control must publish");
    }

    enginelab::DrivelineModel& driveline() { return driveline_; }
    double rpm() const { return simulator_.state().rpm; }
    double shownFlameKw() {
        simulator_.captureGasFieldNow();
        auto shown = simulator_.gasField().afterfireHeatReleaseKw;
        for (const auto& outlet : simulator_.gasField().outlets)
            shown = std::max(shown, outlet.afterfireHeatReleaseKw);
        return shown;
    }
    const enginelab::EngineState& state() const { return simulator_.state(); }
    const enginelab::EngineConfig& config() const { return config_; }
    double wheelOmega(const Tick& tick) const {
        return tick.drive.vehicleSpeedMps / config_.vehicle.tireRadiusM;
    }
    double gearRatio(int gear) const {
        return config_.transmission.gearRatios[static_cast<std::size_t>(gear)]
            * config_.transmission.finalDriveRatio;
    }

private:
    enginelab::EngineConfig config_;
    enginelab::SimpleEcuModel ecu_;
    enginelab::SimplifiedGasolinePhysics physics_;
    enginelab::FourStrokeEventGenerator events_;
    enginelab::ExhaustGraph exhaust_;
    enginelab::EngineSimulator simulator_;
    enginelab::DrivelineModel driveline_;
};

struct UpshiftResult final {
    double cutSeconds { 0.0 };        // frames with the ignition cut
    bool sparkCutSeen { false };      // the ECU actually dropped the spark
    double gapSeconds { 0.0 };        // wheel torque below half the new gear's
    double syncSeconds { -1.0 };      // to the new gear, clutch locked
    double minimumWheelShare { 1.0 }; // lowest wheel torque / new gear's
    double syncErrorShare { 1.0 };    // |engine - new gear speed| / that speed
    double peakWheelShare { 0.0 };    // highest wheel torque / new gear's
    double pushImpulse { 0.0 };       // integral of the excess over it, s
    double advanceBefore { 0.0 };     // ignition advance before the shift
    double lowestAdvance { 0.0 };     // lowest advance until synchronised
    int misfiredCycles { 0 };         // cylinder cycles that misfired, to sync
    int misfiredCylinders { 0 };      // how many cylinders took part
    double stalledSeconds { 0.0 };    // longest the falling engine made no new low
    int cutSparks { 0 };              // sparks commanded while every other one is asked unlit
    int cutUnlit { 0 };               // of them, those that lit nothing
    int outOfTurn { 0 };              // furthest the unlit ones strayed from one in two
    double exhaustBurnMg { 0.0 };     // fuel burnt in the exhaust over 0.25 s
    double shownFlameKw { 0.0 };      // the most heat the 3-D view's flames were given
};

UpshiftResult measureUpshift(enginelab::EngineConfig config, enginelab::ShiftStyle style,
                             double dualClutchRetardDegrees = -1.0, double shiftAtRedlineShare = 0.70,
                             double dualClutchCylinderCut = -1.0, double shiftSeconds = -1.0) {
    config.transmission.shiftStyle = style;
    if (shiftSeconds > 0.0) config.transmission.shiftDurationSeconds = shiftSeconds;
    if (dualClutchRetardDegrees >= 0.0)
        config.transmission.dualClutchUpshiftRetardDegrees = dualClutchRetardDegrees;
    if (dualClutchCylinderCut >= 0.0)
        config.transmission.dualClutchUpshiftCylinderCutFraction = dualClutchCylinderCut;
    auto rig = std::make_unique<Rig>(config);
    rig->launchTo(config.redlineRpm * shiftAtRedlineShare);
    // Wheel torque before the shift, over the last 0.1 s.
    double before = 0.0;
    double advanceBefore = 0.0;
    const auto beforeSteps = static_cast<int>(0.1 / stepSeconds);
    for (int index = 0; index < beforeSteps; ++index) {
        const auto tick = rig->step(1.0, 1.0);
        before += tick.drive.wheelTorqueNm / beforeSteps;
        advanceBefore += tick.state.ignitionAdvanceDegrees / beforeSteps;
    }
    const auto expectedAfter = before * rig->gearRatio(1) / rig->gearRatio(0);
    const auto rpmAtShift = rig->rpm();
    rig->driveline().shiftUp();
    UpshiftResult result;
    result.advanceBefore = advanceBefore;
    result.lowestAdvance = advanceBefore;
    const auto lockBand = 2.0 * config.transmission.clutchLockSpeedRpm;
    std::array<bool, 32> wasMisfiring {};
    std::array<bool, 32> tookPart {};
    auto lowestRpm = 1.0e9;
    auto lowestAt = -1;
    auto sparks = rig->state().commandedSparkEventCount;
    auto unlit = rig->state().misfireEventCount;
    for (int index = 0; index < static_cast<int>(1.0 / stepSeconds); ++index) {
        const auto tick = rig->step(1.0, 1.0);
        if (tick.drive.alternateFiringCut) {
            result.cutSparks += static_cast<int>(tick.state.commandedSparkEventCount - sparks);
            result.cutUnlit += static_cast<int>(tick.state.misfireEventCount - unlit);
            result.outOfTurn = std::max(result.outOfTurn, std::abs(2 * result.cutUnlit - result.cutSparks));
        }
        sparks = tick.state.commandedSparkEventCount;
        unlit = tick.state.misfireEventCount;
        result.shownFlameKw = std::max(result.shownFlameKw, rig->shownFlameKw());
        if (index * stepSeconds < 0.25)
            result.exhaustBurnMg += tick.state.exhaustAfterfireFuelBurnMgPerSecond * stepSeconds;
        if (result.syncSeconds < 0.0) {
            // From the first fall (the engine still climbs for a moment) until
            // the speeds have all but met: from there it follows the car.
            if (tick.state.rpm < lowestRpm) {
                lowestRpm = tick.state.rpm;
                lowestAt = index;
            } else if (lowestRpm < 0.97 * rpmAtShift && tick.drive.clutchSlipRpm > 300.0) {
                result.stalledSeconds = std::max(result.stalledSeconds, (index - lowestAt) * stepSeconds);
            }
            const auto count = std::min<std::size_t>(
                tick.state.cylinderStateCount, wasMisfiring.size());
            for (std::size_t cylinder = 0; cylinder < count; ++cylinder) {
                const auto misfiring = tick.state.cylinderStates[cylinder].misfiring;
                if (misfiring && !wasMisfiring[cylinder]) {
                    ++result.misfiredCycles;
                    tookPart[cylinder] = true;
                }
                wasMisfiring[cylinder] = misfiring;
            }
        }
        if (tick.drive.ignitionCut) {
            result.cutSeconds += stepSeconds;
            result.sparkCutSeen = result.sparkCutSeen || !tick.state.ecuSparkEnabled;
        }
        const auto share = tick.drive.wheelTorqueNm / std::max(1.0, expectedAfter);
        if (result.syncSeconds < 0.0) {
            result.minimumWheelShare = std::min(result.minimumWheelShare, share);
            result.peakWheelShare = std::max(result.peakWheelShare, share);
            result.pushImpulse += std::max(0.0, share - 1.0) * stepSeconds;
            result.lowestAdvance = std::min(result.lowestAdvance, tick.state.ignitionAdvanceDegrees);
            if (share < 0.5) result.gapSeconds += stepSeconds;
        }
        if (result.syncSeconds < 0.0 && tick.drive.engagedGear == 1 && !tick.drive.shiftInProgress
                && std::abs(tick.drive.clutchSlipRpm) < lockBand) {
            result.syncSeconds = (index + 1) * stepSeconds;
            const auto gearRpm = rpmFromOmega(rig->wheelOmega(tick) * rig->gearRatio(1));
            result.syncErrorShare = std::abs(tick.state.rpm - gearRpm) / std::max(1.0, gearRpm);
        }
    }
    result.misfiredCylinders = static_cast<int>(
        std::count(tookPart.begin(), tookPart.end(), true));
    std::printf("  %-34s %-11s cut %5.1f ms spark-off %d gap %5.1f ms sync %6.1f ms"
                " wheel %5.2f-%5.2f push %5.1f ms sync err %5.3f advance %5.1f -> %5.1f deg"
                " misfired %d cycles on %d cylinders, stalled %4.1f ms; %d of %d unlit in turn (off by %d),"
                " %.0f mg burnt in the exhaust, flames given %.2f kW\n",
        config.name.c_str(), enginelab::shiftStyleName(style), result.cutSeconds * 1000.0,
        result.sparkCutSeen ? 1 : 0, result.gapSeconds * 1000.0, result.syncSeconds * 1000.0,
        result.minimumWheelShare, result.peakWheelShare, result.pushImpulse * 1000.0, result.syncErrorShare,
        result.advanceBefore,
        result.lowestAdvance, result.misfiredCycles, result.misfiredCylinders, result.stalledSeconds * 1000.0,
        result.cutUnlit, result.cutSparks, result.outOfTurn, result.exhaustBurnMg,
        result.shownFlameKw);
    return result;
}

struct DownshiftResult final {
    double engagedRpmShare { 0.0 }; // engine speed / new gear's at engagement
    double peakSlipRpm { 0.0 };     // after the new gear engages
    double peakBlip { 0.0 };
};

/** Third gear at part throttle, closed throttle, then down to second. */
DownshiftResult measureDownshift(enginelab::EngineConfig config, bool blipper,
                                 enginelab::ShiftStyle style = enginelab::ShiftStyle::sequential) {
    config.transmission.shiftStyle = style;
    config.transmission.autoBlipper = blipper;
    auto rig = std::make_unique<Rig>(config);
    rig->launchTo(config.redlineRpm * 0.55);
    rig->driveline().requestGear(2);
    for (int index = 0; index < static_cast<int>(1.5 / stepSeconds); ++index) rig->step(0.35, 1.0);
    for (int index = 0; index < static_cast<int>(0.3 / stepSeconds); ++index) rig->step(0.0, 1.0);
    rig->driveline().shiftDown();
    DownshiftResult result;
    auto engaged = false;
    for (int index = 0; index < static_cast<int>(0.6 / stepSeconds); ++index) {
        const auto tick = rig->step(0.0, 1.0);
        result.peakBlip = std::max(result.peakBlip, tick.drive.blipThrottle);
        // From the moment second gear carries the drive: halfway through a
        // clutch shift's timer, at the dogs' engagement for a blipped one.
        if (!engaged && tick.drive.engagedGear == 1) {
            engaged = true;
            const auto gearRpm = rpmFromOmega(rig->wheelOmega(tick) * rig->gearRatio(1));
            result.engagedRpmShare = tick.state.rpm / std::max(1.0, gearRpm);
        }
        if (engaged) result.peakSlipRpm = std::max(result.peakSlipRpm, std::abs(tick.drive.clutchSlipRpm));
    }
    require(engaged, config.name + " must complete the downshift");
    std::printf("  %-34s blipper %d engaged at %5.3f of the gear's speed, peak slip %6.0f rpm,"
                " peak blip %4.2f\n",
        config.name.c_str(), blipper ? 1 : 0, result.engagedRpmShare, result.peakSlipRpm,
        result.peakBlip);
    return result;
}

/** Third gear, throttle shut, the driver pulls the clutch and changes down
 * with it held out: the gear must change at once and no blipper may act. */
void checkClutchHeldDownshift(enginelab::EngineConfig config) {
    config.transmission.shiftStyle = enginelab::ShiftStyle::sequential;
    config.transmission.autoBlipper = true;
    auto rig = std::make_unique<Rig>(config);
    rig->launchTo(config.redlineRpm * 0.55);
    rig->driveline().requestGear(2);
    for (int index = 0; index < static_cast<int>(1.5 / stepSeconds); ++index) rig->step(0.35, 1.0);
    Rig::Tick before {};
    // Long enough for the engine to fall below the lower gear's speed, so a
    // blipper would have something to do.
    for (int index = 0; index < static_cast<int>(1.0 / stepSeconds); ++index) before = rig->step(0.0, 0.0);
    std::printf("  before the downshift: gear %d, %.0f rpm, %.1f m/s\n",
        before.drive.engagedGear + 1, before.state.rpm, before.drive.vehicleSpeedMps);
    rig->driveline().shiftDown();
    double peakBlip = 0.0;
    int framesToEngage = -1;
    for (int index = 0; index < static_cast<int>(0.5 / stepSeconds); ++index) {
        const auto tick = rig->step(0.0, 0.0);
        peakBlip = std::max(peakBlip, tick.drive.blipThrottle);
        if (framesToEngage < 0 && tick.drive.engagedGear == 1) framesToEngage = index + 1;
    }
    std::printf("  %-34s clutch held: engaged after %d frame(s), peak blip %4.2f\n",
        config.name.c_str(), framesToEngage, peakBlip);
    require(peakBlip == 0.0, "no blip while the driver holds the clutch out");
    require(framesToEngage == 1, "with the clutch held out the gear changes at once");
}

/** A dual clutch (or an automated manual) ignores the pedal: in first at
 * idle, the pedal down and nothing else, it creeps; on the brake it stops;
 * it never stalls. */
void checkDualClutchCreep(enginelab::EngineConfig config,
                          enginelab::ShiftStyle style = enginelab::ShiftStyle::dualClutch) {
    config.transmission.shiftStyle = style;
    config.transmission.automaticShifting = false;
    auto rig = std::make_unique<Rig>(config);
    rig->driveline().requestGear(-1);
    for (int index = 0; index < static_cast<int>(6.0 / stepSeconds); ++index)
        rig->step(0.0, 0.0, rig->rpm() < config.idleRpm * 0.85 && index * stepSeconds < 3.0);
    rig->driveline().requestGear(0);
    double lowestRpm = 1.0e9;
    Rig::Tick last {};
    for (int index = 0; index < static_cast<int>(8.0 / stepSeconds); ++index) {
        last = rig->step(0.0, 0.0);
        lowestRpm = std::min(lowestRpm, last.state.rpm);
    }
    const auto creepSpeed = last.drive.vehicleSpeedMps;
    for (int index = 0; index < static_cast<int>(6.0 / stepSeconds); ++index) {
        last = rig->step(0.0, 0.0, false, 1.0);
        lowestRpm = std::min(lowestRpm, last.state.rpm);
    }
    std::printf("  %-34s dual clutch creep %.2f m/s, braked %.2f m/s, lowest %4.0f rpm\n",
        config.name.c_str(), creepSpeed, last.drive.vehicleSpeedMps, lowestRpm);
    require(creepSpeed > 0.5, "a dual clutch creeps at idle with the pedal ignored");
    require(std::abs(last.drive.vehicleSpeedMps) < 0.05, "on the brake a creeping dual clutch stops");
    require(lowestRpm > 0.6 * config.idleRpm, "a dual clutch never stalls the engine");
}

/** Launch control on a gearbox that works its own clutch: brake and throttle
 * together on the line hold the launch speed with the clutch open; the brake
 * let go, the car starts on it and the clutch locks. */
void checkPilotedLaunch(enginelab::EngineConfig config, enginelab::ShiftStyle style, double type) {
    config.transmission.shiftStyle = style;
    config.transmission.automaticShifting = false;
    const auto launchRpm = 4'000.0;
    auto rig = std::make_unique<Rig>(config);
    rig->fitLaunchControl(launchRpm, type);
    rig->driveline().requestGear(-1);
    for (int index = 0; index < static_cast<int>(6.0 / stepSeconds); ++index)
        rig->step(0.0, 0.0, rig->rpm() < config.idleRpm * 0.85 && index * stepSeconds < 3.0);
    rig->driveline().requestGear(0);
    for (int index = 0; index < static_cast<int>(1.0 / stepSeconds); ++index) rig->step(0.0, 1.0, false, 1.0);
    // Three seconds on the line, the last one read.
    const auto holdSteps = static_cast<int>(3.0 / stepSeconds);
    const auto readSteps = static_cast<int>(1.0 / stepSeconds);
    double meanRpm = 0.0;
    double meanAdvance = 0.0;
    double lowRpm = 1.0e9;
    double highRpm = 0.0;
    double highAdvance = -90.0;
    auto sparkCut = false;
    double unlitShare = 0.0;
    double shaftRpm = 0.0;
    std::array<bool, 32> cylinderCut {};
    double lineSpeed = 0.0;
    for (int index = 0; index < holdSteps; ++index) {
        const auto tick = rig->step(1.0, 1.0, false, 1.0);
        lineSpeed = std::max(lineSpeed, std::abs(tick.drive.vehicleSpeedMps));
        if (index < holdSteps - readSteps) continue;
        meanRpm += tick.state.rpm / readSteps;
        meanAdvance += tick.state.ignitionAdvanceDegrees / readSteps;
        lowRpm = std::min(lowRpm, tick.state.rpm);
        highRpm = std::max(highRpm, tick.state.rpm);
        highAdvance = std::max(highAdvance, tick.state.ignitionAdvanceDegrees);
        sparkCut = sparkCut || !tick.state.ecuSparkEnabled || tick.state.ecuAlternatingSparkCutActive;
        shaftRpm += tick.state.forcedInductionShaftSpeedRpm / readSteps;
        const auto count = std::min<std::size_t>(tick.state.cylinderStateCount, cylinderCut.size());
        for (std::size_t cylinder = 0; cylinder < count; ++cylinder) {
            if (!tick.state.cylinderStates[cylinder].misfiring) continue;
            cylinderCut[cylinder] = true;
            unlitShare += 1.0 / (static_cast<double>(count) * readSteps);
        }
    }
    // The brake let go: the car leaves, and the clutch locks.
    double leftSeconds = -1.0;
    double lockedSeconds = -1.0;
    double bogRpm = 1.0e9;
    for (int index = 0; index < static_cast<int>(6.0 / stepSeconds) && lockedSeconds < 0.0; ++index) {
        const auto tick = rig->step(1.0, 1.0);
        const auto seconds = (index + 1) * stepSeconds;
        bogRpm = std::min(bogRpm, tick.state.rpm);
        if (leftSeconds < 0.0 && tick.drive.vehicleSpeedMps > enginelab::launchControlReleaseSpeedMps)
            leftSeconds = seconds;
        if (tick.drive.clutchPressure > 0.99 && tick.drive.vehicleSpeedMps > 1.0
                && std::abs(tick.drive.clutchSlipRpm) < 2.0 * config.transmission.clutchLockSpeedRpm)
            lockedSeconds = seconds;
    }
    std::printf("  %-34s %-16s %s: held %5.0f rpm (%5.0f-%5.0f), %5.1f deg; 5 km/h after %.2f s, locked after"
                " %.2f s, lowest %5.0f rpm; unlit %.2f, turbo %6.0f rpm\n",
        config.name.c_str(), enginelab::shiftStyleName(style), type > 0.5 ? "retard" : "cut", meanRpm, lowRpm,
        highRpm, meanAdvance, leftSeconds, lockedSeconds, bogRpm, unlitShare, shaftRpm);
    require(std::abs(meanRpm - launchRpm) < 0.10 * launchRpm,
        "brake and throttle on the line hold the engine at the launch speed");
    require(lineSpeed < 0.1, "the car stands while it is held");
    if (type > 0.5) {
        require(!sparkCut, "held by its retard, the limiter cuts nothing");
        // A third of the firings go unlit, two thirds on a turbo, in turn on
        // every cylinder, and burn in the exhaust: they spin the turbo up.
        const auto turbo = config.forcedInduction.enabled;
        require(unlitShare > (turbo ? 0.45 : 0.15) && unlitShare < (turbo ? 0.85 : 0.55),
            "a share of the firings goes unlit");
        require(std::count(cylinderCut.begin(), cylinderCut.end(), true)
                == static_cast<std::ptrdiff_t>(config.cylinders.size()), "on every cylinder in turn");
        require(!turbo || shaftRpm > 75'000.0, "and a turbo is spun up on the line");
        require(meanAdvance < -10.0 && highAdvance < 0.0, "and the spark is late and stays so");
    } else {
        require(sparkCut, "held by its cuts, firings are cut (control)");
    }
    require(leftSeconds > 0.0 && leftSeconds < 1.5, "the brake let go, the car leaves");
    require(lockedSeconds > 0.0, "and the clutch locks");
    require(bogRpm > 0.5 * launchRpm, "without pulling the engine down");
}

/** Second gear high in the revs, first requested: a dual clutch refuses a
 * downshift that would over-rev the engine; a manual box lets the driver do
 * it (the money shift). Returns the gear engaged after the request. */
int overRevDownshift(enginelab::EngineConfig config, enginelab::ShiftStyle style) {
    config.transmission.shiftStyle = style;
    config.transmission.automaticShifting = false;
    auto rig = std::make_unique<Rig>(config);
    rig->launchTo(config.redlineRpm * 0.55);
    rig->driveline().requestGear(1);
    for (int index = 0; index < static_cast<int>(6.0 / stepSeconds); ++index) {
        const auto tick = rig->step(1.0, 1.0);
        if (tick.drive.engagedGear == 1 && !tick.drive.shiftInProgress
                && tick.state.rpm > 0.75 * config.redlineRpm) break;
    }
    rig->driveline().requestGear(0);
    int engaged = -1;
    for (int index = 0; index < static_cast<int>(1.0 / stepSeconds); ++index)
        engaged = rig->step(0.0, 1.0).drive.engagedGear;
    std::printf("  %-34s %-11s second at 75 %% of redline, first requested: gear %d engaged\n",
        config.name.c_str(), enginelab::shiftStyleName(style), engaged + 1);
    return engaged;
}

/** After top dead centre the chamber's turbulence only fades: at constant
 * volume du'/dt = -u'^2 / (3 L) leaves 1 / (1 + u0 t / (3 L)) of it. */
void checkTurbulenceDecay() {
    constexpr auto intensityMps = 10.0;
    constexpr auto heightM = 0.010;
    constexpr auto boreM = 0.086;
    auto still = 1.0;
    auto expanding = 1.0;
    auto expandingHeightM = heightM;
    for (int step = 0; step < 100; ++step) {
        still = enginelab::FlamePhysicsModel::decayedTurbulenceShare(still, intensityMps, boreM, heightM, heightM,
                                                                     1.0e-5);
        const auto nextHeightM = expandingHeightM * 1.01;
        expanding = enginelab::FlamePhysicsModel::decayedTurbulenceShare(expanding, intensityMps, boreM,
                                                                         expandingHeightM, nextHeightM, 1.0e-5);
        expandingHeightM = nextHeightM;
    }
    require(std::abs(still - 0.75) < 0.002, "turbulence must decay as its own dissipation sets it");
    require(expanding < still, "and faster as the charge expands");
}

/** The ECU leaves every other firing unlit only where there is a spark. */
void checkEcuAlternateCut(enginelab::EngineConfig config) {
    enginelab::EngineState state;
    state.rpm = config.redlineRpm * 0.8;
    state.throttle = 1.0;
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    controls.throttle = 1.0;
    const auto command = [&] {
        enginelab::SimpleEcuModel ecu;
        return ecu.evaluate(config, state, controls);
    };
    require(!command().alternateFiringCutActive, "no upshift, no cut (control)");
    controls.shiftAlternateFiringCut = true;
    const auto cut = command();
    require(cut.alternateFiringCutActive && cut.fuelEnabled && cut.sparkEnabled && cut.cylinderCutFraction == 0.0,
        "an upshift's cut leaves the fuel and the other sparks");
    require(!cut.lambdaLearningAllowed, "an unlit charge is no lambda observation");
    config.fuel = enginelab::FuelType::diesel;
    require(!command().alternateFiringCutActive, "a diesel has no spark to cut");
}

void checkSerialisation() {
    auto config = enginelab::makeDefaultInlineFour();
    config.transmission.shiftStyle = enginelab::ShiftStyle::sequential;
    config.transmission.quickshifter = false;
    config.transmission.quickshifterCutSeconds = 0.08;
    config.transmission.autoBlipper = false;
    config.transmission.dualClutchUpshiftCylinderCutFraction = 0.4;
    const enginelab::YamlEngineSerializer yaml;
    const enginelab::JsonEngineSerializer json;
    for (const auto* serializer : { static_cast<const enginelab::IEngineSerializer*>(&yaml),
                                    static_cast<const enginelab::IEngineSerializer*>(&json) }) {
        const auto encoded = serializer->encode(config);
        const auto decoded = serializer->decode(encoded);
        require(decoded && decoded.config->transmission.shiftStyle == enginelab::ShiftStyle::sequential
                && !decoded.config->transmission.quickshifter
                && std::abs(decoded.config->transmission.quickshifterCutSeconds - 0.08) < 1.0e-9
                && !decoded.config->transmission.autoBlipper
                && std::abs(decoded.config->transmission
                        .dualClutchUpshiftCylinderCutFraction - 0.4) < 1.0e-9,
            "an engine file must keep its shift style, quickshifter, blipper and dual-clutch cut");
        auto unknown = encoded;
        const auto at = unknown.find("sequential");
        require(at != std::string::npos, "the shift style must be written by name");
        unknown.replace(at, std::string_view("sequential").size(), "automatic");
        require(!serializer->decode(unknown), "an unknown shift style must be refused");
    }
    require(enginelab::parseShiftStyle("dual_clutch") == enginelab::ShiftStyle::dualClutch,
        "dual_clutch must name the dual-clutch style");
    require(enginelab::parseShiftStyle("automated_manual") == enginelab::ShiftStyle::automatedManual
            && std::string_view(enginelab::shiftStyleName(enginelab::ShiftStyle::automatedManual))
                == "automated_manual",
        "automated_manual must name the single-clutch automated style");
}
} // namespace

int main() {
    try {
        checkTurbulenceDecay();
        checkEcuAlternateCut(enginelab::makeDefaultInlineFour());
        checkSerialisation();
        const auto catalog = enginelab::loadEngineCatalog(std::filesystem::path(ENGINELAB_CATALOG_ROOT));
        require(catalog.errors.empty(), "the catalogue must load");
        const auto& cp2 = findEngine(catalog, "CP2 MT-07");
        const auto& jz = findEngine(catalog, "2JZ");
        require(cp2.transmission.shiftStyle == enginelab::ShiftStyle::sequential
                && cp2.transmission.quickshifter && !cp2.transmission.autoBlipper,
            "the catalogue CP2 shifts up through a quickshifter, down through its clutch");
        require(jz.transmission.shiftStyle == enginelab::ShiftStyle::manual,
            "the catalogue 2JZ keeps its manual gearbox");
        // A motorcycle's wheels, chain and clutch basket, reflected to the
        // road in first gear, are a small share of its mass (a car's
        // defaults made them 90 % of a CP2's).
        for (const auto& entry : catalog.entries) {
            const auto& config = entry.config;
            if (config.vehicle.massKg > 500.0 || config.transmission.gearRatios.empty()) continue;
            const auto& box = config.transmission;
            const auto first = box.gearRatios.front() * box.finalDriveRatio;
            const auto radius = config.vehicle.tireRadiusM;
            const auto equivalentKg = (box.drivenWheelInertiaKgM2 + box.differentialInertiaKgM2
                + box.gearboxInputInertiaKgM2 * first * first) / (radius * radius);
            std::printf("  %-34s rotating inertia in first: %5.1f kg on %5.0f kg\n", config.name.c_str(),
                equivalentKg, config.vehicle.massKg);
            require(equivalentKg < 0.2 * config.vehicle.massKg,
                config.name + ": a motorcycle's rotating inertia must not weigh like a car's");
        }

        std::printf("upshift 1 -> 2 at full throttle, 70 %% of redline\n");
        const auto cp2Manual = measureUpshift(cp2, enginelab::ShiftStyle::manual);
        const auto cp2Quick = measureUpshift(cp2, enginelab::ShiftStyle::sequential);
        const auto jzManual = measureUpshift(jz, enginelab::ShiftStyle::manual);
        const auto jzDual = measureUpshift(jz, enginelab::ShiftStyle::dualClutch);
        std::printf("dual-clutch upshift 1 -> 2 at 85 %% of redline, spark retard 20 and 0 deg\n");
        const auto jzRetard = measureUpshift(jz, enginelab::ShiftStyle::dualClutch, 20.0, 0.85, 0.0);
        const auto jzNoRetard = measureUpshift(jz, enginelab::ShiftStyle::dualClutch, 0.0, 0.85, 0.0);
        std::printf("and as an engine saved with an injection cut of 0.76\n");
        const auto jzCut = measureUpshift(jz, enginelab::ShiftStyle::dualClutch, 20.0, 0.85, 0.76);
        const auto i5Cut = measureUpshift(findEngine(catalog, "I5"), enginelab::ShiftStyle::dualClutch, 20.0, 0.85,
                                          0.76);
        std::printf("the default intervention\n");
        const auto jzDefault = measureUpshift(jz, enginelab::ShiftStyle::dualClutch, -1.0, 0.85);
        const auto i5Default = measureUpshift(findEngine(catalog, "I5"), enginelab::ShiftStyle::dualClutch, -1.0,
                                              0.85);
        const auto k20Default = measureUpshift(findEngine(catalog, "K20"), enginelab::ShiftStyle::dualClutch, -1.0,
                                               0.85);
        // Eight cylinders run their pass on the worker threads.
        const auto v8Default = measureUpshift(findEngine(catalog, "LS3"), enginelab::ShiftStyle::dualClutch, -1.0,
                                              0.85);

        // Quickshifter: the ignition is cut for the authored length (one
        // frame of rounding), the ECU really drops the spark, and the drive
        // comes back much sooner than through a clutch shift.
        require(std::abs(cp2Quick.cutSeconds - cp2.transmission.quickshifterCutSeconds) <= stepSeconds + 1.0e-9,
            "a quickshifter must cut the ignition for its cut length");
        require(cp2Quick.sparkCutSeen, "the quickshifter cut must reach the ECU's spark");
        require(cp2Manual.cutSeconds == 0.0 && jzDual.cutSeconds == 0.0,
            "only a quickshifter cuts the ignition");
        require(cp2Quick.syncSeconds > 0.0 && cp2Quick.syncErrorShare < 0.03,
            "a quickshifted CP2 must end in second, at its speed");
        require(cp2Quick.gapSeconds < 0.6 * cp2Manual.gapSeconds,
            "a quickshifter must keep the drive gap well below a clutch shift's");

        // Dual clutch: the oncoming clutch carries the drive throughout.
        require(jzDual.syncSeconds > 0.0 && jzDual.syncErrorShare < 0.03,
            "a dual-clutch 2JZ must end in second, at its speed");
        require(jzDual.gapSeconds == 0.0 && jzDual.minimumWheelShare > 0.5,
            "a dual-clutch upshift must have no torque gap");
        require(jzManual.gapSeconds > 0.05, "a clutch shift must have a torque gap (control)");
        // Its torque intervention: the spark is retarded while the clutch
        // pulls the engine down. The 2JZ's clutch is at its capacity through
        // the pull-down either way, so the push's peak stays; the engine,
        // making less torque, reaches the new speed sooner and the push is
        // shorter.
        require(jzRetard.lowestAdvance < jzNoRetard.lowestAdvance - 8.0,
            "a loaded dual-clutch upshift must retard the spark");
        require(jzRetard.pushImpulse < 0.98 * jzNoRetard.pushImpulse,
            "the spark retard must shorten the push the wheel feels");
        require(jzNoRetard.gapSeconds == 0.0 && jzNoRetard.syncErrorShare < 0.03,
            "without it the hand-over still completes with no gap");
        // Every other firing goes unlit, in turn whatever the cylinder count,
        // as three real gearboxes sound (journal 2026-12-27: the exhaust's
        // strongest line falls to half the firing rate); the others are lit
        // past the map's -10 deg floor, and the engine falls in one go.
        for (const auto* shift : { &jzDefault, &i5Default, &k20Default, &v8Default }) {
            require(shift->cutSparks >= 8 && shift->outOfTurn <= 1,
                "a dual clutch's upshift leaves every other firing unlit, in turn");
            require(shift->exhaustBurnMg > 10.0, "and their fuel burns in the exhaust");
            require(shift->lowestAdvance < -10.5, "and lights the others past the map's floor");
            require(shift->stalledSeconds < 0.0125, "and the engine falls to the new gear in one go");
            // One frame may read low: the clutch locks on an engine whose last
            // unlit cylinders have not fired again yet (LS3).
            require(shift->gapSeconds < 1.5 * stepSeconds && shift->syncSeconds > 0.0
                    && shift->syncErrorShare < 0.03,
                "with no gap, ending at the new gear's speed");
        }
        // The hand-over takes the time it is set to, though the intervention
        // takes most of the engine's torque away (user report 2026-12-27: a
        // clutch still pressed for the full torque took 50-134 ms for any
        // setting from 80 to 400).
        for (const auto* fragment : { "2JZ", "I5", "K20" })
            for (const auto seconds : { 0.11, 0.40 }) {
                const auto timed = measureUpshift(findEngine(catalog, fragment), enginelab::ShiftStyle::dualClutch,
                                                  -1.0, 0.85, -1.0, seconds);
                require(timed.syncSeconds > 0.85 * seconds && timed.syncSeconds < 1.2 * seconds + 0.03,
                    "a dual clutch's hand-over takes the time it is set to");
            }
        // The outlets flame only with the backfires switched on.
        auto popping = findEngine(catalog, "K20");
        popping.ignition.limiterKeepsFuel = true;
        const auto k20Popping = measureUpshift(popping, enginelab::ShiftStyle::dualClutch, -1.0, 0.85);
        require(k20Popping.shownFlameKw > 1.0, "with backfires on the upshift flames (control)");
        for (const auto* shift : { &jzDefault, &i5Default, &k20Default, &v8Default })
            require(shift->shownFlameKw < 0.02, "with backfires off an upshift shows no flame");
        // An engine saved with an injection cut keeps it, spread over the
        // cylinders in firing order, and nothing else: those cycles misfire,
        // and the engine, making less torque, pushes the wheel less. Without a retard there is no intervention at all.
        require(jzNoRetard.misfiredCycles == 0 && jzNoRetard.cutSparks == 0,
            "without a retard every firing is kept (control)");
        require(jzCut.cutSparks == 0 && i5Cut.cutSparks == 0, "a saved injection cut replaces the spark's");
        // The clutch once followed the torque the cut had taken away and let
        // go: the I5's speed stood still some 20 ms half-way (user report
        // 2026-12-26). Three frames are what its lone firings lift it for.
        require(i5Cut.stalledSeconds < 3.5 * stepSeconds, "with firings cut, the engine still falls in one go");
        require(jzCut.misfiredCycles >= 4 && jzCut.misfiredCylinders >= 3,
            "a dual-clutch upshift's injection cut must drop firings across the cylinders");
        require(jzCut.pushImpulse < 0.98 * jzNoRetard.pushImpulse,
            "the injection cut must shorten the push the wheel feels");
        require(jzCut.gapSeconds == 0.0 && jzCut.syncSeconds > 0.0 && jzCut.syncErrorShare < 0.03,
            "with the cut the hand-over still completes with no gap");

        std::printf("downshift 3 -> 2, throttle shut\n");
        const auto blipped = measureDownshift(cp2, true);
        const auto unblipped = measureDownshift(cp2, false);
        require(blipped.peakBlip > 0.2, "the blipper must open the throttle");
        require(blipped.engagedRpmShare > 0.95,
            "a blipped downshift must engage at the new gear's speed");
        require(blipped.peakSlipRpm < 0.3 * unblipped.peakSlipRpm,
            "a blipped downshift must slip far less than an unblipped one");
        require(unblipped.peakBlip == 0.0, "no blip without the blipper");

        std::printf("driver's clutch and the dual clutch's own\n");
        checkClutchHeldDownshift(cp2);
        checkDualClutchCreep(jz);
        require(overRevDownshift(jz, enginelab::ShiftStyle::dualClutch) == 1,
            "a dual clutch must refuse a downshift that over-revs the engine");
        require(overRevDownshift(jz, enginelab::ShiftStyle::manual) == 0,
            "a manual box lets the driver over-rev on a downshift");

        std::printf("launch control without a clutch pedal, 4,000 rpm\n");
        const auto& k20 = findEngine(catalog, "K20");
        for (const auto style : { enginelab::ShiftStyle::dualClutch, enginelab::ShiftStyle::automatedManual,
                                  enginelab::ShiftStyle::cvt })
            checkPilotedLaunch(k20, style, 0.0);
        checkPilotedLaunch(k20, enginelab::ShiftStyle::dualClutch, 1.0);
        checkPilotedLaunch(jz, enginelab::ShiftStyle::dualClutch, 1.0);

        // An automated manual: one clutch, worked by the gearbox. It
        // ignores the pedal and starts on its own clutch, as a dual clutch
        // does; its upshift cuts fuel and spark, then opens that clutch, so
        // the drive has a manual's gap without the engine running free
        // (owner 2026-11-14); it blips down and refuses an over-revving
        // downshift.
        std::printf("automated manual (one clutch, no pedal)\n");
        const auto jzAutomated = measureUpshift(jz, enginelab::ShiftStyle::automatedManual);
        require(jzAutomated.syncSeconds > 0.0 && jzAutomated.syncErrorShare < 0.03,
            "an automated-manual 2JZ must end in second, at its speed");
        require(jzAutomated.gapSeconds > 0.05 && jzAutomated.cutSeconds > 0.05,
            "an automated manual's upshift cuts the ignition and has a clutch shift's torque gap");
        checkDualClutchCreep(jz, enginelab::ShiftStyle::automatedManual);
        const auto automatedDown = measureDownshift(cp2, true, enginelab::ShiftStyle::automatedManual);
        require(automatedDown.peakBlip > 0.2 && automatedDown.engagedRpmShare > 0.95,
            "an automated manual blips its downshift to the new gear's speed");
        require(overRevDownshift(jz, enginelab::ShiftStyle::automatedManual) == 1,
            "an automated manual must refuse a downshift that over-revs the engine");
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
    std::cout << "Shift style tests passed\n";
    return EXIT_SUCCESS;
}
