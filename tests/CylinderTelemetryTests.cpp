// What the telemetry shows of the cylinders: the mean-work torque counts the
// work over the engine's own cycle (audit LOG-02), and each cylinder shows
// the gas of its own exhaust port, not the engine's average (audit LOG-03).
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <numbers>
#include <string>

namespace {
void require(bool condition, const std::string& message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

const enginelab::EngineConfig& findEngine(const enginelab::EngineCatalogLoadResult& catalog,
                                          const std::string& fragment) {
    const auto found = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [&](const auto& entry) { return entry.config.name.find(fragment) != std::string::npos; });
    require(found != catalog.entries.end(), "the catalogue has " + fragment);
    return found->config;
}

/** The torque over a cycle is the fuel's work over the radians of one. */
void checkMeanWork(const enginelab::EngineConfig& config, double revolutionsPerCycle) {
    enginelab::EngineState state;
    state.rpm = 3'000.0;
    state.manifoldPressureKpa = 95.0;
    state.load = 1.0;
    enginelab::EcuCommand ecu;
    ecu.fuelEnabled = true;
    ecu.sparkEnabled = true;
    ecu.targetAirFuelRatio = 13.0;
    ecu.fuelCorrection = 1.0;
    ecu.ignitionAdvanceDegrees = 25.0;
    const auto result = enginelab::SimplifiedGasolinePhysics {}.evaluateCombustion(config, state, {}, ecu, 101.0);
    const auto workJ = result.fuelMassMgPerCycle * config.fuelProperties.lowerHeatingValueMjPerKg
        * result.thermalEfficiency;
    require(workJ > 10.0, config.name + " burns");
    const auto expected = workJ / (revolutionsPerCycle * 2.0 * std::numbers::pi);
    std::cout << config.name << ": " << result.indicatedTorqueNm << " Nm for " << expected << '\n';
    require(std::abs(result.indicatedTorqueNm - expected) < 1.0e-6 * expected,
            config.name + ": the mean-work torque is the work over one cycle");
}

/** One cylinder of a warm four sparks 22 degrees ahead of the others: more of
    its heat is spent in the cylinder, and its own exhaust runs cooler. */
void checkExhaustTemperatures(enginelab::EngineConfig config) {
    config.cylinders.front().ignitionOffsetDegrees = -22.0;
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    auto simulator = std::make_unique<enginelab::EngineSimulator>(config, ecu, physics, events, exhaust);
    constexpr auto step = 1.0 / 240.0;
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    for (int index = 0; index < static_cast<int>(12.0 / step); ++index) {
        const auto time = index * step;
        const auto rpm = simulator->state().rpm;
        controls.starterEngaged = time < 2.0 && rpm < config.idleRpm * 0.85;
        controls.throttle = time > 2.0 ? 0.4 : 0.1;
        controls.dynamometerTorqueNm = time > 2.0 ? std::clamp(0.3 * (rpm - 3'000.0), 0.0, 400.0) : 0.0;
        (void)simulator->step(step, controls);
    }
    const auto& state = simulator->state();
    require(state.rpm > 1'500.0, "the engine runs under load");
    auto sum = 0.0;
    auto others = 0.0;
    const auto count = config.cylinders.size();
    for (std::size_t index = 0; index < count; ++index) {
        const auto own = state.cylinderStates[index].exhaustTemperatureC;
        std::cout << "cylinder " << index + 1 << ": " << own << " C\n";
        sum += own;
        if (index > 0) others += own / static_cast<double>(count - 1U);
    }
    std::cout << "engine: " << state.exhaustTemperatureC << " C\n";
    require(std::abs(sum / static_cast<double>(count) - state.exhaustTemperatureC) < 1.0e-6,
            "the engine's exhaust temperature is its cylinders' mean");
    // 8 C here; 0.004 C when each cylinder showed the engine's average.
    require(others - state.cylinderStates[0].exhaustTemperatureC > 4.0,
            "the early cylinder shows an exhaust temperature of its own");
}
} // namespace

int main() {
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    checkExhaustTemperatures(findEngine(catalog, "K20A"));
    checkMeanWork(findEngine(catalog, "K20A"), 2.0);
    checkMeanWork(findEngine(catalog, "RD350"), 1.0);
    checkMeanWork(findEngine(catalog, "13B"), 3.0);
    std::cout << "Cylinder telemetry: PASS\n";
    return 0;
}
