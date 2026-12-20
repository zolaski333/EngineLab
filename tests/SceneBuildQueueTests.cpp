// The engine view's 3-D scenes are built off the thread that asks for them
// (S12 2026-12-06: loading an engine froze the window 2.3 s on an X16, 12.6 s
// on a V16 two-stroke, while its scene was built on the message thread).

#include <enginelab/app/SceneBuildQueue.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using enginelab::EngineConfig;
using enginelab::ui::SceneBuildQueue;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

/** A build held until released, recording the thread it ran on. */
struct HeldBuild final {
    std::promise<void> release;
    std::shared_future<void> released { release.get_future().share() };
    std::atomic<int> started { 0 };
    std::atomic<bool> onCaller { false };
    std::vector<std::string> built;
    std::thread::id caller { std::this_thread::get_id() };

    SceneBuildQueue::Build function() {
        return [this](const EngineConfig& config) -> SceneBuildQueue::Scene {
            ++started;
            // Held on the caller's thread, it would never be released: built
            // there, it fails the check instead of hanging the test.
            if (std::this_thread::get_id() == caller) onCaller = true;
            else released.wait();
            built.push_back(config.name);
            return nullptr;
        };
    }
};

std::optional<SceneBuildQueue::Built> waitTake(SceneBuildQueue& queue) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto built = queue.take()) return built;
        if (!queue.pending()) return std::nullopt;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(false, "a scene asked for is built within 60 s");
    return std::nullopt;
}

EngineConfig named(const char* name) {
    EngineConfig config;
    config.name = name;
    return config;
}

/** request() returns while the build is still held: it is not built on the
 *  caller's thread, and nothing is taken before it ends. */
void checkOffThread() {
    HeldBuild held;
    SceneBuildQueue queue(held.function());
    queue.request(named("A"));
    require(queue.pending(), "a scene asked for is pending");
    require(!queue.take().has_value(), "nothing is taken while the build runs");
    held.release.set_value();
    const auto built = waitTake(queue);
    require(built.has_value() && built->config.name == "A", "the scene asked for is taken once built");
    require(!held.onCaller, "the scene is not built on the thread that asked for it");
    require(!queue.pending(), "nothing is pending once taken");
}

/** Engines asked for while one builds: the last one only is built next, and
 *  the overtaken build is never shown. */
void checkLatestWins() {
    HeldBuild held;
    SceneBuildQueue queue(held.function());
    queue.request(named("A"));
    queue.request(named("B"));
    queue.request(named("C"));
    held.release.set_value();
    const auto built = waitTake(queue);
    require(built.has_value() && built->config.name == "C", "the last engine asked for is the one shown");
    require(held.built == std::vector<std::string>({ "A", "C" }), "the build waiting behind is replaced, not run");
}

/** The real model, on a catalogue engine: built and taken. */
void checkRealModel() {
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(catalog.errors.empty() && !catalog.entries.empty(), "the catalogue loads");
    SceneBuildQueue queue;
    queue.request(catalog.entries.front().config);
    const auto built = waitTake(queue);
    require(built.has_value() && built->scene != nullptr && !built->scene->parts().empty(),
            "a catalogue engine's scene is built on the worker");
}

} // namespace

int main() {
    checkOffThread();
    checkLatestWins();
    checkRealModel();
    std::cout << "SceneBuildQueue: OK\n";
    return 0;
}
