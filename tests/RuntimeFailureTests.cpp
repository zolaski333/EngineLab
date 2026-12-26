// The physics thread throws, at rest and during a dyno run: the program goes
// on, the reason is readable, the run is ended and another runtime starts
// (audit LOG-05: an exception there ended the program).
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/runtime/EngineRuntime.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace {
void require(bool condition, const std::string& message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

template <typename Condition>
[[nodiscard]] bool within(double seconds, Condition condition) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < end) {
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return condition();
}
} // namespace

int main() {
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(!catalog.entries.empty(), "the catalogue loads");
    const auto& config = catalog.entries.front().config;
    for (const auto dyno : { false, true }) {
        const auto when = std::string(dyno ? "during a dyno run" : "at rest");
        auto runtime = std::make_unique<enginelab::EngineRuntime>(config);
        runtime->start();
        require(within(10.0, [&] { return runtime->snapshot().simulationTimeSeconds > 0.05; }), "it runs " + when);
        require(!runtime->failure(), "no failure while it runs");
        if (dyno) {
            runtime->startDyno();
            require(within(10.0, [&] { return runtime->dynoRunning(); }), "the dyno starts");
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        runtime->failNextStepForTest();
        require(within(10.0, [&] { return runtime->failure().has_value(); }), "the failure is published " + when);
        require(runtime->failure()->find("asked for by a test") != std::string::npos, "with its reason");
        require(!runtime->dynoRunning(), "no dyno run is left open " + when);
        require(runtime->snapshot().rpm == 0.0, "the engine is at rest " + when);
        const auto stopped = runtime->snapshot().simulationTimeSeconds;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        require(runtime->snapshot().simulationTimeSeconds == stopped, "nothing runs any more " + when);
        runtime->stop();
    }
    auto next = std::make_unique<enginelab::EngineRuntime>(config);
    next->start();
    require(within(10.0, [&] { return next->snapshot().simulationTimeSeconds > 0.05; }), "another runtime starts");
    std::cout << "A failure of the simulation ends the simulation only: PASS\n";
    return 0;
}
