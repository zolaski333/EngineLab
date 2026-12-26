// Tuning on the dyno: an ECU edit made while the brake holds a speed.
//
// A dyno session pins its tables, so that a curve is measured on one set. A
// held speed has one live point and no curve: it takes the edits, says what
// each one did to the torque, and its run is marked as a tuning one. A sweep
// still refuses them.

#include <enginelab/calibration/CalibrationStore.hpp>
#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/runtime/EngineRuntime.hpp>
#include <enginelab/runtime/HoldTorqueComparison.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace {
using namespace enginelab;

void require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

bool close(double value, double expected, double tolerance) { return std::abs(value - expected) <= tolerance; }

/** `seconds` of cycles of 0.02 s at `torque`. */
void feed(HoldTorqueComparison& comparison, double torque, double seconds) {
    constexpr double cycle = 0.02;
    for (double time = 0.0; time < seconds; time += cycle) comparison.push(torque, cycle);
}

/** An engine still warming up loses torque by itself: no edit takes the blame.
 *  4 N.m in 8 s is a K20A's first half minute. */
void checkWarmingEngine() {
    HoldTorqueComparison comparison;
    constexpr double cycle = 0.02;
    auto time = 0.0, edits = 0.0;
    const auto run = [&](double seconds) {
        for (const auto end = time + seconds; time < end; time += cycle)
            comparison.push(200.0 + edits + 4.0 * std::exp(-time / 8.0), cycle);
    };
    run(8.0);
    comparison.edited();
    run(6.0);
    require(close(comparison.readout().lastGainNm, 0.0, 0.2),
            "an edit that does nothing gains nothing while the engine warms: "
                + std::to_string(comparison.readout().lastGainNm));
    comparison.edited();
    edits = 1.0;
    run(6.0);
    require(close(comparison.readout().lastGainNm, 1.0, 0.2) && close(comparison.readout().totalGainNm, 1.0, 0.3),
            "and a small one is read: " + std::to_string(comparison.readout().lastGainNm));
}

void checkComparison() {
    HoldTorqueComparison comparison;
    feed(comparison, 100.0, 0.8);
    require(!comparison.readout().torqueSettled, "a torque is not read while the engine settles");
    feed(comparison, 100.0, 5.0);
    require(comparison.readout().torqueSettled && close(comparison.readout().torqueNm, 100.0, 1.0e-6),
            "a held torque settles");
    require(!comparison.readout().gainKnown, "no edit, no gain");

    // The first second after an edit is the engine finding its new state.
    comparison.edited();
    feed(comparison, 60.0, HoldTorqueComparison::settleSeconds);
    feed(comparison, 104.0, 0.5);
    require(!comparison.readout().gainKnown, "a gain waits for a settled torque");
    feed(comparison, 104.0, 5.0);
    require(comparison.readout().gainKnown && close(comparison.readout().lastGainNm, 4.0, 1.0e-6),
            "an edit's gain is the torque after it less the torque before it");

    feed(comparison, 101.0, 60.0);
    require(close(comparison.readout().lastGainNm, 4.0, 1.0e-6) && close(comparison.readout().totalGainNm, 4.0, 1.0e-6),
            "a gain is frozen soon after its edit");
    checkWarmingEngine();

    // Three edits in a row, none given the time to settle: one comparison.
    const auto total = comparison.readout().totalGainNm;
    const auto before = comparison.readout().torqueNm;
    for (int edit = 0; edit < 3; ++edit) {
        comparison.edited();
        feed(comparison, before + edit, 0.4);
    }
    feed(comparison, before + 6.0, 5.0);
    require(close(comparison.readout().lastGainNm, 6.0, 1.0e-3)
                && close(comparison.readout().totalGainNm, total + 6.0, 1.0e-3),
            "edits faster than the torque settles are compared together");
    require(comparison.readout().editCount == 4, "every edit is counted");

    comparison.restart();
    require(!comparison.readout().gainKnown && !comparison.readout().torqueSettled
                && comparison.readout().editCount == 4,
            "another speed has nothing to compare with, and the run keeps its count");
}

EngineConfig findEngine(const EngineCatalogLoadResult& catalog, std::string_view fragment) {
    const auto found = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [&](const auto& entry) { return entry.config.name.find(fragment) != std::string::npos; });
    require(found != catalog.entries.end(), std::string(fragment) + " must exist in the catalogue");
    auto config = found->config;
    normaliseEngineConfig(config);
    return config;
}

