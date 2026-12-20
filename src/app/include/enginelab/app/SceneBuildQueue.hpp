#pragma once

#include <enginelab/foundation/EngineTypes.hpp>
#include <enginelab/render/EngineModel3D.hpp>

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>

namespace enginelab::ui {

/**
 * Builds the engine view's 3-D scenes on a worker, never on the thread that
 * asks: an engine's scene took up to 12.6 s (a V16 two-stroke, 2.3 s an X16,
 * 0.1-0.7 s a catalogue engine), and built on the message thread it froze
 * the whole window on every engine loaded (S12, 2026-12-06).
 *
 * At most one build runs. An engine asked for while one runs waits behind
 * it, replacing any other waiting; a build overtaken by a later request is
 * dropped when it ends. A std::future from std::async waits for its work
 * when destroyed, so the destructor waits for a running build.
 */
class SceneBuildQueue final {
public:
    using Scene = std::shared_ptr<const render::EngineModel3D>;
    using Build = std::function<Scene(const EngineConfig&)>;
    struct Built final {
        /** Null when the engine has no 3-D view (the model refused it). */
        Scene scene;
        EngineConfig config;
    };

    /** `build` runs on the worker; the default is buildScene. */
    explicit SceneBuildQueue(Build build = buildScene);
    SceneBuildQueue(const SceneBuildQueue&) = delete;
    SceneBuildQueue& operator=(const SceneBuildQueue&) = delete;
    ~SceneBuildQueue() = default;

    /** Asks for `config`'s scene; returns at once. */
    void request(EngineConfig config);
    /** The scene last asked for, once it is built; none while it builds. */
    [[nodiscard]] std::optional<Built> take();
    /** Whether a scene asked for has not been taken yet. */
    [[nodiscard]] bool pending() const noexcept { return pending_; }

    /** The model, or null if it refuses the engine. */
    [[nodiscard]] static Scene buildScene(const EngineConfig&);

private:
    struct Running final {
        Built built;
        std::uint64_t generation {};
    };
    void start(EngineConfig);

    Build build_;
    std::future<Running> running_;
    std::optional<EngineConfig> queued_;
    /** Counts every engine asked for. */
    std::uint64_t generation_ { 0 };
    bool pending_ { false };
};

} // namespace enginelab::ui
