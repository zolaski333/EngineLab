// The dyno absorber holds a light shaft at a steady point.
//
// The absorber's acceleration feedback is a virtual inertia. Scaled with
// displacement alone it reached 26-56 times the shaft's own on light-shaft
// catalogue engines, and behind the speed filters and a frame's delay it
// swung the brake into a limit cycle: stepped from 2,000 to 3,000 rpm, the
// Hayabusa and the 13B scattered 53 and 45 rpm, and a CP2 the runtime dyno caught at
// 1,800 rpm fell into a stall-recovery loop (journal 2026-10-30). A held point
// must scatter by a few rpm, as every other catalogue engine does.
//
// A run the user starts must begin. startDyno() claimed the session before it
// published the request, and a physics tick in between cancelled it as if it
// had been stopped: UserDynoRampLS3Complete once ended in 0.2 s with no point.

#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/runtime/EngineRuntime.hpp>
#include <enginelab/simulation/DynoAbsorberController.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

namespace {
using namespace enginelab;

void require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

EngineConfig findEngine(const EngineCatalogLoadResult& catalog, std::string_view fragment) {
    const auto found = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [&](const auto& entry) { return entry.config.name.find(fragment) != std::string::npos; });
    require(found != catalog.entries.end(), std::string(fragment) + " must exist in the catalogue");
    auto config = found->config;
    normaliseEngineConfig(config);
    return config;
}

/** The driver's starter key: it cranks a stopped engine, lets go once it
 *  runs, and does nothing to a running one (it put the ECU back into its cold
 *  start's air, owner 2026-12-23). A faster starter cranks faster. */
void starterKeyLeavesARunningEngineAlone() {
    EngineConfig config;
    config.idleRpm = 850.0;
    StarterCutout starter;
    require(!starter.engaged(true, true, 850.0, config), "the key does nothing to an idling engine");
    StarterCutout fresh;
    require(fresh.engaged(true, true, 0.0, config), "it cranks a stopped engine");
    require(fresh.engaged(true, true, 400.0, config), "and goes on under the cut-out");
    require(!fresh.engaged(true, true, 700.0, config), "it lets go once the engine runs");
    require(!fresh.engaged(true, true, 650.0, config), "held, it does not mesh again on a running engine");
    require(!fresh.engaged(false, true, 0.0, config), "let go, it stops");
    StarterCutout dry;
    require(dry.engaged(true, false, 0.0, config) && dry.engaged(true, false, 620.0, config),
            "ignition off, it turns the engine for as long as it is held");
    require(starterFreeSpeedRpm(config) == 760.0 && starterMaximumCrankingRpm(config) == 620.0,
            "unset, the starter is today's");
    config.starterFreeSpeedRpm = 380.0;
    require(std::abs(starterMaximumCrankingRpm(config) - 310.0) < 1.0e-9, "half the speed cranks half as fast");
}

/** Wide-open throttle held at `rpm` by a fresh absorber, as the dyno-sweep
 *  harness holds each point: the standard deviation of the absorber's
 *  filtered speed over `sampleSeconds` after `settleSeconds`, its
 *  `held_rpm_stddev`. */
double heldRpmStandardDeviation(EngineSimulator& simulator, const EngineConfig& config,
    double rpm, double settleSeconds, double sampleSeconds) {
    constexpr double dt = 1.0 / 240.0;
    DynoAbsorberController absorber(config);
    absorber.reset(simulator.state().rpm, simulator.state().torqueNm);
    const auto settle = static_cast<int>(settleSeconds / dt), sample = static_cast<int>(sampleSeconds / dt);
    auto sum = 0.0, sumSquares = 0.0;
    for (int step = 0; step < settle + sample; ++step) {
        const auto output = absorber.advance(dt, rpm, simulator.state());
        EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = simulator.state().rpm < dynoStarterCutoutRpm(config);
        controls.throttle = 1.0;
        controls.dynamometerTorqueNm = output.brakeTorqueNm;
        (void)simulator.step(dt, controls);
        if (step < settle) continue;
        sum += output.filteredRpm;
        sumSquares += output.filteredRpm * output.filteredRpm;
    }
    const auto mean = sum / sample;
    require(std::abs(mean - rpm) < 50.0,
        config.name + ": the held speed is the target (" + std::to_string(mean) + " rpm)");
    return std::sqrt(std::max(0.0, sumSquares / sample - mean * mean));
}
} // namespace

