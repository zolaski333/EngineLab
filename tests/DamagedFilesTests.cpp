// Damaged files: no engine file, script, ECU table, datalog or impulse
// response, however broken, may close the program or hold it for long. Each
// input is a file of the repository with a few bytes, tokens or lines
// changed, drawn from a fixed seed: the same inputs on every machine.
//
// EngineLabDamagedFilesTests [--format name] [--inputs n] [--first i]
#include <enginelab/audio/ImpulseResponseLoader.hpp>
#include <enginelab/calibration/CalibrationJson.hpp>
#include <enginelab/catalog/SavedEngines.hpp>
#include <enginelab/runtime/DataLogReader.hpp>
#include <enginelab/scripting/EngineScriptCompiler.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <enginelab/serialization/YamlEngineSerializer.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace enginelab;

/** SplitMix64: the standard library's distributions differ between compilers. */
class Random final {
public:
    explicit Random(std::uint64_t seed) noexcept : state_(seed) {}
    [[nodiscard]] std::uint64_t next() noexcept {
        auto z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }
    [[nodiscard]] std::size_t below(std::size_t limit) noexcept {
        return limit == 0 ? 0 : static_cast<std::size_t>(next() % limit);
    }

private:
    std::uint64_t state_;
};

/** The input being read, for the message of a crash. */
std::atomic<const char*> currentFormat { "" };
std::atomic<unsigned long long> currentInput { 0 };

[[noreturn]] void stopOnInput(const char* reason, int code) {
    std::fprintf(stderr, "\nFAIL: %s %d on %s input %llu (--format %s --first %llu --inputs 1)\n", reason, code,
                 currentFormat.load(), currentInput.load(), currentFormat.load(), currentInput.load());
    std::fflush(stderr);
    std::_Exit(3);
}

void onCrash(int signal) { stopOnInput("signal", signal); }

[[nodiscard]] std::string contentsOf(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty()) {
        std::cerr << "FAIL: cannot read " << file.string() << '\n';
        std::exit(EXIT_FAILURE);
    }
    return text;
}

/** One to six changes: bytes, the numbers and words a text parser stumbles
    on, a stretch removed, repeated or swapped, an early end. */
