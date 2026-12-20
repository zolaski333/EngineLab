// "Why this sound" (Listen > Why this sound): the numbers the panel derives
// from an engine's geometry, checked by hand on catalogue engines whose
// geometry is known -- the LS3's cross-plane crank against the same block
// retimed flat-plane, the 45-degree V-twin, the 270-degree parallel twin --
// and the estimate formulas against their textbook values.

#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/diagnostics/SoundExplanation.hpp>
#include <enginelab/foundation/CrankTiming.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void requireNear(double value, double expected, double tolerance, std::string_view message) {
    if (!(std::abs(value - expected) <= tolerance)) {
        std::cerr << "FAIL: " << message << ": " << value << ", expected " << expected << '\n';
        std::exit(1);
    }
}

[[nodiscard]] const enginelab::EngineConfig& engineNamed(const enginelab::EngineCatalogLoadResult& catalog,
                                                         std::string_view part) {
    const auto found = std::find_if(catalog.entries.begin(), catalog.entries.end(),
        [part](const auto& entry) { return entry.config.name.find(part) != std::string::npos; });
    require(found != catalog.entries.end(), "the catalogue has " + std::string(part));
    return found->config;
}

/** The intervals as a set of rotations: the train starts where the
 *  earliest pulse in the cycle is, which the test does not depend on. */
[[nodiscard]] bool sameCycle(std::vector<double> intervals, const std::vector<double>& expected) {
    if (intervals.size() != expected.size()) return false;
    for (std::size_t shift = 0; shift < intervals.size(); ++shift) {
        auto matches = true;
        for (std::size_t index = 0; index < intervals.size() && matches; ++index)
            matches = std::abs(intervals[(index + shift) % intervals.size()] - expected[index]) < 1.0e-6;
        if (matches) return true;
    }
    return false;
}

[[nodiscard]] std::string allText(const std::vector<enginelab::SoundExplanationSection>& sections) {
    std::string text;
    for (const auto& section : sections)
        for (const auto& line : section.lines) text += line.text + '\n';
    return text;
}

