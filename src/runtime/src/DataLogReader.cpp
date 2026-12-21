#include <enginelab/runtime/DataLogReader.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace enginelab {
namespace {

constexpr float emptyMinimum = std::numeric_limits<float>::infinity();
constexpr float emptyMaximum = -std::numeric_limits<float>::infinity();

[[nodiscard]] std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
        text.remove_suffix(1);
    return text;
}

void splitFields(std::string_view line, std::vector<std::string_view>& fields) {
    fields.clear();
    std::size_t begin = 0;
    while (true) {
        const auto comma = line.find(',', begin);
        if (comma == std::string_view::npos) {
            fields.push_back(trimmed(line.substr(begin)));
            return;
        }
        fields.push_back(trimmed(line.substr(begin, comma - begin)));
        begin = comma + 1;
    }
}

/** A whole field read as a number; false for anything else (an empty field
    included). */
[[nodiscard]] bool readNumber(std::string_view field, double& value) {
    if (field.empty()) return false;
    const auto* first = field.data();
    const auto* last = field.data() + field.size();
    if (*first == '+') ++first; // from_chars refuses a leading '+'
    const auto result = std::from_chars(first, last, value);
    return result.ec == std::errc {} && result.ptr == last;
}

[[nodiscard]] bool endsWith(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

void include(DataLogRange& range, float value) {
    if (!std::isfinite(value)) return;
    range.minimum = std::min(range.minimum, value);
    range.maximum = std::max(range.maximum, value);
}

void include(DataLogRange& range, const DataLogRange& other) {
    range.minimum = std::min(range.minimum, other.minimum);
    range.maximum = std::max(range.maximum, other.maximum);
}

void buildPyramid(DataLogChannel& channel) {
    channel.levels.clear();
    const auto& values = channel.values;
    if (values.size() <= dataLogPyramidFanOut) return;
    std::vector<DataLogRange> level((values.size() + dataLogPyramidFanOut - 1) / dataLogPyramidFanOut,
                                    DataLogRange { emptyMinimum, emptyMaximum });
    for (std::size_t row = 0; row < values.size(); ++row) include(level[row / dataLogPyramidFanOut], values[row]);
    channel.levels.push_back(std::move(level));
    while (channel.levels.back().size() > dataLogPyramidFanOut) {
        const auto& below = channel.levels.back();
        std::vector<DataLogRange> above((below.size() + dataLogPyramidFanOut - 1) / dataLogPyramidFanOut,
                                        DataLogRange { emptyMinimum, emptyMaximum });
        for (std::size_t index = 0; index < below.size(); ++index)
            include(above[index / dataLogPyramidFanOut], below[index]);
        channel.levels.push_back(std::move(above));
    }
}

/** The min/max of rows [first, last) of `channel`, exact, reading at most
    2 x (fan-out - 1) items a level plus the top level's. */
[[nodiscard]] DataLogRange rangeOf(const DataLogChannel& channel, std::size_t first, std::size_t last,
                                   std::size_t& reads) {
    DataLogRange range { emptyMinimum, emptyMaximum };
    const auto rows = channel.values.size();
    const auto countAt = [&](std::size_t level) {
        return level == 0 ? rows : channel.levels[level - 1].size();
    };
    const auto read = [&](std::size_t level, std::size_t index) {
        ++reads;
        if (level == 0) include(range, channel.values[index]);
        else include(range, channel.levels[level - 1][index]);
    };
    auto low = first;
    auto high = last;
    for (std::size_t level = 0;; ++level) {
        if (low >= high) break;
        if (level == channel.levels.size()) {
            for (auto index = low; index < high; ++index) read(level, index);
            break;
        }
        const auto count = countAt(level);
        while (low < high && low % dataLogPyramidFanOut != 0) read(level, low++);
        while (low < high && high != count && high % dataLogPyramidFanOut != 0) read(level, --high);
        if (low >= high) break;
        // low is a multiple of the fan-out; high is one too, or the level's
        // end, whose bucket above may be partial.
        low /= dataLogPyramidFanOut;
        high = (high + dataLogPyramidFanOut - 1) / dataLogPyramidFanOut;
    }
    return range;
}

void finishChannel(DataLogChannel& channel) {
    DataLogRange range { emptyMinimum, emptyMaximum };
    for (const auto value : channel.values) include(range, value);
    const auto any = range.minimum <= range.maximum;
    channel.minimum = any ? static_cast<double>(range.minimum) : 0.0;
    channel.maximum = any ? static_cast<double>(range.maximum) : 0.0;
    buildPyramid(channel);
}

} // namespace

