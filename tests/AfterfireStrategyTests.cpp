// The pops-and-bangs map's limits (calibration `afterfire.*`): a time on one
// lift, a decay, a maximum speed and a minimum coolant temperature, set by a
// tuner on the late-spark overrun strategy the Audio workshop switches on.
// Each is off at zero, and a table without them runs the ECU exactly as one
// with them at zero, command for command. Set, the map runs within its time,
// thins out over its decay through the injection cut, gives way to the clean
// fuel cut past its time, above its speed and under its coolant temperature,
// and says so by its blocker bit. A pressed throttle starts a new lift.
//
// The engine-level proof (the exhaust's reaction stops with the map) is the
// EngineLab.AfterfirePopsLimits test, which runs EngineLabAfterfireHarness.

#include <enginelab/calibration/CalibrationStore.hpp>
#include <enginelab/calibration/CalibrationTypes.hpp>
#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/foundation/EngineTypes.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using namespace enginelab;
namespace keys = calibration::keys;

int failures = 0;

void require(bool condition, const std::string& message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
}

constexpr std::array<std::string_view, 4> popsKeys {
    keys::afterfireMaximumSeconds, keys::afterfireDecaySeconds,
    keys::afterfireMaximumRpm, keys::afterfireMinimumCoolant,
};

EngineConfig popsEngine() {
    auto config = makeDefaultInlineFour();
    config.fuel = FuelType::gasoline;
    config.exhaustAfterfire.strategy = ExhaustAfterfireStrategy::lateSparkOverrun;
    config.exhaustAfterfire.enabled = true;
    config.exhaustAfterfire.overrunSparkAdvanceDegrees = -30.0;
    config.exhaustAfterfire.overrunMinimumRpm = 2'500.0;
    config.exhaustAfterfire.overrunMaximumThrottle = 0.02;
    return config;
}

/** A warm engine taken to 4,000 rpm at half throttle (which arms the
 *  overrun map), then lifted: the ECU is evaluated every 10 ms. */
struct Lift final {
    explicit Lift(const EngineConfig& engine) : config(engine) {
        ecu.initialise(config);
        state.simulationTimeSeconds = 1.0;
        state.coolantTemperatureC = 90.0;
        state.rpm = 4'000.0;
        state.throttle = 0.5;
        (void)ecu.evaluate(config, state, EngineControls { true, false, 0.5, 0.0 });
    }
    void set(std::string_view key, double value) {
        auto draft = calibration::makeDraft(*ecu.calibrationStore()->snapshot());
        const auto* found = draft.find(key);
        require(found != nullptr, "a petrol four-stroke's tables carry " + std::string(key));
        if (found == nullptr) return;
        auto entry = *found;
        std::get<calibration::ScalarCalibration>(entry).value = value;
        draft.set(std::move(entry));
        require(ecu.calibrationStore()->publish(draft).published, std::string(key) + " publishes within its range");
        ecu.beginFrame();
    }
    void erase() {
        auto draft = calibration::makeDraft(*ecu.calibrationStore()->snapshot());
        for (const auto key : popsKeys) require(draft.erase(key), "the pops limits can be taken out");
        require(ecu.calibrationStore()->publish(draft).published, "tables without the pops limits publish");
        ecu.beginFrame();
    }
    EcuCommand step(double throttle = 0.0) {
        state.simulationTimeSeconds += 0.01;
        state.throttle = throttle;
        return ecu.evaluate(config, state, EngineControls { true, false, throttle, 0.0 });
    }
    /** The command `seconds` after the lift's first step. */
    EcuCommand liftFor(double seconds) {
        auto command = step();
        for (auto elapsed = 0.01; elapsed < seconds - 1.0e-9; elapsed += 0.01) command = step();
        return command;
    }
    EngineConfig config;
    SimpleEcuModel ecu;
    EngineState state;
};

bool blocked(const EcuCommand& command, AfterfireBlocker bit) {
    return afterfireBlocked(command.overrunAfterfireBlockers, bit);
}

bool same(const EcuCommand& a, const EcuCommand& b) {
    return a.overrunAfterfireActive == b.overrunAfterfireActive && a.fuelEnabled == b.fuelEnabled
        && a.sparkEnabled == b.sparkEnabled && a.ignitionAdvanceDegrees == b.ignitionAdvanceDegrees
        && a.fuelCorrection == b.fuelCorrection && a.cylinderCutFraction == b.cylinderCutFraction
        && a.overrunAfterfireBlockers == b.overrunAfterfireBlockers
        && a.decelerationFuelCutActive == b.decelerationFuelCutActive
        && a.lambdaLearningAllowed == b.lambdaLearningAllowed && a.targetAirFuelRatio == b.targetAirFuelRatio;
}

