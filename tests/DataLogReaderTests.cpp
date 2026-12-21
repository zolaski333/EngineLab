// The datalog viewer's reader: a DataLogger CSV reads back channel by
// channel, a malformed file opens with its bad rows reported (or is refused
// with a reason), the min/max envelope is exact and reads a bounded count of
// buckets whatever the log's length, and the time window stays in the log.
//
// `--hours H` measures a long log instead (the journal's figure): it writes
// H hours of rows at the logger's 50 rows a second, then times the read and
// one full-width envelope per channel.

#include <enginelab/runtime/DataLogReader.hpp>
#include <enginelab/runtime/DataLogger.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace enginelab;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

[[nodiscard]] DataLog parse(const std::string& text) {
    std::istringstream stream(text);
    return parseDataLog(stream);
}

[[nodiscard]] EngineState stateAt(std::size_t row) {
    EngineState state;
    const auto phase = static_cast<double>(row);
    state.rpm = 900.0 + 6'000.0 * (0.5 + 0.5 * std::sin(phase * 0.01));
    state.throttle = 0.5 + 0.5 * std::sin(phase * 0.003);
    state.manifoldPressureKpa = 30.0 + 70.0 * state.throttle;
    state.lambda = 0.9 + 0.001 * static_cast<double>(row % 200);
    state.torqueNm = 100.0 + 50.0 * std::cos(phase * 0.02);
    state.gear = static_cast<int>(row / 500 % 6);
    state.activeLimits = row % 300 < 10 ? static_cast<std::uint32_t>(ActiveLimit::revLimiter) : 0U;
    return state;
}

[[nodiscard]] std::size_t channelIndex(const DataLog& log, std::string_view name) {
    for (std::size_t index = 0; index < log.channels.size(); ++index)
        if (log.channels[index].name == name) return index;
    require(false, "the channel " + std::string(name) + " is there");
    return 0;
}

