// The soft rev limiter cuts half of the sparks just under the limit. Its cut
// must fall on every cylinder alike (audit PHY-10): it followed a 120 Hz
// clock, and an engine whose cycle beats with that clock kept cutting the
// same cylinders.
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
struct Case final {
    enginelab::EngineConfig config;
    /** Held this far under the limit by a brake; 0: free, at the limiter. */
    double underLimitRpm {};
    double meanRpm {};
    double cycles {};
    double cutShare {};
    /** Largest and smallest number of cuts of a cylinder, over their mean. */
    double spread {};
    /** Each cylinder's cuts, in the order of the engine file. */
    std::vector<double> cuts {};
    std::size_t cyclesSeen {};
};

void run(Case& item) {
    const auto& config = item.config;
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    auto simulator = std::make_unique<enginelab::EngineSimulator>(config, ecu, physics, events, exhaust);
    constexpr auto step = 1.0 / 240.0;
    constexpr auto settleSeconds = 7.0;
    constexpr auto countedSeconds = 10.0;
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    const auto target = config.ignition.revLimitRpm - item.underLimitRpm;
    std::vector<double> fired(config.cylinders.size(), 0.0);
    std::vector<double> lastWork(config.cylinders.size(), 0.0);
    std::vector<std::vector<double>> works(config.cylinders.size());
    auto fullWork = 0.0;
    auto brake = 0.0;
    auto revolutions = 0.0;
    for (int index = 0; index < static_cast<int>((settleSeconds + countedSeconds) / step); ++index) {
        const auto time = index * step;
        const auto rpm = simulator->state().rpm;
        controls.starterEngaged = time < 2.0 && rpm < config.idleRpm * 0.85;
        controls.throttle = time > 3.0 ? 1.0 : 0.0;
        if (item.underLimitRpm > 0.0 && time > 3.0) {
            // Integral and proportional: half of the full torque holds it.
            brake = std::clamp(brake + (rpm - target) * step * 1.0, 0.0, 1'500.0);
            controls.dynamometerTorqueNm = std::clamp(brake + (rpm - target) * 0.8, 0.0, 3'000.0);
        }
        (void)simulator->step(step, controls);
        if (time < settleSeconds) continue;
        revolutions += rpm / 60.0 * step;
        // A cylinder's work changes once a cycle. The firing events are not
        // used: one is published after its spark, when the hard limiter may
        // have opened or shut since.
        for (std::size_t cylinder = 0; cylinder < config.cylinders.size(); ++cylinder) {
            const auto work = simulator->state().cylinderStates[cylinder].indicatedWorkJoulesPerCycle;
            if (work == lastWork[cylinder]) continue;
            lastWork[cylinder] = work;
            works[cylinder].push_back(work);
            fullWork = std::max(fullWork, work);
        }
    }
    for (std::size_t cylinder = 0; cylinder < works.size(); ++cylinder)
        fired[cylinder] = static_cast<double>(std::count_if(works[cylinder].begin(), works[cylinder].end(),
            [&](double work) { return work > 0.3 * fullWork; }));
    item.cyclesSeen = works.front().size();
    item.meanRpm = revolutions * 60.0 / countedSeconds;
    item.cycles = revolutions * 360.0 / enginelab::cycleDegreesOf(config.cycle);
    auto total = 0.0;
    auto least = item.cycles;
    auto most = -item.cycles;
    for (const auto count : fired) {
        const auto cut = item.cycles - count;
        total += cut;
        item.cuts.push_back(cut);
        least = std::min(least, cut);
        most = std::max(most, cut);
    }
    const auto mean = total / static_cast<double>(fired.size());
    item.cutShare = mean / item.cycles;
    item.spread = mean > 0.0 ? (most - least) / mean : 0.0;
}
/** A car in a high gear: the engine carries its inertia and a steady load that
 *  half of its torque overcomes. It must settle in the band, not climb to the
 *  hard cut, fall back and begin again (owner 2026-12-23). */
struct Hold final {
    double lowestRpm { 1.0e9 };
    double highestRpm {};
};
Hold holdPullingACar(const enginelab::EngineConfig& config, double loadNm, double inertiaKgM2) {
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    auto simulator = std::make_unique<enginelab::EngineSimulator>(config, ecu, physics, events, exhaust);
    constexpr auto step = 1.0 / 240.0;
    enginelab::EngineControls controls;
    controls.ignitionEnabled = true;
    Hold hold;
    auto loaded = false;
    auto loadedAt = 0.0;
    for (int index = 0; index < static_cast<int>(20.0 / step); ++index) {
        const auto time = index * step;
        const auto rpm = simulator->state().rpm;
        controls.starterEngaged = time < 2.0 && rpm < config.idleRpm * 0.85;
        controls.throttle = time > 3.0 ? 1.0 : 0.0;
        if (!loaded && time > 3.0 && rpm > config.ignition.revLimitRpm - 500.0) {
            loaded = true;
            loadedAt = time;
        }
        if (loaded) {
            controls.dynamometerTorqueNm = loadNm;
            controls.externalRotatingInertiaKgM2 = inertiaKgM2;
        }
        (void)simulator->step(step, controls);
        if (loaded && time > loadedAt + 7.0) {
            hold.lowestRpm = std::min(hold.lowestRpm, rpm);
            hold.highestRpm = std::max(hold.highestRpm, rpm);
        }
    }
    return hold;
}
} // namespace

int main(int argc, char** argv) {
    // --all [part of a name]: measure, judge nothing.
    const auto all = argc > 1 && std::string(argv[1]) == "--all";
    const auto only = argc > 2 ? std::string(argv[2]) : std::string {};
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    std::vector<Case> cases;
    const auto add = [&](enginelab::EngineConfig config, double under) { cases.push_back({ std::move(config), under }); };
    for (const auto& entry : catalog.entries) {
        const auto& name = entry.config.name;
        if (entry.config.fuel == enginelab::FuelType::diesel) continue;
        const auto tested = name.find("CP2 MT-07") != std::string::npos || name.find("K20A") != std::string::npos
            || name.find("Audi I5") != std::string::npos || name.find("Flat-6") != std::string::npos || name.find("LS3") != std::string::npos;
        if (!all && !tested) continue;
        if (!only.empty() && name.find(only) == std::string::npos) continue;
        const auto scale = std::min(1.0, entry.config.ignition.revLimitRpm / 2'450.0);
        add(entry.config, 0.0);
        if (!all) continue;
        add(entry.config, 110.0 * scale);
        // The cycle of a four-stroke at 7,200 rpm lasts the clock's period.
        if (name.find("K20A") != std::string::npos || name.find("LS3") != std::string::npos) {
            auto locked = entry.config;
            locked.ignition.revLimitRpm = 7'310.0;
            locked.name += " limited at 7,310";
            add(std::move(locked), 110.0);
        }
    }
    std::atomic<std::size_t> next { 0 };
    std::vector<std::jthread> workers;
    for (unsigned worker = 0; worker < std::clamp(std::thread::hardware_concurrency() / 2U, 1U, 6U); ++worker)
        workers.emplace_back([&] {
            for (auto index = next++; index < cases.size(); index = next++) run(cases[index]);
        });
    workers.clear();
    auto good = true;
    std::cout << "engine,held_under_limit_rpm,cylinders,mean_rpm,cycles,cut_share,spread\n";
    for (const auto& item : cases) {
        std::cout << item.config.name << ',' << item.underLimitRpm << ',' << item.config.cylinders.size() << ','
                  << item.meanRpm << ',' << item.cycles << ',' << item.cutShare << ',' << item.spread;
        if (all) for (const auto cut : item.cuts) std::cout << ' ' << std::lround(cut);
        if (all) std::cout << " of " << std::lround(item.cycles) << " seen " << item.cyclesSeen;
        std::cout << '\n';
        if (all) continue;
        if (item.cutShare < 0.5 || item.cutShare > 0.95) {
            std::cerr << "FAIL: " << item.config.name << " does not sit on its limiter\n";
            good = false;
        }
        if (item.spread > 0.05) {
            std::cerr << "FAIL: " << item.config.name << " cuts some cylinders more than others\n";
            good = false;
        }
    }
    if (!all)
        for (const auto& entry : catalog.entries) {
            if (entry.config.name.find("LS3") == std::string::npos) continue;
            const auto limit = entry.config.ignition.revLimitRpm;
            const auto hold = holdPullingACar(entry.config, 120.0, 3.0);
            std::cout << entry.config.name << " pulling a car, limit " << limit << ": " << hold.lowestRpm << " to "
                      << hold.highestRpm << " rpm\n";
            if (hold.lowestRpm < limit - 220.0 || hold.highestRpm >= limit || hold.highestRpm - hold.lowestRpm > 60.0) {
                std::cerr << "FAIL: " << entry.config.name << " does not hold still on its limiter under load\n";
                good = false;
            }
        }
    if (good) std::cout << "Limiter cut: PASS\n";
    return good || all ? 0 : 1;
}