/** The whole spark map moved, published as the ECU tuner does. */
std::uint64_t moveSpark(calibration::CalibrationStore& store, double degrees) {
    const auto snapshot = store.snapshot();
    auto draft = calibration::makeDraft(*snapshot);
    const auto* entry = draft.find(calibration::keys::ignitionAdvance);
    require(entry != nullptr, "the engine has a spark map");
    auto map = std::get<calibration::CalibrationTable2D>(*entry);
    for (auto& value : map.values) value += degrees;
    draft.set(std::move(map));
    const auto published = store.publish(draft, { snapshot->revision(), "hold-tuning-test" });
    require(published.published, "the moved spark map is published");
    return store.snapshot()->revision();
}

void waitFor(EngineRuntime& runtime, const std::function<bool(const EngineState&)>& reached, const std::string& what) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!reached(runtime.snapshot())) {
        require(std::chrono::steady_clock::now() < deadline, "in time: " + what);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void checkHeldEngine(const EngineConfig& config) {
    auto runtime = std::make_unique<EngineRuntime>(config);
    runtime->setRealtimeThrottleEnabled(false);
    runtime->setRealtimeLoadProtectionEnabled(false);
    runtime->start();
    const auto store = runtime->calibrationStore();
    runtime->setDynoHoldEnabled(true);
    runtime->setDynoHoldRpm(3'000.0);
    runtime->startDyno();
    waitFor(*runtime, [](const EngineState& state) { return state.dynoTuning.torqueSettled; }, "a settled torque");
    require(runtime->snapshot().dynoTuning.editCount == 0, "a run nobody edited counts no edit");

    const auto edit = [&](double degrees, std::uint32_t count) {
        const auto revision = moveSpark(*store, degrees);
        waitFor(*runtime, [count](const EngineState& state) {
            return state.dynoTuning.editCount == count && state.dynoTuning.gainKnown;
        }, "the gain of edit " + std::to_string(count));
        // Its average ends two seconds after it first shows.
        const auto shown = runtime->snapshot().simulationTimeSeconds;
        waitFor(*runtime, [shown](const EngineState& state) {
            return state.simulationTimeSeconds > shown + 2.5;
        }, "the average's end");
        const auto readout = runtime->snapshot().dynoTuning;
        std::cout << config.name << " at 3,000 rpm, spark " << (degrees > 0.0 ? "+" : "") << degrees
                  << " deg: torque " << readout.torqueNm << " N.m, gain " << readout.lastGainNm
                  << ", total " << readout.totalGainNm << '\n';
        require(runtime->currentDynoRun().calibrationRevision == revision,
                "the point measured is the edited tables'");
        return readout;
    };
    const auto retarded = edit(-10.0, 1);
    require(retarded.lastGainNm < -0.02 * retarded.torqueNm, "ten degrees less spark lose torque");
    const auto restored = edit(10.0, 2);
    require(restored.lastGainNm > 0.02 * restored.torqueNm, "given back, they gain it");
    require(std::abs(restored.totalGainNm) < 0.01 * restored.torqueNm, "and the engine is back where it began");

    // Another speed starts another comparison.
    runtime->setDynoHoldRpm(2'500.0);
    waitFor(*runtime, [](const EngineState& state) { return !state.dynoTuning.torqueSettled; }, "the moved setpoint");
    waitFor(*runtime, [](const EngineState& state) { return state.dynoTuning.torqueSettled; }, "the new speed's torque");
    require(!runtime->snapshot().dynoTuning.gainKnown, "a gain never spans two speeds");

    runtime->stopDyno();
    waitFor(*runtime, [&](const EngineState&) { return !runtime->dynoRunning(); }, "the run's end");
    const auto history = runtime->dynoHistory();
    require(history.size() == 1 && history.back().status == DynoRunStatus::completed
                && history.back().tuningEditCount == 2,
            "the finished run is marked with its two edits");

    // A sweep keeps the tables it began with.
    runtime->setDynoMode(DynoMode::steppedCalibration);
    const auto began = store->snapshot()->revision();
    runtime->startDyno();
    waitFor(*runtime, [](const EngineState& state) { return state.dynoActive && !state.dynoPreparing; }, "the sweep");
    (void)moveSpark(*store, -10.0);
    const auto edited = runtime->snapshot().simulationTimeSeconds;
    waitFor(*runtime, [edited](const EngineState& state) { return state.simulationTimeSeconds > edited + 1.0; },
            "a second of sweep");
    const auto run = runtime->currentDynoRun();
    require(run.calibrationRevision == began && run.tuningEditCount == 0,
            "a sweep takes no edit: its curve is one set of tables'");
    runtime->stopDyno();
    waitFor(*runtime, [&](const EngineState&) { return !runtime->dynoRunning(); }, "the sweep's end");
    runtime->stop();
}
} // namespace

int main() {
    checkComparison();
    const auto catalog = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(catalog.errors.empty() && !catalog.entries.empty(), "the shipped catalogue loads");
    checkHeldEngine(findEngine(catalog, "LS3"));
    std::cout << "PASS: a held speed takes the ECU's edits and says what each one did\n";
}
