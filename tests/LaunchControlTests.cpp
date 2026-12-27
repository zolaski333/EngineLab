// Launch control (two-step): standing in gear under throttle, the ECU's limiter
// cuts at the calibration's launch speed; rolling, or with it at zero, the
// normal rev limit applies. By its retard type it lights the engine late behind a
// plate held part shut instead, a share of the firings unlit.

#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>

#include <cstdlib>
#include <iostream>
#include <string_view>
#include <utility>
#include <variant>

namespace {
using namespace enginelab;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void publishScalar(SimpleEcuModel& ecu, std::string_view key, double value) {
    auto draft = calibration::makeDraft(*ecu.calibrationStore()->snapshot());
    const auto* found = draft.find(key);
    require(found != nullptr, "the tables carry the setting");
    auto entry = *found;
    std::get<calibration::ScalarCalibration>(entry).value = value;
    draft.set(std::move(entry));
    require(ecu.calibrationStore()->publish(draft).published, "the setting must publish");
    ecu.beginFrame();
}

void publishLaunchRpm(SimpleEcuModel& ecu, double rpm) {
    publishScalar(ecu, calibration::keys::launchLimit, rpm);
}

/** Launch control by retard: on its speed the engine is lit well after top dead
 *  centre, the plate part shut and a share of the firings unlit; the limiter
 *  only stands behind it. */
void checkRetardType() {
    auto config = makeDefaultInlineFour();
    SimpleEcuModel ecu;
    ecu.initialiseCalibration(config);
    ecu.beginFrame();
    const auto type = ecu.calibrationStore()->snapshot()->scalar(calibration::keys::launchType);
    require(type.has_value() && *type == 0.0, "a petrol engine's launch control cuts by default");
    publishLaunchRpm(ecu, 4'000.0);

    EngineState state;
    state.coolantTemperatureC = 90.0;
    state.manifoldPressureKpa = config.ambientPressureKpa;
    state.gear = 0;
    EngineControls controls;
    controls.ignitionEnabled = true;
    controls.throttle = 1.0;
    auto time = 1.0;
    // Held at one speed long enough for the ECU's filtered rate to settle.
    const auto settled = [&](const EngineConfig& engine, double rpm) {
        EcuCommand command;
        for (int index = 0; index < 120; ++index) {
            time += 0.01;
            state.rpm = rpm;
            state.simulationTimeSeconds = time;
            command = ecu.evaluate(engine, state, controls);
        }
        return command;
    };

    const auto cut = settled(config, 4'000.0);
    require(cut.sparkCutFraction == 0.0, "the cut type is the limiter's own (control)");
    require(cut.launchControlRpm == 4'000.0, "the ECU tells the gearbox its launch speed");
    require(!cut.sparkEnabled || cut.alternatingSparkCutActive, "the cut type cuts at the launch speed (control)");

    publishScalar(ecu, calibration::keys::launchType, 1.0);
    const auto free = settled(config, 2'500.0);
    require(free.ignitionAdvanceDegrees > 5.0 && free.effectiveThrottle == 1.0 && free.sparkCutFraction == 0.0,
        "well under the launch speed the engine pulls on its map, the plate as the pedal asks");
    const auto held = settled(config, 4'000.0);
    std::cout << "retard at the launch speed: " << held.ignitionAdvanceDegrees << " deg, plate "
              << held.effectiveThrottle << '\n';
    require(held.sparkEnabled && held.fuelEnabled && !held.alternatingSparkCutActive && !held.softRevLimiterActive,
        "the retard type leaves the limiter's cuts alone");
    require(held.sparkCutFraction > 0.30 && held.sparkCutFraction < 0.37, "it leaves one firing in three unlit");
    require(settled(config, 4'050.0).sparkCutFraction > held.sparkCutFraction
            && settled(config, 3'950.0).sparkCutFraction < held.sparkCutFraction,
        "more over the launch speed, fewer under it");
    require(held.ignitionAdvanceDegrees < -10.0
            && held.ignitionAdvanceDegrees >= -calibration::ecuLimits::launchSparkAtdcDegrees,
        "and lights them late, past the map's own floor");
    require(held.effectiveThrottle > 0.0 && held.effectiveThrottle < 0.5, "with the plate held part shut");
    require(hasActiveLimit(held.activeLimits, ActiveLimit::launchControl)
            && !hasActiveLimit(held.activeLimits, ActiveLimit::revLimiter),
        "launch control is what holds the engine, not the rev limiter");
    require(held.mapReadout.launchRetardDegrees > 10.0, "and the tuner can say so");
    const auto run = settled(config, 4'450.0);
    require(!run.sparkEnabled || !run.fuelEnabled, "an engine that runs past it still meets the limiter");

    static_cast<void>(settled(config, 4'000.0));
    const auto taken = settled(config, 3'300.0);
    require(taken.effectiveThrottle == 1.0 && taken.ignitionAdvanceDegrees > 5.0 && taken.sparkCutFraction == 0.0,
        "pulled down by the clutch, the engine gets all its torque back");
    static_cast<void>(settled(config, 4'000.0));
    state.vehicleSpeedMps = 3.0;
    const auto rolling = settled(config, 4'000.0);
    require(rolling.effectiveThrottle == 1.0 && rolling.ignitionAdvanceDegrees > 5.0
            && rolling.sparkCutFraction == 0.0, "rolling, it lets go");
    state.vehicleSpeedMps = 0.0;

    // Anti-lag armed in launch mode brings its own late spark and needs the
    // plate open.
    auto turbo = config;
    turbo.forcedInduction.enabled = true;
    turbo.forcedInduction.type = ForcedInductionType::turbocharger;
    static_cast<void>(settled(turbo, 2'500.0));
    require(settled(turbo, 4'000.0).sparkCutFraction > 0.62, "a turbo engine leaves two in three unlit");
    auto draft = calibration::makeDefaultEcuCalibration(turbo);
    const auto put = [&draft](std::string_view key, double value) {
        const auto* found = draft.find(key);
        require(found != nullptr, "a turbocharged petrol engine's tables carry the setting");
        auto entry = *found;
        std::get<calibration::ScalarCalibration>(entry).value = value;
        draft.set(std::move(entry));
    };
    const auto retards = [&draft, &turbo] {
        calibration::CalibrationStore store;
        require(store.publish(draft, { 0, "test" }).published, "the turbo's tables publish");
        return launchControlRetards(turbo, *store.snapshot());
    };
    put(calibration::keys::launchType, 1.0);
    require(retards(), "a turbo engine may retard too");
    put(calibration::keys::antiLagEnabled, 1.0);
    require(retards(), "with anti-lag in rally mode as well");
    put(calibration::keys::antiLagMode, 1.0);
    require(!retards(), "with anti-lag in launch mode it cuts");

    // Tables saved before the type take it, cutting; a diesel has none.
    auto older = calibration::makeDefaultEcuCalibration(config);
    require(older.erase(calibration::keys::launchType), "the type can be taken out");
    calibration::addMissingDefaultSettings(older, config);
    const auto* added = older.find(calibration::keys::launchType);
    require(added != nullptr && std::get<calibration::ScalarCalibration>(*added).value == 0.0,
        "older tables take the cut");
    auto diesel = config;
    diesel.fuel = FuelType::diesel;
    require(calibration::syncEquipmentSettings(older, diesel)
            && older.find(calibration::keys::launchType) == nullptr,
        "a diesel, with no spark to retard, carries no type");
}

} // namespace

int main() {
    const auto config = makeDefaultInlineFour();
    SimpleEcuModel ecu;
    ecu.initialiseCalibration(config);
    ecu.beginFrame();
    require(launchControlRpm(*ecu.calibrationStore()->snapshot()) == 0.0, "launch control is off by default");

    EngineState state;
    state.coolantTemperatureC = 90.0;
    state.manifoldPressureKpa = config.ambientPressureKpa;
    state.gear = 0; // first: the driveline counts its gears from 0, -1 is neutral
    state.vehicleSpeedMps = 0.0;
    EngineControls controls;
    controls.ignitionEnabled = true;
    controls.throttle = 1.0;
    auto time = 1.0;
    // Each evaluation a little later, past the limiter's own hold time.
    const auto at = [&](double rpm) {
        state.rpm = rpm;
        time += 1.0;
        state.simulationTimeSeconds = time;
        return ecu.evaluate(config, state, controls);
    };

    require(at(4'500.0).sparkEnabled && !hasActiveLimit(at(4'500.0).activeLimits, ActiveLimit::launchControl),
        "off, the engine revs freely at 4,500 rpm in gear at a standstill");

    publishLaunchRpm(ecu, 4'000.0);
    const auto held = at(4'100.0);
    require(!held.sparkEnabled || !held.fuelEnabled, "at a standstill above the launch speed the limiter cuts");
    require(hasActiveLimit(held.activeLimits, ActiveLimit::launchControl), "and reports launch control");
    require(held.revLimitRpm == activeRevLimitRpm(config, *ecu.calibrationStore()->snapshot()),
        "the engine's rev limit itself is unchanged (over-rev damage stays relative to it)");

    // Well below the launch speed the limiter lets go.
    const auto below = at(3'000.0);
    require(below.sparkEnabled && below.fuelEnabled, "below the launch speed the engine fires");

    state.vehicleSpeedMps = 3.0;
    const auto rolling = at(4'100.0);
    require(rolling.sparkEnabled && rolling.fuelEnabled
            && !hasActiveLimit(rolling.activeLimits, ActiveLimit::launchControl),
        "rolling above 5 km/h, launch control lets go");

    state.vehicleSpeedMps = 0.0;
    controls.throttle = 0.3;
    const auto partThrottle = at(4'100.0);
    require(partThrottle.sparkEnabled && partThrottle.fuelEnabled, "at part throttle it does not hold");

    controls.throttle = 1.0;
    state.gear = -1;
    const auto neutral = at(4'100.0);
    require(neutral.sparkEnabled && neutral.fuelEnabled, "in neutral (or on the dyno) it does not hold");

    checkRetardType();
    std::cout << "launch control: ok\n";
    return 0;
}