/** Off at zero: the tables without them, with them at zero, and with every
 *  one set on an engine whose backfires are off run the ECU alike. */
void testOffIsToday() {
    const auto config = popsEngine();
    Lift without(config);
    without.erase();
    Lift zero(config);
    auto run = [](Lift& lift, std::vector<EcuCommand>& out) {
        for (int index = 0; index < 150; ++index) {
            lift.state.rpm = 4'000.0 - 10.0 * index;
            out.push_back(lift.step());
        }
        out.push_back(lift.step(0.4));
        for (int index = 0; index < 50; ++index) out.push_back(lift.step());
    };
    std::vector<EcuCommand> a;
    std::vector<EcuCommand> b;
    run(without, a);
    run(zero, b);
    auto alike = a.size() == b.size();
    for (std::size_t index = 0; alike && index < a.size(); ++index) alike = same(a[index], b[index]);
    require(alike, "tables at zero run the ECU as tables without the pops limits");
    require(a[10].overrunAfterfireActive, "and the map runs on the lift (the comparison is not vacuous)");

    auto off = config;
    disableBackfires(off);
    Lift plain(off);
    Lift limited(off);
    limited.set(keys::afterfireMaximumSeconds, 0.2);
    limited.set(keys::afterfireMaximumRpm, 3'000.0);
    limited.set(keys::afterfireMinimumCoolant, 120.0);
    std::vector<EcuCommand> c;
    std::vector<EcuCommand> d;
    run(plain, c);
    run(limited, d);
    alike = c.size() == d.size();
    for (std::size_t index = 0; alike && index < c.size(); ++index) alike = same(c[index], d[index]);
    require(alike, "with backfires off the pops limits change nothing");
}

/** The map's own air (`overrunAirCharge`): the ECU holds the plate at the
 *  opening that passes it, wider the faster the engine turns, and the map
 *  goes on at that opening. At zero, or with the backfires off, nothing
 *  moves the plate. */
void testOverrunAir() {
    auto config = popsEngine();
    Lift shut(config);
    config.exhaustAfterfire.overrunAirCharge = 0.25;
    Lift held(config);
    const auto without = shut.liftFor(0.20);
    const auto with = held.liftFor(0.20);
    require(without.overrunAfterfireActive && without.effectiveThrottle < 0.02,
            "without its own air the map runs under a shut throttle");
    require(with.overrunAfterfireActive && with.effectiveThrottle > 0.05
                && with.effectiveThrottle < 0.60,
            "with a quarter of a charge the map holds the plate part open");
    held.state.rpm = 3'000.0;
    const auto slower = held.step();
    require(slower.overrunAfterfireActive
                && slower.effectiveThrottle < with.effectiveThrottle - 0.005,
            "and less open as the engine slows");
    auto off = config;
    disableBackfires(off);
    Lift clean(off);
    require(clean.liftFor(0.20).effectiveThrottle < 0.02,
            "with backfires off the air setting opens nothing");
}

void testDuration() {
    Lift lift(popsEngine());
    lift.set(keys::afterfireMaximumSeconds, 0.5);
    const auto early = lift.liftFor(0.30);
    require(early.overrunAfterfireActive && early.fuelEnabled && early.cylinderCutFraction == 0.0,
            "within its time the map keeps its fuel");
    const auto late = lift.liftFor(0.40);
    require(!late.overrunAfterfireActive && !late.fuelEnabled && late.decelerationFuelCutActive,
            "past its time the overrun is a clean fuel cut");
    require(blocked(late, AfterfireBlocker::timeUp)
                && std::string_view(afterfireBlockerName(late.overrunAfterfireBlockers))
                    == "pops time up (open the throttle again)",
            "and the blocker says the time is up");
    require(!blocked(early, AfterfireBlocker::timeUp), "the time-up bit is clear while it runs");
    // The throttle pressed again starts a new lift.
    lift.state.rpm = 4'000.0;
    (void)lift.step(0.5);
    const auto again = lift.liftFor(0.20);
    require(again.overrunAfterfireActive && !blocked(again, AfterfireBlocker::timeUp),
            "a new lift has its time again");
}

void testDecay() {
    Lift lift(popsEngine());
    lift.set(keys::afterfireMaximumSeconds, 0.5);
    lift.set(keys::afterfireDecaySeconds, 1.0);
    const auto full = lift.liftFor(0.40);
    require(full.overrunAfterfireActive && full.cylinderCutFraction == 0.0, "before the decay every firing is fuelled");
    const auto half = lift.liftFor(0.60);
    require(half.overrunAfterfireActive && std::abs(half.cylinderCutFraction - 0.5) < 0.03,
            "half way through the decay half the firings lose their fuel (" + std::to_string(half.cylinderCutFraction)
                + ")");
    require(!half.lambdaLearningAllowed, "a cut firing's air is no lambda observation");
    const auto gone = lift.liftFor(0.60);
    require(!gone.overrunAfterfireActive && !gone.fuelEnabled && blocked(gone, AfterfireBlocker::timeUp),
            "after the decay the overrun is a clean fuel cut");
    // Decay alone: it starts at the map's first firing.
    Lift alone(popsEngine());
    alone.set(keys::afterfireDecaySeconds, 2.0);
    const auto quarter = alone.liftFor(0.50);
    require(quarter.overrunAfterfireActive && std::abs(quarter.cylinderCutFraction - 0.25) < 0.03,
            "a decay without a duration starts at the lift");
}

void testMaximumSpeed() {
    Lift lift(popsEngine());
    lift.set(keys::afterfireMaximumRpm, 3'500.0);
    lift.set(keys::afterfireMaximumSeconds, 0.5);
    const auto high = lift.liftFor(0.30);
    require(!high.overrunAfterfireActive && !high.fuelEnabled && blocked(high, AfterfireBlocker::aboveMaximumRpm)
                && std::string_view(afterfireBlockerName(high.overrunAfterfireBlockers))
                    == "engine speed above the pops' maximum",
            "above its maximum speed the map gives way to the clean fuel cut");
    // The time counts from the map's first firing, not from the lift.
    lift.state.rpm = 3'400.0;
    const auto below = lift.liftFor(0.40);
    require(below.overrunAfterfireActive && below.fuelEnabled && below.overrunAfterfireBlockers == 0U,
            "below it the map runs, with its whole time");
}

void testCoolant() {
    Lift lift(popsEngine());
    lift.set(keys::afterfireMinimumCoolant, 80.0);
    lift.state.coolantTemperatureC = 60.0;
    const auto cold = lift.liftFor(0.20);
    require(!cold.overrunAfterfireActive && !cold.fuelEnabled && blocked(cold, AfterfireBlocker::coolantTooCold),
            "a cold engine does not pop");
    lift.state.coolantTemperatureC = 85.0;
    const auto warm = lift.liftFor(0.10);
    require(warm.overrunAfterfireActive && warm.overrunAfterfireBlockers == 0U, "a warm one does");
}

void testTables() {
    auto config = popsEngine();
    const auto tables = calibration::makeDefaultEcuCalibration(config);
    for (const auto key : popsKeys) {
        const auto* entry = tables.find(key);
        const auto* scalar = entry != nullptr ? std::get_if<calibration::ScalarCalibration>(entry) : nullptr;
        require(scalar != nullptr && scalar->value == 0.0
                    && !calibration::metadataOf(*entry).description.empty(),
                "a petrol four-stroke's tables carry " + std::string(key) + " at zero, with its help");
    }
    // Out of range is refused.
    calibration::CalibrationStore store;
    auto draft = tables;
    auto entry = *draft.find(keys::afterfireMaximumSeconds);
    std::get<calibration::ScalarCalibration>(entry).value = calibration::ecuLimits::maximumAfterfireSeconds + 1.0;
    draft.set(std::move(entry));
    require(!store.publish(draft).published, "a pops duration past its limit is refused");
    // Tables saved before them take them at zero.
    auto saved = tables;
    for (const auto key : popsKeys) (void)saved.erase(key);
    calibration::addMissingDefaultSettings(saved, config);
    for (const auto key : popsKeys) {
        const auto* added = saved.find(key);
        const auto* scalar = added != nullptr ? std::get_if<calibration::ScalarCalibration>(added) : nullptr;
        require(scalar != nullptr && scalar->value == 0.0, "older tables take " + std::string(key) + " at zero");
    }
    // A two-stroke keeps its fuel on the overrun, a diesel has no spark: no
    // pops limits.
    auto twoStroke = config;
    twoStroke.cycle = EngineCycle::twoStroke;
    auto diesel = config;
    diesel.fuel = FuelType::diesel;
    for (const auto* other : { &twoStroke, &diesel }) {
        auto otherTables = tables;
        (void)calibration::syncEquipmentSettings(otherTables, *other);
        for (const auto key : popsKeys)
            require(otherTables.find(key) == nullptr, "an engine that cannot pop has no " + std::string(key));
    }
}

} // namespace

int main() {
    testOffIsToday();
    testOverrunAir();
    testDuration();
    testDecay();
    testMaximumSpeed();
    testCoolant();
    testTables();
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return EXIT_FAILURE;
    }
    std::cout << "afterfire strategy: all checks passed\n";
    return EXIT_SUCCESS;
}
