#include <enginelab/catalog/SessionRecovery.hpp>

#include <enginelab/catalog/SavedEngines.hpp>
#include <enginelab/foundation/PathText.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace enginelab {
namespace {
using Json = nlohmann::json;
constexpr int schemaVersion = 1;
/** Far above a session's engines (a large one is ~0.5 MB). */
constexpr std::uintmax_t maximumRecoveryBytes = 64U * 1024U * 1024U;
} // namespace

std::string encodeSessionRecovery(const std::vector<SessionEditCopy>& edits) {
    auto engines = Json::array();
    for (const auto& edit : edits)
        // Each engine is a whole engine file of its own, as text: one that
        // does not read leaves the others readable.
        engines.push_back({ { "name", edit.name }, { "running", edit.running },
                            { "engine", encodeEngineFile(edit.config, edit.calibration.get(),
                                                         EngineFileFormat::json) } });
    return Json { { "session_recovery", schemaVersion }, { "engines", std::move(engines) } }.dump();
}

SessionRecoveryRead readSessionRecovery(const std::filesystem::path& file) {
    SessionRecoveryRead result;
    const auto name = pathText(file.filename());
    try {
        std::error_code error;
        const auto size = std::filesystem::file_size(file, error);
        std::ifstream in(file, std::ios::binary);
        if (error || !in || size > maximumRecoveryBytes) {
            result.errors.push_back(name + ": cannot be read");
            return result;
        }
        const std::string text { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
        const auto document = Json::parse(text, nullptr, false);
        if (!document.is_object() || !document.contains("engines") || !document.at("engines").is_array()
            || document.value("session_recovery", 0) != schemaVersion) {
            result.errors.push_back(name + ": incomplete or damaged");
            return result;
        }
        for (const auto& item : document.at("engines")) {
            RecoveredEdit edit;
            edit.name = item.at("name").get<std::string>();
            edit.running = item.at("running").get<bool>();
            auto read = decodeEngineFile(item.at("engine").get_ref<const std::string&>(),
                                         EngineFileFormat::json, pathFromUtf8(edit.name));
            if (!read.engine) {
                result.errors.push_back(std::move(read.error));
                continue;
            }
            edit.config = std::move(read.engine->config);
            edit.calibration = std::move(read.engine->calibration);
            result.edits.push_back(std::move(edit));
        }
    } catch (const std::exception& error) {
        result.errors.push_back(name + ": " + error.what());
    }
    return result;
}

SessionRecoveryWriter::SessionRecoveryWriter(std::filesystem::path file)
    : file_(std::move(file)), thread_([this] { run(); }) {}

SessionRecoveryWriter::~SessionRecoveryWriter() {
    {
        const std::scoped_lock lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void SessionRecoveryWriter::submit(std::vector<SessionEditCopy> edits, std::vector<std::filesystem::path> replaced) {
    {
        const std::scoped_lock lock(mutex_);
        pending_ = std::move(edits);
        replaced_.insert(replaced_.end(), std::make_move_iterator(replaced.begin()),
                         std::make_move_iterator(replaced.end()));
    }
    changed_.notify_all();
}

void SessionRecoveryWriter::flush() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return !pending_ && !busy_; });
}

void SessionRecoveryWriter::run() {
    std::string written;
    std::unique_lock lock(mutex_);
    for (;;) {
        changed_.wait(lock, [this] { return stopping_ || pending_; });
        if (!pending_) return;
        const auto edits = std::move(*pending_);
        pending_.reset();
        const auto replaced = std::exchange(replaced_, {});
        busy_ = true;
        lock.unlock();
        auto done = false;
        try {
            std::error_code error;
            if (edits.empty()) {
                std::filesystem::remove(file_, error);
                done = !error;
                written.clear();
            } else if (auto text = encodeSessionRecovery(edits); text == written) {
                done = true;
            } else {
                std::filesystem::create_directories(file_.parent_path(), error);
                done = !writeFileReplacing(file_, text);
                if (done) written = std::move(text);
            }
            // An older session's file goes only once its edits are in this one.
            for (const auto& old : replaced)
                if (done && old != file_) std::filesystem::remove(old, error);
        } catch (const std::exception&) {
            // The copy before this one is still whole; the next one tries again.
            done = false;
        }
        lock.lock();
        if (!done) replaced_.insert(replaced_.end(), replaced.begin(), replaced.end());
        busy_ = false;
        changed_.notify_all();
    }
}

} // namespace enginelab