void checkFormulas() {
    using namespace enginelab;
    requireNear(quarterWaveHz(0.5, 600.0), 300.0, 1.0e-9, "c / 4L");
    requireNear(halfWaveHz(0.5, 600.0), 600.0, 1.0e-9, "c / 2L");
    requireNear(airSpeedOfSoundMps(20.0), 343.2, 0.2, "air at 20 C");
    // Davis et al. (NACA 1192, 1954): a simple chamber of area ratio 4
    // stops at most 6.5 dB; ratio 1 is a plain pipe.
    requireNear(expansionChamberPeakLossDb(4.0), 6.55, 0.01, "an area ratio of 4");
    requireNear(expansionChamberPeakLossDb(1.0), 0.0, 1.0e-12, "no chamber");
    // A V8 four-stroke at 3,000 rpm: 25 cycles a second, 200 firings, order 4.
    requireNear(cycleFrequencyHz(720.0, 3'000.0), 25.0, 1.0e-9, "a four-stroke's cycle");
    requireNear(pulseFrequencyHz(8, 720.0, 3'000.0), 200.0, 1.0e-9, "eight pulses a cycle");
    requireNear(engineOrder(200.0, 3'000.0), 4.0, 1.0e-9, "order 4");
    // A rotary's face cycle is 1,080 deg of the eccentric shaft: a 2-rotor
    // (6 faces) fires twice a turn.
    requireNear(pulseFrequencyHz(6, 1'080.0, 6'000.0), 200.0, 1.0e-9, "a 2-rotor fires twice a turn");
}

void checkCrossPlaneV8(const enginelab::EngineConfig& ls3) {
    using namespace enginelab;
    const auto geometry = analyseSoundGeometry(ls3);
    require(geometry.cylinderCount == 8 && geometry.cycleDegrees == 720.0, "the LS3 is a four-stroke V8");
    require(geometry.crank.even() && sameCycle(geometry.crank.intervalsDegrees, std::vector<double>(8, 90.0)),
            "the LS3's crank fires every 90 deg");
    require(geometry.exhaustPaths.size() == 1, "the LS3 has one exhaust graph");
    const auto& path = geometry.exhaustPaths.front();
    require(path.collectors.size() == 2, "a collector on each bank");
    for (const auto& collector : path.collectors) {
        require(collector.pulses.cylinderIds.size() == 4, "four cylinders a bank");
        // Firing order 1-8-7-2-6-5-4-3 every 90 deg puts 1, 7, 5, 3 at 0,
        // 180, 450, 630 and 8, 2, 6, 4 at 90, 270, 360, 540: each bank's
        // collector hears 180-270-180-90, the cross-plane's burble.
        require(sameCycle(collector.pulses.intervalsDegrees, { 180.0, 270.0, 180.0, 90.0 }),
                "a cross-plane bank's pulses are 180-270-180-90 deg apart");
        require(!collector.pulses.even() && collector.pulses.repeatsPerCycle == 1,
                "a cross-plane bank's pattern repeats once a cycle");
        requireNear(collector.pulses.unevennessDegrees, 180.0, 1.0e-9, "270 less 90");
        requireNear(patternFrequencyHz(collector.pulses, geometry.cycleDegrees, 3'000.0), 25.0, 1.0e-9,
                    "the burble is at the cycle frequency (order 0.5)");
    }
    const auto odd = std::find_if(path.collectors.begin(), path.collectors.end(),
        [](const SoundCollector& collector) { return collector.componentId == 201; });
    require(odd != path.collectors.end(), "collector 201 is named by its component id");
    auto ids = odd->pulses.cylinderIds;
    std::sort(ids.begin(), ids.end());
    require(ids == std::vector<std::uint32_t> { 1, 3, 5, 7 }, "collector 201 joins the odd bank");
    // The authored lengths: 690 mm primaries, then 620 + 140 + 1,070 + 400
    // + 80 mm to the outlet's end.
    require(path.primaryLengthsM.size() == 1, "one primary length");
    requireNear(path.primaryLengthsM.front(), 0.690, 1.0e-9, "the primaries are 690 mm");
    requireNear(path.longestRouteM, 3.000, 1.0e-9, "port to outlet end is 3.0 m");
    requireNear(path.shortestRouteM, 3.000, 1.0e-9, "every route is 3.0 m");
    require(path.outletCount == 2 && path.mufflers.size() == 2, "two boxes, two outlets");
    require(path.mufflers.front().packed, "the LS3's boxes are packed");
    require(path.crossoverCouplings.size() == 1 && std::abs(path.crossoverCouplings.front() - 0.30) < 1.0e-12,
            "the X-pipe's coupling is the authored 0.30");
    require(geometry.intakePaths.size() == 1, "one intake");
    requireNear(geometry.intakePaths.front().runnerLengthM, 0.280, 1.0e-9, "280 mm runners");
    requireNear(geometry.intakePaths.front().airboxVolumeLitres, 7.0, 1.0e-9, "a 7 L airbox");

    // The text at a running point says what the numbers say, and marks every
    // acoustic estimate.
    auto state = std::make_unique<EngineState>();
    state->runningState = RunningState::running;
    state->rpm = 3'000.0;
    state->exhaustTemperatureC = 700.0;
    state->throttle = 0.5;
    const auto sections = explainSound(geometry, *state);
    const auto text = allText(sections);
    require(text.find("180-270-180-90 deg") != std::string::npos || text.find("270-180-90-180 deg") != std::string::npos
                || text.find("180-90-180-270 deg") != std::string::npos
                || text.find("90-180-270-180 deg") != std::string::npos,
            "the panel prints a bank's intervals");
    require(text.find("200 Hz (order 4.0)") != std::string::npos, "the crank's 200 Hz at 3,000 rpm");
    require(text.find("pattern 25.0 Hz (order 0.50)") != std::string::npos, "the bank's 25 Hz pattern");
    for (const auto& section : sections)
        for (const auto& line : section.lines) {
            require(!line.text.empty(), "no empty line");
            const auto acoustic = line.text.find("quarter-wave") != std::string::npos
                || line.text.find("dB") != std::string::npos;
            require(!acoustic || line.estimate, "an acoustic frequency is marked an estimate: " + line.text);
            require(!line.estimate || line.text.find("estimate") != std::string::npos,
                    "an estimate says so in words: " + line.text);
        }
    const auto stopped = allText(explainSound(geometry, EngineState {}));
    require(stopped.find("stopped") != std::string::npos && stopped.find("(order") == std::string::npos && stopped.find("orders") == std::string::npos,
            "a stopped engine gives its geometry and no speed-dependent figure");
}

void checkFlatPlaneV8(const enginelab::EngineConfig& ls3) {
    using namespace enginelab;
    // The same block on a flat-plane crank: each bank fires every 180 deg,
    // the banks alternating, so the crank still fires every 90 deg.
    auto flat = ls3;
    std::vector<double> tdc(flat.cylinders.size(), 0.0);
    for (std::size_t index = 0; index < flat.cylinders.size(); ++index) {
        const auto id = flat.cylinders[index].id;
        const auto rank = static_cast<double>((id - 1U) / 2U);
        tdc[index] = id % 2U == 1U ? 180.0 * rank : 90.0 + 180.0 * rank;
    }
    require(retimeCrank(flat, tdc).empty(), "the LS3 retimes to a flat-plane crank");
    const auto geometry = analyseSoundGeometry(flat);
    require(geometry.crank.even() && sameCycle(geometry.crank.intervalsDegrees, std::vector<double>(8, 90.0)),
            "a flat-plane V8 still fires every 90 deg");
    const auto& path = geometry.exhaustPaths.front();
    require(path.collectors.size() == 2, "still a collector on each bank");
    for (const auto& collector : path.collectors) {
        require(collector.pulses.even() && collector.pulses.repeatsPerCycle == 4,
                "a flat-plane bank's collector hears four even pulses");
        require(sameCycle(collector.pulses.intervalsDegrees, std::vector<double>(4, 180.0)), "180 deg apart");
        requireNear(patternFrequencyHz(collector.pulses, geometry.cycleDegrees, 3'000.0), 100.0, 1.0e-9,
                    "a flat-plane bank's pattern is its 100 Hz pulse rate");
    }
}

void checkVTwin(const enginelab::EngineConfig& twin) {
    using namespace enginelab;
    const auto geometry = analyseSoundGeometry(twin);
    // 45 deg between the bores on one pin: 315 then 405 deg (TDCs 382.5
    // and 697.5 in the file).
    require(sameCycle(geometry.crank.intervalsDegrees, { 315.0, 405.0 }), "a 45-degree twin fires 315-405");
    require(!geometry.crank.even() && geometry.crank.repeatsPerCycle == 1, "and repeats once a cycle");
    require(geometry.exhaustPaths.size() == 2, "a pipe per cylinder");
    for (const auto& path : geometry.exhaustPaths) {
        require(path.cylinderIds.size() == 1 && path.collectors.empty(), "no collector on a pipe of its own");
        require(path.primaryLengthsM.empty() && path.longestRouteM > 0.0, "a route but no primary to a collector");
    }
    auto state = std::make_unique<EngineState>();
    state->runningState = RunningState::idling;
    state->rpm = 1'000.0;
    state->exhaustTemperatureC = 450.0;
    const auto text = allText(explainSound(geometry, *state));
    require(text.find("No collector") != std::string::npos, "the panel says the pipes stay apart");
    require(text.find("pattern 8.3 Hz (order 0.50)") != std::string::npos, "the twin's pattern at 1,000 rpm");
}

void checkParallelTwin(const enginelab::EngineConfig& cp2) {
    using namespace enginelab;
    const auto geometry = analyseSoundGeometry(cp2);
    require(sameCycle(geometry.crank.intervalsDegrees, { 270.0, 450.0 }), "a 270-degree twin fires 270-450");
    require(geometry.exhaustPaths.size() == 1 && geometry.exhaustPaths.front().collectors.size() == 1,
            "its 2-into-1 has one collector");
    const auto& collector = geometry.exhaustPaths.front().collectors.front();
    require(collector.componentId == 200, "the 2-into-1 the plain fields become is component 200");
    require(sameCycle(collector.pulses.intervalsDegrees, { 270.0, 450.0 }), "the collector hears 270-450");
    require(geometry.exhaustPaths.front().primaryLengthsM.size() == 1, "one primary length");
}

void checkRotaryAndRadial(const enginelab::EngineConfig& rotary, const enginelab::EngineConfig& radial) {
    using namespace enginelab;
    // A 2-rotor's six faces, 1,080 deg of eccentric shaft each: a pulse every
    // 180 deg. A five-cylinder radial four-stroke: every 144 deg.
    const auto faces = analyseSoundGeometry(rotary);
    require(faces.crank.even() && sameCycle(faces.crank.intervalsDegrees, std::vector<double>(6, 180.0)),
            "a 2-rotor fires every 180 deg of its shaft");
    const auto star = analyseSoundGeometry(radial);
    require(star.crank.even() && sameCycle(star.crank.intervalsDegrees, std::vector<double>(5, 144.0)),
            "a 5-cylinder radial fires every 144 deg");
}

void checkWholeCatalogue(const enginelab::EngineCatalogLoadResult& catalog) {
    using namespace enginelab;
    auto slowestUs = 0.0;
    std::string slowest;
    auto state = std::make_unique<EngineState>();
    state->runningState = RunningState::running;
    state->rpm = 4'000.0;
    state->exhaustTemperatureC = 750.0;
    for (const auto& entry : catalog.entries) {
        const auto start = std::chrono::steady_clock::now();
        const auto geometry = analyseSoundGeometry(entry.config);
        const auto sections = explainSound(geometry, *state);
        const auto us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
        if (us > slowestUs) { slowestUs = us; slowest = entry.config.name; }
        auto intervals = 0.0;
        for (const auto interval : geometry.crank.intervalsDegrees) intervals += interval;
        requireNear(intervals, geometry.cycleDegrees, 1.0e-6, entry.config.name + ": the intervals make a cycle");
        std::size_t routed = 0;
        for (const auto& path : geometry.exhaustPaths) routed += path.cylinderIds.size();
        require(routed == entry.config.cylinders.size(), entry.config.name + ": every cylinder has its path");
        require(sections.size() >= 4, entry.config.name + ": firing, exhaust, intake and now");
    }
    std::cout << "Slowest explanation: " << slowestUs << " us (" << slowest << ")\n";
}

} // namespace

int main(int argc, char** argv) {
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(!catalog.entries.empty(), "catalogue loads");
    // --print <engine>: the panel's text at 3,000 rpm and 700 C, to read.
    if (argc > 2 && std::string_view(argv[1]) == "--print") {
        auto state = std::make_unique<enginelab::EngineState>();
        state->runningState = enginelab::RunningState::running;
        state->rpm = 3'000.0;
        state->exhaustTemperatureC = 700.0;
        for (const auto& section : enginelab::explainSound(
                 enginelab::analyseSoundGeometry(engineNamed(catalog, argv[2])), *state)) {
            std::cout << "== " << section.title << '\n';
            for (const auto& line : section.lines) std::cout << (line.estimate ? "[est] " : "") << line.text << '\n';
        }
        return 0;
    }
    checkFormulas();
    checkCrossPlaneV8(engineNamed(catalog, "LS3"));
    checkFlatPlaneV8(engineNamed(catalog, "LS3"));
    checkVTwin(engineNamed(catalog, "Big Twin"));
    checkParallelTwin(engineNamed(catalog, "CP2 MT-07"));
    checkRotaryAndRadial(engineNamed(catalog, "13B"), engineNamed(catalog, "Radial"));
    checkWholeCatalogue(catalog);
    std::cout << "Sound explanation: formulas, cross- and flat-plane V8, V-twin, 270 twin, rotary, radial, catalogue PASS\n";
    return 0;
}
