#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <string>
#include <vector>

namespace enginelab {

/**
 * Reading back a CSV written by DataLogger (or any CSV of its shape: a header
 * naming the columns, the first one the time in seconds, one row per sample),
 * for the app's datalog viewer. Read-only: nothing here writes a file or
 * touches a running engine.
 *
 * A column whose first good row holds a number is numeric; any other (the
 * logger's `limits`) is text, kept per row as an index into its own table of
 * distinct values. A row that cannot be read -- the wrong count of fields, a
 * field that is not a number in a numeric column, a time that is not finite
 * or goes back -- is skipped and reported, so a log cut short by a crash or
 * edited by hand still opens. Times never decrease in what is kept, so a time
 * is found by bisection.
 *
 * Large logs: every numeric channel carries a min/max pyramid built at load
 * (off the message thread), and `dataLogEnvelope` reads a few buckets a
 * level per pixel column, so a ten-hour log draws as fast as a minute's.
 */

/** The fan-out of the pyramid: level k (k >= 1) holds buckets of 4^k rows. */
inline constexpr std::size_t dataLogPyramidFanOut = 4;

struct DataLogRange final {
    float minimum {};
    float maximum {};
};

struct DataLogChannel final {
    std::string name;
    /** The unit read from the name's suffix ("_kpa" -> "kPa"), or "". */
    std::string unit;
    std::vector<float> values;
    /** The smallest and largest finite value (both 0 when there is none). */
    double minimum {};
    double maximum {};
    /** levels[k - 1] holds the min/max of each bucket of 4^k rows. */
    std::vector<std::vector<DataLogRange>> levels;
};

struct DataLogTextChannel final {
    std::string name;
    /** The distinct values, in order of first appearance. */
    std::vector<std::string> table;
    /** Per row, its value's index in `table`. */
    std::vector<std::uint32_t> rows;
};

struct DataLogIssue final {
    /** 1-based line number in the file. */
    std::size_t line {};
    std::string reason;
};

struct DataLog final {
    std::string timeName;
    std::vector<double> time;
    std::vector<DataLogChannel> channels;
    std::vector<DataLogTextChannel> textChannels;
    /** The first `maximumReportedIssues` rows skipped, and why. */
    std::vector<DataLogIssue> issues;
    std::size_t skippedRows {};
    /** Empty when the log opened; otherwise why it did not (no rows kept is
        not an error: the log is then empty). */
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
    [[nodiscard]] std::size_t rows() const noexcept { return time.size(); }
    [[nodiscard]] double startSeconds() const noexcept { return time.empty() ? 0.0 : time.front(); }
    [[nodiscard]] double endSeconds() const noexcept { return time.empty() ? 0.0 : time.back(); }
};

inline constexpr std::size_t maximumReportedIssues = 100;

/** The unit a DataLogger column name says by its suffix, or "". */
[[nodiscard]] std::string dataLogUnit(const std::string& columnName);

/** Reads a log. `cancel`, when given and set, stops the read: the result's
    error is then "cancelled". */
[[nodiscard]] DataLog parseDataLog(std::istream& input, const std::atomic<bool>* cancel = nullptr);
/** The same, from a file opened for reading only. */
[[nodiscard]] DataLog readDataLogFile(const std::filesystem::path& file, const std::atomic<bool>* cancel = nullptr);

/** The first row at or after `seconds` (rows() when none). */
[[nodiscard]] std::size_t dataLogRowAtOrAfter(const DataLog& log, double seconds);
/** The row nearest `seconds` (0 for an empty log). */
[[nodiscard]] std::size_t dataLogNearestRow(const DataLog& log, double seconds);

/** One pixel column of a plotted channel: what lies under it. */
struct DataLogColumn final {
    bool empty { true };
    float minimum {};
    float maximum {};
};

/** The min/max of `channel` in each of `columns` equal slices of
    [`startSeconds`, `endSeconds`). `readCount`, when given, receives how
    many rows and buckets were read: with the pyramid it is at most
    columns x (6 x levels + 4), whatever the window's length in rows. */
[[nodiscard]] std::vector<DataLogColumn> dataLogEnvelope(const DataLog& log, std::size_t channel,
                                                         double startSeconds, double endSeconds,
                                                         int columns, std::size_t* readCount = nullptr);

/** The time window a viewer shows. Every change keeps it inside the log and
    no narrower than `minimumSpan`. */
struct DataLogWindow final {
    double start {};
    double end {};

    [[nodiscard]] double span() const noexcept { return end - start; }
};

/** The narrowest window: ten rows' spacing on average, at least 1 ms. */
[[nodiscard]] double dataLogMinimumSpan(const DataLog& log);
/** The whole log. */
[[nodiscard]] DataLogWindow dataLogFit(const DataLog& log);
/** `window` scaled by `factor` (< 1 zooms in) about `anchorSeconds`, which
    stays where it is on screen, then kept inside the log. */
[[nodiscard]] DataLogWindow dataLogZoom(const DataLog& log, DataLogWindow window, double anchorSeconds,
                                        double factor);
/** `window` moved by `deltaSeconds`, stopped at the log's ends. */
[[nodiscard]] DataLogWindow dataLogPan(const DataLog& log, DataLogWindow window, double deltaSeconds);

} // namespace enginelab
