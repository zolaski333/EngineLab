#pragma once

#include <enginelab/calibration/CalibrationStore.hpp>
#include <enginelab/foundation/EngineTypes.hpp>

#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace enginelab {

/**
 * The edits of a session that are not saved, copied to a file now and then:
 * a crash or a power cut costs the last seconds, not the whole session
 * (audit FIC-01). The program removes the file when it quits normally, so one
 * found at start-up is what a session that ended badly left.
 */
struct SessionEditCopy final {
    /** The engine of the menu the edits are on (its own name without one). */
    std::string name;
    EngineConfig config;
    /** None: the tables the configuration implies. */
    std::shared_ptr<const calibration::CalibrationSnapshot> calibration;
    bool running { false };
};

struct RecoveredEdit final {
    std::string name;
    EngineConfig config;
    std::optional<calibration::CalibrationDraft> calibration;
    bool running { false };
};

struct SessionRecoveryRead final {
    std::vector<RecoveredEdit> edits;
    /** Why the file, or one engine of it, could not be read. */
    std::vector<std::string> errors;
};

[[nodiscard]] std::string encodeSessionRecovery(const std::vector<SessionEditCopy>& edits);
/** Never throws on a damaged file: what cannot be read is an error line. */
[[nodiscard]] SessionRecoveryRead readSessionRecovery(const std::filesystem::path& file);

/** Encodes and writes the copies on a thread of its own: the caller only
    hands them over. */
class SessionRecoveryWriter final {
public:
    explicit SessionRecoveryWriter(std::filesystem::path file);
    /** Ends the thread; the file stays as it is. */
    ~SessionRecoveryWriter();
    SessionRecoveryWriter(const SessionRecoveryWriter&) = delete;
    SessionRecoveryWriter& operator=(const SessionRecoveryWriter&) = delete;

    /** Replaces the file by these edits, or removes it when there are none;
        then removes `replaced`, older files these edits stand for. A copy
        equal to the last one is not written again. */
    void submit(std::vector<SessionEditCopy> edits, std::vector<std::filesystem::path> replaced = {});
    /** Waits until everything submitted is on disk. */
    void flush();
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }

private:
    void run();

    const std::filesystem::path file_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<std::vector<SessionEditCopy>> pending_;
    std::vector<std::filesystem::path> replaced_;
    bool busy_ { false };
    bool stopping_ { false };
    std::thread thread_;
};

} // namespace enginelab