int main() {
    starterKeyLeavesARunningEngineAlone();
    const auto catalog = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(catalog.errors.empty() && !catalog.entries.empty(), "the shipped catalogue loads");

    const struct { std::string_view engine; double rpm; } points[] {
        { "Hayabusa", 3'000.0 },
        { "13B", 3'000.0 },
    };
    for (const auto& point : points) {
        // The limit cycle starts on a step between points: held from cold at
        // its target, the Hayabusa scattered 3.9 rpm uncapped. The sweep's
        // own path is a 2,000 rpm hold, then a fresh absorber 1,000 rpm up.
        const auto config = findEngine(catalog, point.engine);
        SimpleEcuModel ecu;
        SimplifiedGasolinePhysics physics;
        FourStrokeEventGenerator events;
        ExhaustGraph exhaust = ExhaustGraph::makeForEngine(config);
        auto simulator = std::make_unique<EngineSimulator>(config, ecu, physics, events, exhaust);
        (void)heldRpmStandardDeviation(*simulator, config, point.rpm - 1'000.0, 5.0, 0.5);
        const auto deviation = heldRpmStandardDeviation(*simulator, config, point.rpm, 2.0, 1.0);
        std::cout << config.name << " held at " << point.rpm << " rpm: deviation "
                  << deviation << " rpm\n";
        require(deviation < 15.0,
            config.name + ": a held point scatters by a few rpm, not a brake limit cycle");
    }

    // Start and stop the runtime's dyno many times on a free-running physics
    // thread: no start may be cancelled before its session begins.
    {
        auto runtime = std::make_unique<EngineRuntime>(findEngine(catalog, "Yamaha CP2"));
        runtime->setRealtimeThrottleEnabled(false);
        runtime->setRealtimeLoadProtectionEnabled(false);
        runtime->start();
        constexpr int starts = 3'000;
        int cancelledBeforeBegin = 0;
        for (int index = 0; index < starts; ++index) {
            // A start right after the last stop lands at the same place in a
            // tick every time: spread the starts over a tick's duration.
            const auto spin = std::chrono::steady_clock::now()
                + std::chrono::microseconds((index * 7'919) % 4'000);
            while (std::chrono::steady_clock::now() < spin) {}
            runtime->startDyno();
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (runtime->dynoRunning() && !runtime->snapshot().dynoActive
                   && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            if (!runtime->dynoRunning()) ++cancelledBeforeBegin;
            runtime->stopDyno();
            while (runtime->dynoRunning() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            require(!runtime->dynoRunning(), "a stopped dyno session ends");
        }
        runtime->stop();
        std::cout << "dyno starts cancelled before their session began: "
                  << cancelledBeforeBegin << " of " << starts << '\n';
        require(cancelledBeforeBegin == 0, "every dyno start begins its session");
    }
    // The key on an idling engine: its start-up air stayed shut, no flare.
    {
        auto runtime = std::make_unique<EngineRuntime>(findEngine(catalog, "Yamaha CP2"));
        runtime->setRealtimeThrottleEnabled(false);
        runtime->setRealtimeLoadProtectionEnabled(false);
        runtime->setIgnitionEnabled(true);
        runtime->setStarterEngaged(true);
        runtime->start();
        const auto begun = std::chrono::steady_clock::now();
        const auto highestUntil = [&](double seconds) {
            auto highest = 0.0;
            while (runtime->snapshot().simulationTimeSeconds < seconds) {
                require(std::chrono::steady_clock::now() - begun < std::chrono::seconds(60), "the engine runs");
                highest = std::max(highest, runtime->snapshot().rpm);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return highest;
        };
        (void)highestUntil(2.0);
        runtime->setStarterEngaged(false);
        (void)highestUntil(9.0);
        const auto idling = highestUntil(11.0);
        runtime->setStarterEngaged(true);
        const auto pressed = highestUntil(13.0);
        runtime->stop();
        std::cout << "highest speed idling " << idling << " rpm, with the starter key held " << pressed << " rpm\n";
        require(idling > 700.0, "the engine idles");
        require(pressed < 1.1 * idling, "the starter key leaves a running engine alone");
    }
    std::cout << "PASS: the dyno absorber holds light shafts and every start begins\n";
    return EXIT_SUCCESS;
}
