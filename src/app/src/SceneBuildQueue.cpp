#include <enginelab/app/SceneBuildQueue.hpp>

#include <chrono>
#include <exception>
#include <utility>

namespace enginelab::ui {

SceneBuildQueue::SceneBuildQueue(Build build) : build_(std::move(build)) {}

SceneBuildQueue::Scene SceneBuildQueue::buildScene(const EngineConfig& config) {
    try {
        return std::make_shared<const render::EngineModel3D>(config);
    } catch (const std::exception&) {
        return nullptr;
    }
}

void SceneBuildQueue::request(EngineConfig config) {
    ++generation_;
    pending_ = true;
    if (running_.valid()) {
        // The running build ends on an older engine: this one waits behind it.
        queued_ = std::move(config);
        return;
    }
    start(std::move(config));
}

void SceneBuildQueue::start(EngineConfig config) {
    running_ = std::async(std::launch::async,
                          [build = build_, config = std::move(config), generation = generation_]() mutable {
                              Running done { { nullptr, std::move(config) }, generation };
                              try {
                                  done.built.scene = build(done.built.config);
                              } catch (const std::exception&) {
                                  done.built.scene.reset();
                              }
                              return done;
                          });
}

std::optional<SceneBuildQueue::Built> SceneBuildQueue::take() {
    if (!running_.valid() || running_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return std::nullopt;
    auto done = running_.get();
    if (queued_) {
        start(std::move(*queued_));
        queued_.reset();
        return std::nullopt;
    }
    if (done.generation != generation_) return std::nullopt;
    pending_ = false;
    return std::move(done.built);
}

} // namespace enginelab::ui