std::string dataLogUnit(const std::string& columnName) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 11> suffixes { {
        { "_krpm", "krpm" },
        { "_kmh", "km/h" },
        { "_kpa", "kPa" },
        { "_pct", "%" },
        { "_deg", "deg" },
        { "_nm", "N.m" },
        { "_kw", "kW" },
        { "_bar", "bar" },
        { "_c", "\xC2\xB0" "C" },
        { "_s", "s" },
        { "_ms", "ms" },
    } };
    const std::string_view name(columnName);
    if (name == "rpm") return "rpm";
    // "_ms" before "_s": the longest suffix wins.
    std::string_view best;
    std::size_t bestLength = 0;
    for (const auto& [suffix, unit] : suffixes) {
        if (endsWith(name, suffix) && suffix.size() > bestLength) {
            best = unit;
            bestLength = suffix.size();
        }
    }
    return std::string(best);
}

DataLog parseDataLog(std::istream& input, const std::atomic<bool>* cancel) {
    DataLog log;
    std::string line;
    std::size_t lineNumber = 0;
    std::vector<std::string_view> fields;
    const auto cancelled = [&] { return cancel != nullptr && cancel->load(std::memory_order_relaxed); };
    const auto report = [&](std::string reason) {
        ++log.skippedRows;
        if (log.issues.size() < maximumReportedIssues) log.issues.push_back({ lineNumber, std::move(reason) });
    };

    // The header: the first line that is not blank.
    std::vector<std::string> names;
    while (std::getline(input, line)) {
        ++lineNumber;
        std::string_view text(line);
        if (lineNumber == 1 && text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3); // a UTF-8 BOM
        if (trimmed(text).empty()) continue;
        splitFields(text, fields);
        for (const auto field : fields) names.emplace_back(field);
        break;
    }
    if (names.empty()) {
        log.error = "The file is empty: no header line.";
        return log;
    }
    if (names.size() < 2) {
        log.error = "The header names one column: a log needs its time and at least one channel.";
        return log;
    }
    for (std::size_t column = 0; column < names.size(); ++column) {
        if (names[column].empty()) {
            log.error = "Column " + std::to_string(column + 1) + " of the header has no name.";
            return log;
        }
    }
    double probe = 0.0;
    if (readNumber(names.front(), probe)) {
        log.error = "The first line is a row of numbers, not a header naming the columns.";
        return log;
    }
    log.timeName = names.front();

    // Which columns are numbers is read off the first row that has the
    // header's count of fields and a numeric time.
    enum class Kind { unknown, number, text };
    std::vector<Kind> kinds(names.size(), Kind::unknown);
    std::vector<std::size_t> slot(names.size(), 0); // index into channels or textChannels
    std::vector<std::unordered_map<std::string, std::uint32_t>> textIndex;
    std::vector<double> numbers(names.size(), 0.0);
    bool typed = false;
    double lastTime = -std::numeric_limits<double>::infinity();

    while (std::getline(input, line)) {
        ++lineNumber;
        if ((lineNumber & 0x3FFF) == 0 && cancelled()) {
            log = DataLog {};
            log.error = "cancelled";
            return log;
        }
        if (trimmed(line).empty()) continue;
        splitFields(line, fields);
        if (fields.size() != names.size()) {
            report(std::to_string(fields.size()) + " fields where the header names " + std::to_string(names.size()));
            continue;
        }
        double time = 0.0;
        if (!readNumber(fields[0], time) || !std::isfinite(time)) {
            report("the time '" + std::string(fields[0].substr(0, 32)) + "' is not a number");
            continue;
        }
        if (time < lastTime) {
            report("the time goes back");
            continue;
        }
        if (!typed) {
            typed = true;
            for (std::size_t column = 1; column < names.size(); ++column) {
                double value = 0.0;
                if (readNumber(fields[column], value)) {
                    kinds[column] = Kind::number;
                    slot[column] = log.channels.size();
                    auto& channel = log.channels.emplace_back();
                    channel.name = names[column];
                    channel.unit = dataLogUnit(names[column]);
                } else {
                    kinds[column] = Kind::text;
                    slot[column] = log.textChannels.size();
                    log.textChannels.emplace_back().name = names[column];
                    textIndex.emplace_back();
                }
            }
        }
        bool good = true;
        for (std::size_t column = 1; column < names.size() && good; ++column) {
            if (kinds[column] != Kind::number) continue;
            if (!readNumber(fields[column], numbers[column])) {
                report("'" + std::string(fields[column].substr(0, 32)) + "' in " + names[column] + " is not a number");
                good = false;
            }
        }
        if (!good) continue;
        lastTime = time;
        log.time.push_back(time);
        for (std::size_t column = 1; column < names.size(); ++column) {
            if (kinds[column] == Kind::number) {
                log.channels[slot[column]].values.push_back(static_cast<float>(numbers[column]));
            } else {
                auto& text = log.textChannels[slot[column]];
                auto& index = textIndex[slot[column]];
                std::string value(fields[column]);
                const auto found = index.find(value);
                if (found != index.end()) {
                    text.rows.push_back(found->second);
                } else {
                    const auto id = static_cast<std::uint32_t>(text.table.size());
                    index.emplace(value, id);
                    text.table.push_back(std::move(value));
                    text.rows.push_back(id);
                }
            }
        }
    }
    if (input.bad()) {
        log.error = "The file could not be read to its end.";
        return log;
    }
    // A header with no good row: name the channels anyway, as numbers.
    if (!typed) {
        for (std::size_t column = 1; column < names.size(); ++column) {
            auto& channel = log.channels.emplace_back();
            channel.name = names[column];
            channel.unit = dataLogUnit(names[column]);
        }
    }
    for (auto& channel : log.channels) {
        if (cancelled()) {
            log = DataLog {};
            log.error = "cancelled";
            return log;
        }
        finishChannel(channel);
    }
    return log;
}