void checkRoundTrip() {
    std::string text = DataLogger::header() + '\n';
    for (std::size_t row = 0; row < 1'000; ++row) text += DataLogger::row(stateAt(row), 0.02 * static_cast<double>(row)) + '\n';
    const auto log = parse(text);
    require(log.ok(), "a logger's CSV opens: " + log.error);
    require(log.rows() == 1'000, "every row is kept");
    require(log.skippedRows == 0 && log.issues.empty(), "no row is skipped");
    require(log.timeName == "time_s", "the time column is named");
    // Every header field but the time and the limits is a number.
    const auto header = DataLogger::header();
    const auto numeric = static_cast<std::size_t>(std::count(header.begin(), header.end(), ',')) - 1;
    require(log.channels.size() == numeric, "the logger's " + std::to_string(numeric) + " numeric channels: got "
                                                + std::to_string(log.channels.size()));
    require(log.textChannels.size() == 1 && log.textChannels[0].name == "limits", "limits is a text channel");
    require(log.textChannels[0].table.size() == 2, "limits holds two distinct values");
    require(log.textChannels[0].table[log.textChannels[0].rows[0]] == "rev_limiter", "row 0's limit");
    require(log.textChannels[0].table[log.textChannels[0].rows[20]] == "none", "row 20's limit");
    const auto rpm = channelIndex(log, "rpm");
    require(log.channels[rpm].unit == "rpm", "rpm's unit");
    require(log.channels[channelIndex(log, "map_kpa")].unit == "kPa", "map_kpa's unit");
    require(log.channels[channelIndex(log, "coolant_c")].unit == "\xC2\xB0" "C", "coolant_c's unit");
    require(log.channels[channelIndex(log, "turbo_krpm")].unit == "krpm", "turbo_krpm's unit");
    require(log.channels[channelIndex(log, "lambda")].unit.empty(), "lambda has no unit");
    for (std::size_t row = 0; row < 1'000; row += 97) {
        require(std::abs(log.time[row] - 0.02 * static_cast<double>(row)) < 1.0e-9, "the time reads back");
        require(std::abs(log.channels[rpm].values[row] - std::round(stateAt(row).rpm)) < 0.5, "rpm reads back");
    }
    const auto gear = channelIndex(log, "gear");
    require(log.channels[gear].minimum == 0.0 && log.channels[gear].maximum == 1.0,
            "a channel's extent (gears 0 and 1 in 1,000 rows)");
    require(dataLogNearestRow(log, 0.031) == 2 && dataLogNearestRow(log, 0.029) == 1, "the nearest row");
    require(dataLogNearestRow(log, -5.0) == 0 && dataLogNearestRow(log, 99.0) == 999, "the nearest row at the ends");
}

void checkMalformed() {
    {
        const auto log = parse("");
        require(!log.ok() && log.error.find("empty") != std::string::npos, "an empty file is refused, saying so");
    }
    {
        const auto log = parse("\n  \n\r\n");
        require(!log.ok(), "a file of blank lines is refused");
    }
    {
        const auto log = parse("time_s\n0,1\n");
        require(!log.ok(), "a header of one column is refused");
    }
    {
        const auto log = parse("0.00,1200,5\n0.02,1210,5\n");
        require(!log.ok() && log.error.find("header") != std::string::npos, "a file with no header is refused");
    }
    {
        const auto log = parse("time_s,,rpm\n0,1,2\n");
        require(!log.ok(), "a header with an unnamed column is refused");
    }
    {
        const auto log = parse("time_s,rpm,limits\n");
        require(log.ok() && log.rows() == 0, "a header alone opens empty");
        require(log.channels.size() == 2, "its channels are named");
    }
    {
        // A BOM, CRLF line ends, blank lines, a '+' sign and spaces are read.
        const auto log = parse("\xEF\xBB\xBFtime_s,rpm,limits\r\n0.00, 1200 ,none\r\n\r\n0.02,+1210,none\r\n");
        require(log.ok() && log.rows() == 2 && log.skippedRows == 0, "a BOM and CRLF are read");
        require(log.channels.size() == 1 && log.channels[0].name == "rpm", "the BOM is not in the first name");
        require(log.channels[0].values[1] == 1210.0F, "a '+' sign is read");
        require(log.textChannels[0].table.front() == "none", "CR is not in a text value");
    }
    {
        const std::string text =
            "time_s,rpm,map_kpa,limits\n"  // line 1
            "0.00,1000,40.0,none\n"        // 2
            "0.02,1010,41.0\n"             // 3: a field short
            "0.04,1020,42.0,none,extra\n"  // 4: a field over
            "0.06,abc,43.0,none\n"         // 5: not a number
            "x,1030,44.0,none\n"           // 6: no time
            "-0.01,1040,45.0,none\n"       // 7: the time goes back (before 0.00)
            "nan,1040,45.0,none\n"         // 8: the time is not finite
            "0.08,1050,46.0,rev_limiter\n" // 9
            "0.10,10";                     // 10: cut short (a crash)
        const auto log = parse(text);
        require(log.ok(), "a log with bad rows opens");
        require(log.rows() == 2, "the two good rows are kept: got " + std::to_string(log.rows()));
        require(log.skippedRows == 7 && log.issues.size() == 7, "seven rows are skipped and reported");
        const std::vector<std::size_t> expected { 3, 4, 5, 6, 7, 8, 10 };
        for (std::size_t index = 0; index < expected.size(); ++index)
            require(log.issues[index].line == expected[index],
                    "issue " + std::to_string(index) + " names line " + std::to_string(expected[index]) + ", got "
                        + std::to_string(log.issues[index].line) + " (" + log.issues[index].reason + ")");
        require(log.issues[2].reason.find("rpm") != std::string::npos, "a bad field names its column");
        require(log.time[1] == 0.08 && log.channels[0].values[1] == 1050.0F, "the rows after a bad one read on");
    }
    {
        // A field that is text in the first row stays text; one that was a
        // number must stay one.
        const auto log = parse("time_s,a,b\n0,1,x\n1,y,2\n2,3,z\n");
        require(log.ok() && log.rows() == 2 && log.skippedRows == 1, "a numeric column's text skips its row");
        require(log.textChannels.size() == 1 && log.textChannels[0].name == "b", "b is text, from the first row");
    }
    {
        // A non-finite value inside a numeric channel is kept and left out of its extent.
        const auto log = parse("time_s,a\n0,1\n1,inf\n2,nan\n3,4\n");
        require(log.ok() && log.rows() == 4, "inf and nan values are kept");
        require(log.channels[0].minimum == 1.0 && log.channels[0].maximum == 4.0, "and left out of the extent");
        const auto columns = dataLogEnvelope(log, 0, 0.0, 3.0, 3);
        require(!columns[0].empty && columns[0].minimum == 1.0F && columns[0].maximum == 1.0F,
                "a finite row's column reads it");
        require(columns[1].empty, "a column holding only inf is empty");
        require(!columns[2].empty && columns[2].minimum == 4.0F && columns[2].maximum == 4.0F,
                "nan is left out beside a finite value");
    }
    {
        std::string text = "time_s,a\n";
        for (int row = 0; row < 250; ++row) text += "bad\n";
        const auto log = parse(text);
        require(log.ok() && log.rows() == 0, "a log of bad rows opens empty");
        require(log.skippedRows == 250 && log.issues.size() == maximumReportedIssues, "the report stops at its cap");
    }
    {
        const auto log = readDataLogFile(std::filesystem::temp_directory_path() / "enginelab-no-such-log" / "x.csv");
        require(!log.ok(), "a missing file is refused");
    }
    {
        std::string text = "time_s,a\n";
        for (int row = 0; row < 40'000; ++row) text += std::to_string(row) + ",1\n";
        std::istringstream stream(text);
        std::atomic<bool> cancel { true };
        const auto log = parseDataLog(stream, &cancel);
        require(log.error == "cancelled" && log.rows() == 0, "a cancelled read keeps nothing");
    }
}

[[nodiscard]] DataLog randomLog(std::size_t rows, unsigned seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> value(-100.0F, 100.0F);
    std::uniform_real_distribution<double> step(0.0, 0.05);
    DataLog log;
    log.timeName = "time_s";
    auto& channel = log.channels.emplace_back();
    channel.name = "a";
    double time = 0.0;
    for (std::size_t row = 0; row < rows; ++row) {
        time += row % 37 == 0 ? 0.0 : step(random); // repeated times too
        log.time.push_back(time);
        channel.values.push_back(value(random));
    }
    // Through the parser's own finishing, so the pyramid is the one it builds.
    std::ostringstream text;
    text.precision(17);
    text << "time_s,a\n";
    for (std::size_t row = 0; row < rows; ++row) text << log.time[row] << ',' << channel.values[row] << '\n';
    auto parsed = parse(text.str());
    require(parsed.ok() && parsed.rows() == rows, "the random log parses");
    return parsed;
}

void checkEnvelope() {
    for (const std::size_t rows : { std::size_t { 1 }, std::size_t { 3 }, std::size_t { 4 }, std::size_t { 5 },
                                    std::size_t { 17 }, std::size_t { 64 }, std::size_t { 1'001 },
                                    std::size_t { 20'000 } }) {
        const auto log = randomLog(rows, static_cast<unsigned>(rows));
        std::mt19937 random(static_cast<unsigned>(rows) * 7U);
        const auto first = log.startSeconds();
        const auto last = log.endSeconds();
        std::uniform_real_distribution<double> at(first - 1.0, last + 1.0);
        for (int trial = 0; trial < 60; ++trial) {
            auto start = at(random);
            auto end = at(random);
            if (end < start) std::swap(start, end);
            if (end == start) end = start + 1.0;
            const int columns = 1 + trial % 50;
            const auto envelope = dataLogEnvelope(log, 0, start, end, columns);
            require(static_cast<int>(envelope.size()) == columns, "one entry a column");
            for (int column = 0; column < columns; ++column) {
                const auto low = start + (end - start) * column / columns;
                const auto high = start + (end - start) * (column + 1) / columns;
                float minimum = 1.0e30F;
                float maximum = -1.0e30F;
                bool any = false;
                for (std::size_t row = 0; row < log.rows(); ++row) {
                    const auto t = log.time[row];
                    const auto inside = t >= low && (column + 1 == columns ? t <= end : t < high);
                    if (!inside) continue;
                    any = true;
                    minimum = std::min(minimum, log.channels[0].values[row]);
                    maximum = std::max(maximum, log.channels[0].values[row]);
                }
                const auto& cell = envelope[static_cast<std::size_t>(column)];
                require(cell.empty == !any, "a column is empty exactly when no row lies under it");
                if (any)
                    require(cell.minimum == minimum && cell.maximum == maximum,
                            "the envelope is exact (" + std::to_string(rows) + " rows)");
            }
        }
    }
    require(dataLogEnvelope(DataLog {}, 0, 0.0, 1.0, 10).size() == 10, "an empty log gives empty columns");
    require(dataLogEnvelope(randomLog(10, 1), 5, 0.0, 1.0, 10)[0].empty, "a channel that is not there is empty");
}

void checkBoundedReads() {
    // A long regular log: the envelope must not read every row.
    constexpr std::size_t rows = 1'000'000;
    std::ostringstream text;
    text << "time_s,a\n";
    for (std::size_t row = 0; row < rows; ++row) text << row << ',' << (row * 7919U % 1000U) << '\n';
    const auto log = parse(text.str());
    require(log.ok() && log.rows() == rows, "a million rows parse");
    const auto levels = log.channels[0].levels.size();
    require(levels >= 9, "the pyramid has its levels");
    std::size_t reads = 0;
    const auto columns = 1'000;
    const auto envelope = dataLogEnvelope(log, 0, log.startSeconds(), log.endSeconds(), columns, &reads);
    const auto bound = static_cast<std::size_t>(columns) * (6 * levels + 4);
    require(reads <= bound, "a full-width envelope reads at most " + std::to_string(bound) + ", read "
                                + std::to_string(reads));
    require(reads < rows / 20, "far fewer reads than rows: " + std::to_string(reads));
    require(!envelope.front().empty && envelope.front().minimum == 0.0F && envelope.front().maximum == 999.0F,
            "a wide column's envelope is exact");
}

void checkWindow() {
    std::string text = "time_s,a\n";
    for (int row = 0; row <= 1'000; ++row) text += std::to_string(row * 0.01) + ",1\n";
    const auto log = parse(text);
    require(log.ok(), "the window's log parses");
    const auto fit = dataLogFit(log);
    require(fit.start == 0.0 && std::abs(fit.end - 10.0) < 1.0e-9, "fit shows the whole log");
    require(std::abs(dataLogMinimumSpan(log) - 0.1) < 1.0e-9, "the narrowest window is ten rows");

    const auto zoomed = dataLogZoom(log, fit, 2.5, 0.5);
    require(std::abs(zoomed.span() - 5.0) < 1.0e-9, "zoom halves the span");
    require(std::abs((2.5 - zoomed.start) / zoomed.span() - 0.25) < 1.0e-9, "the anchor stays where it was");
    const auto deep = dataLogZoom(log, zoomed, 3.0, 1.0e-6);
    require(std::abs(deep.span() - 0.1) < 1.0e-9, "zoom stops at the narrowest window");
    const auto out = dataLogZoom(log, deep, 3.0, 1.0e6);
    require(out.start == 0.0 && std::abs(out.end - 10.0) < 1.0e-9, "zoom out stops at the whole log");

    const auto right = dataLogPan(log, zoomed, 100.0);
    require(std::abs(right.end - 10.0) < 1.0e-9 && std::abs(right.span() - 5.0) < 1.0e-9, "pan stops at the end");
    const auto left = dataLogPan(log, zoomed, -100.0);
    require(left.start == 0.0 && std::abs(left.span() - 5.0) < 1.0e-9, "pan stops at the start");
    const auto bad = dataLogPan(log, zoomed, std::nan(""));
    require(bad.start == zoomed.start && bad.end == zoomed.end, "a NaN pan moves nothing");
    const auto badZoom = dataLogZoom(log, zoomed, 3.0, std::nan(""));
    require(badZoom.start == zoomed.start && badZoom.end == zoomed.end, "a NaN zoom changes nothing");

    const auto single = parse("time_s,a\n5,1\n");
    const auto one = dataLogFit(single);
    require(one.span() > 0.0 && one.start < 5.0 && one.end > 5.0, "one row still gets a window around it");
    const auto none = dataLogFit(DataLog {});
    require(none.span() > 0.0, "an empty log gets a window");
}

int measure(double hours) {
    const auto file = std::filesystem::temp_directory_path() / "enginelab-datalog-reader" / "long.csv";
    std::filesystem::create_directories(file.parent_path());
    const auto rows = static_cast<std::size_t>(hours * 3'600.0 * 50.0);
    {
        std::ofstream stream(file, std::ios::out | std::ios::trunc | std::ios::binary);
        stream << DataLogger::header() << '\n';
        for (std::size_t row = 0; row < rows; ++row)
            stream << DataLogger::row(stateAt(row), 0.02 * static_cast<double>(row)) << '\n';
    }
    const auto bytes = std::filesystem::file_size(file);
    using clock = std::chrono::steady_clock;
    const auto begin = clock::now();
    const auto log = readDataLogFile(file);
    const auto read = std::chrono::duration<double>(clock::now() - begin).count();
    require(log.ok() && log.rows() == rows, "the long log reads");
    // What the message thread does to paint the whole log: one envelope a channel at 1,200 columns.
    double fastest = 1.0e9;
    std::size_t reads = 0;
    for (int repeat = 0; repeat < 5; ++repeat) {
        const auto paint = clock::now();
        for (std::size_t channel = 0; channel < log.channels.size(); ++channel) {
            std::size_t channelReads = 0;
            const auto envelope =
                dataLogEnvelope(log, channel, log.startSeconds(), log.endSeconds(), 1'200, &channelReads);
            reads += envelope.empty() ? 0 : channelReads;
        }
        fastest = std::min(fastest, std::chrono::duration<double>(clock::now() - paint).count());
    }
    std::cout << "rows " << rows << ", file " << static_cast<double>(bytes) / 1.0e6 << " MB, read "
              << read << " s (worker thread), all " << log.channels.size()
              << " channels' envelopes at 1,200 columns " << fastest * 1'000.0 << " ms (min of 5), "
              << reads / 5 << " reads\n";
    std::filesystem::remove(file);
    return EXIT_SUCCESS;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--hours") return measure(std::atof(argv[2]));
    checkRoundTrip();
    checkMalformed();
    checkEnvelope();
    checkBoundedReads();
    checkWindow();
    std::cout << "DataLogReader tests passed\n";
    return EXIT_SUCCESS;
}