[[nodiscard]] std::string damaged(const std::string& source, const std::string& other, Random& random) {
    static constexpr std::array<std::string_view, 34> tokens {
        "null", "true", "\"\"", "[]", "{}", "[", "]", "{", "}", "\"", ":", ",", "-", "0", "-1", "1e999", "-1e999",
        "nan", "inf", "4294967296", "-9223372036854775809", "1e-320", "0.0000001", "99999999999999999999", "\\u0000",
        "\xC3", "\xEF\xBB\xBF", "&a ", "*a", "\n", "\t", "!!binary ", "<<: ", "((((((((" };
    auto text = source;
    const auto changes = 1U + random.below(6);
    for (std::size_t change = 0; change < changes; ++change) {
        if (text.empty()) break;
        const auto at = random.below(text.size());
        const auto length = 1U + random.below(std::min<std::size_t>(text.size() - at, random.below(8) == 0 ? 4'096 : 24));
        switch (random.below(9)) {
        case 0: text[at] = static_cast<char>(random.below(256)); break;
        case 1: text[at] = static_cast<char>(text[at] ^ (1U << random.below(8))); break;
        case 2: text.erase(at, length); break;
        case 3: text.insert(at, text.substr(at, length)); break;
        case 4: text.insert(at, tokens[random.below(tokens.size())]); break;
        case 5: {
            // A number replaced where it stands.
            const auto digit = text.find_first_of("0123456789", at);
            if (digit == std::string::npos) break;
            const auto end = text.find_first_not_of("0123456789.eE+-", digit);
            text.replace(digit, (end == std::string::npos ? text.size() : end) - digit, tokens[random.below(tokens.size())]);
            break;
        }
        case 6: {
            const auto from = random.below(other.size());
            text.insert(at, other.substr(from, length));
            break;
        }
        case 7: text.replace(at, length, text.substr(random.below(text.size()), length)); break;
        default:
            if (random.below(4) == 0) text.resize(at);
            else text[at] = static_cast<char>('0' + random.below(10));
            break;
        }
    }
    return text;
}

struct Format final {
    std::string name;
    std::vector<std::string> corpus;
    /** True when the reader accepted the input. */
    std::function<bool(const std::string&)> read;
    std::size_t defaultInputs {};
};

/** The scratch file of the readers that only open files. */
struct ScratchFile final {
    std::filesystem::path path;
    explicit ScratchFile(const char* extension)
        : path(std::filesystem::temp_directory_path()
              / ("enginelab-damaged-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + extension)) {}
    ~ScratchFile() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    ScratchFile(const ScratchFile&) = delete;
    ScratchFile& operator=(const ScratchFile&) = delete;
    void write(const std::string& text) const {
        std::ofstream(path, std::ios::binary | std::ios::trunc).write(text.data(), static_cast<std::streamsize>(text.size()));
    }
};
} // namespace

int main(int argc, char** argv) {
    std::string only;
    std::size_t inputs = 0;
    std::size_t first = 0;
    for (int index = 1; index + 1 < argc; index += 2) {
        const std::string_view argument(argv[index]);
        if (argument == "--format") only = argv[index + 1];
        else if (argument == "--inputs") inputs = std::stoull(argv[index + 1]);
        else if (argument == "--first") first = std::stoull(argv[index + 1]);
    }
    for (const auto signal : { SIGABRT, SIGSEGV, SIGFPE, SIGILL }) std::signal(signal, onCrash);
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif

    // An input that never ends is named too.
    std::thread([] {
        constexpr auto patienceSeconds = 60;
        for (auto last = ~0ULL;;) {
            std::this_thread::sleep_for(std::chrono::seconds(patienceSeconds));
            const auto now = currentInput.load();
            if (now == last) stopOnInput("no end after seconds:", patienceSeconds);
            last = now;
        }
    }).detach();

    const std::filesystem::path root(ENGINELAB_CATALOG_ROOT);
    const auto files = root / "tests" / "engine-files";
    const auto k20a = contentsOf(files / "k20a-schema9.json");
    const auto rd350 = contentsOf(files / "rd350-schema9.json");
    const auto tables = [](const std::string& engine) {
        return nlohmann::json::parse(engine).at("ecu_calibration").dump(1);
    };
    std::string log = "# EngineLab datalog\ntime_s,rpm,torque_nm,active_limits\n";
    for (int row = 0; row < 60; ++row)
        log += std::to_string(row * 0.01) + ',' + std::to_string(900 + row * 37) + ',' + std::to_string(row * 1.5)
            + (row % 7 == 0 ? ",\"knock, boost\"\n" : ",\n");
    // The first bytes only, so the changes land in the header.
    std::vector<std::string> sounds;
    for (const auto* name : { "exhaust_default.wav", "exhaust_moto.wav" }) {
        auto wave = contentsOf(root / "assets" / "ir" / name);
        wave.resize(std::min<std::size_t>(wave.size(), 256));
        sounds.push_back(std::move(wave));
    }
    const ScratchFile soundFile(".wav");
    const std::vector<Format> formats {
        { "json", { k20a, rd350 },
          [](const std::string& text) { return decodeEngineFile(text, EngineFileFormat::json, "damaged.json").engine.has_value(); }, 3'000 },
        { "yaml", { contentsOf(files / "k20a-schema9.yaml"), contentsOf(root / "examples" / "inline-four.yaml") },
          [](const std::string& text) { return decodeEngineFile(text, EngineFileFormat::yaml, "damaged.yaml").engine.has_value(); }, 600 },
        { "script", { contentsOf(root / "examples" / "physical-audio-lab.els"), contentsOf(root / "examples" / "street-turbo.els") },
          [&root](const std::string& text) {
              scripting::EngineScriptCompileOptions options;
              options.baseDirectory = root / "examples";
              return static_cast<bool>(scripting::EngineScriptCompiler {}.compileText(text, "damaged.els", options));
          }, 3'000 },
        { "tables", { tables(k20a), tables(rd350) },
          [](const std::string& text) { return static_cast<bool>(calibration::CalibrationJson::parse(text)); }, 3'000 },
        { "datalog", { log, "time_s,rpm\n0,900\n0.01,910\n" },
          [](const std::string& text) {
              std::istringstream input(text);
              return parseDataLog(input).ok();
          }, 2'000 },
        { "sound", sounds,
          [&soundFile](const std::string& text) {
              soundFile.write(text);
              return loadImpulseResponseFile(juce::File(juce::String(soundFile.path.wstring().c_str()))).ok();
          }, 2'000 },
    };
    // A user waits this long at most for a refusal; a loaded machine and the
    // memory checker are why it is not less.
    constexpr auto longestAllowedSeconds = 5.0;
    auto good = true;
    {
        // The WAV header that never ended: 12,801 channels of 16 bits.
        currentFormat = "sound, too many channels,";
        auto wave = sounds.front();
        wave[22] = 0x01;
        wave[23] = 0x32;
        soundFile.write(wave);
        if (loadImpulseResponseFile(juce::File(juce::String(soundFile.path.wstring().c_str()))).error
            != ImpulseResponseLoadError::invalidMetadata) {
            std::cerr << "FAIL: a WAV header of 12,801 channels is not refused\n";
            good = false;
        }
    }
    auto known = only.empty();
    for (const auto& format : formats) {
        if (!only.empty() && only != format.name) continue;
        known = true;
        currentFormat = format.name.c_str();
        const auto count = inputs > 0 ? inputs : format.defaultInputs;
        std::size_t accepted = 0;
        auto longest = 0.0;
        std::size_t longestInput = 0;
        const auto started = std::chrono::steady_clock::now();
        for (auto index = first; index < first + count; ++index) {
            currentInput = index;
            Random random(0xE19E1ABULL + index * 6'364'136'223'846'793'005ULL);
            const auto which = random.below(format.corpus.size());
            const auto text = damaged(format.corpus[which], format.corpus[(which + 1U) % format.corpus.size()], random);
            const auto before = std::chrono::steady_clock::now();
            try {
                accepted += format.read(text) ? 1U : 0U;
            } catch (const std::exception& error) {
                std::cerr << "FAIL: " << format.name << " input " << index << " threw: " << error.what() << '\n';
                good = false;
            }
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
            if (seconds > longest) {
                longest = seconds;
                longestInput = index;
            }
        }
        const auto total = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        std::cout << format.name << ": " << count << " inputs, " << accepted << " accepted, " << total << " s, longest "
                  << longest * 1'000.0 << " ms (input " << longestInput << ")\n" << std::flush;
        // The generator must reach both sides of the reader.
        if (inputs == 0 && (accepted == 0 || accepted == count)) {
            std::cerr << "FAIL: " << format.name << " inputs are all " << (accepted == 0 ? "refused" : "accepted") << '\n';
            good = false;
        }
        if (longest > longestAllowedSeconds) {
            std::cerr << "FAIL: " << format.name << " input " << longestInput << " took " << longest << " s\n";
            good = false;
        }
    }
    if (!known) std::cerr << "FAIL: no format " << only << '\n';
    if (good && known) std::cout << "Damaged files: PASS\n";
    return good && known ? EXIT_SUCCESS : EXIT_FAILURE;
}