DataLog readDataLogFile(const std::filesystem::path& file, const std::atomic<bool>* cancel) {
    std::ifstream stream(file, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        DataLog log;
        log.error = "The file cannot be opened.";
        return log;
    }
    return parseDataLog(stream, cancel);
}

std::size_t dataLogRowAtOrAfter(const DataLog& log, double seconds) {
    return static_cast<std::size_t>(std::lower_bound(log.time.begin(), log.time.end(), seconds) - log.time.begin());
}

std::size_t dataLogNearestRow(const DataLog& log, double seconds) {
    if (log.time.empty()) return 0;
    const auto after = dataLogRowAtOrAfter(log, seconds);
    if (after == 0) return 0;
    if (after == log.time.size()) return after - 1;
    return seconds - log.time[after - 1] <= log.time[after] - seconds ? after - 1 : after;
}

std::vector<DataLogColumn> dataLogEnvelope(const DataLog& log, std::size_t channelIndex, double startSeconds,
                                           double endSeconds, int columns, std::size_t* readCount) {
    std::vector<DataLogColumn> result(static_cast<std::size_t>(std::max(columns, 0)));
    std::size_t reads = 0;
    if (channelIndex < log.channels.size() && columns > 0 && endSeconds > startSeconds) {
        const auto& channel = log.channels[channelIndex];
        const auto span = endSeconds - startSeconds;
        auto first = dataLogRowAtOrAfter(log, startSeconds);
        for (int column = 0; column < columns; ++column) {
            // The last column takes the row at the window's end too.
            const auto last = column + 1 == columns
                ? static_cast<std::size_t>(std::upper_bound(log.time.begin(), log.time.end(), endSeconds)
                                           - log.time.begin())
                : dataLogRowAtOrAfter(log, startSeconds + span * (column + 1) / columns);
            if (last > first) {
                const auto range = rangeOf(channel, first, last, reads);
                if (range.minimum <= range.maximum) {
                    auto& cell = result[static_cast<std::size_t>(column)];
                    cell.empty = false;
                    cell.minimum = range.minimum;
                    cell.maximum = range.maximum;
                }
            }
            first = std::max(first, last);
        }
    }
    if (readCount != nullptr) *readCount = reads;
    return result;
}

double dataLogMinimumSpan(const DataLog& log) {
    if (log.rows() < 2) return 1.0e-3;
    const auto spacing = (log.endSeconds() - log.startSeconds()) / static_cast<double>(log.rows() - 1);
    return std::max(1.0e-3, spacing * 10.0);
}

namespace {

[[nodiscard]] DataLogWindow kept(const DataLog& log, double start, double span) {
    const auto minimum = dataLogMinimumSpan(log);
    const auto first = log.startSeconds();
    const auto total = log.endSeconds() - first;
    if (!std::isfinite(span) || !std::isfinite(start)) return dataLogFit(log);
    span = std::clamp(span, minimum, std::max(total, minimum));
    if (span >= total) {
        // The whole log fits: it sits centred when narrower than the minimum.
        const auto centre = first + total * 0.5;
        return { centre - span * 0.5, centre + span * 0.5 };
    }
    start = std::clamp(start, first, first + total - span);
    return { start, start + span };
}

} // namespace

DataLogWindow dataLogFit(const DataLog& log) {
    const auto minimum = dataLogMinimumSpan(log);
    const auto total = log.endSeconds() - log.startSeconds();
    if (total >= minimum) return { log.startSeconds(), log.endSeconds() };
    const auto centre = log.startSeconds() + total * 0.5;
    return { centre - minimum * 0.5, centre + minimum * 0.5 };
}

DataLogWindow dataLogZoom(const DataLog& log, DataLogWindow window, double anchorSeconds, double factor) {
    if (!(factor > 0.0) || !std::isfinite(factor) || !(window.span() > 0.0)) return kept(log, window.start, window.span());
    const auto fraction = std::clamp((anchorSeconds - window.start) / window.span(), 0.0, 1.0);
    const auto minimum = dataLogMinimumSpan(log);
    const auto total = std::max(log.endSeconds() - log.startSeconds(), minimum);
    const auto span = std::clamp(window.span() * factor, minimum, total);
    const auto anchor = window.start + fraction * window.span();
    return kept(log, anchor - fraction * span, span);
}

DataLogWindow dataLogPan(const DataLog& log, DataLogWindow window, double deltaSeconds) {
    if (!std::isfinite(deltaSeconds)) deltaSeconds = 0.0;
    return kept(log, window.start + deltaSeconds, window.span());
}

} // namespace enginelab
