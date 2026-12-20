#include <enginelab/catalog/SavedEngines.hpp>

#include <enginelab/calibration/CalibrationJson.hpp>
#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <enginelab/serialization/YamlEngineSerializer.hpp>
#include <nlohmann/json.hpp>
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace enginelab {
namespace {
using Json = nlohmann::json;
constexpr std::size_t maximumNameLength = 80;
constexpr std::uintmax_t maximumFileBytes = 2U * 1024U * 1024U;
constexpr std::string_view calibrationSuffix = ".ecu.json";
/** The engine file's member that holds its ECU calibration. */
constexpr const char* calibrationKey = "ecu_calibration";

/** The calibration's JSON tree in YAML: strings quoted, numbers as JSON
    writes them (the shortest text that reads back to the same double), so
    jsonOf() gives the same tree back. */
void emitYaml(YAML::Emitter& out, const Json& value) {
    if (value.is_object()) {
        out << YAML::BeginMap;
        for (const auto& [key, item] : value.items()) {
            out << YAML::Key << key << YAML::Value;
            emitYaml(out, item);
        }
        out << YAML::EndMap;
    } else if (value.is_array()) {
        // A row of numbers on one line keeps a table readable.
        if (std::all_of(value.begin(), value.end(), [](const Json& item) { return item.is_primitive(); }))
            out << YAML::Flow;
        out << YAML::BeginSeq;
        for (const auto& item : value) emitYaml(out, item);
        out << YAML::EndSeq;
    } else if (value.is_string()) {
        out << YAML::DoubleQuoted << value.get<std::string>();
    } else if (value.is_null()) {
        out << YAML::Null;
    } else {
        out << value.dump();
    }
}

/** How far jsonOf() goes into a YAML tree. An alias may point back at its
    own sequence (`&loop [*loop]`): the tree never ends, and the recursion ran
    the stack out and ended the process (audit PG-07). Aliases repeated level
    after level grow as a power instead. The tables nest four deep and hold
    a few thousand values. */
struct JsonOfBudget final {
    static constexpr std::size_t maximumDepth { 64 };
    std::size_t nodesLeft { 1'000'000 };
};

[[nodiscard]] Json jsonOf(const YAML::Node& node, JsonOfBudget& budget, std::size_t depth) {
    if (depth > JsonOfBudget::maximumDepth) throw std::runtime_error("the ECU tables nest too deep (an alias loop?)");
    if (budget.nodesLeft == 0) throw std::runtime_error("the ECU tables hold too many values (repeated aliases?)");
    --budget.nodesLeft;
    switch (node.Type()) {
    case YAML::NodeType::Map: {
        auto object = Json::object();
        for (const auto& item : node)
            object[item.first.as<std::string>()] = jsonOf(item.second, budget, depth + 1);
        return object;
    }
    case YAML::NodeType::Sequence: {
        auto array = Json::array();
        for (const auto& item : node) array.push_back(jsonOf(item, budget, depth + 1));
        return array;
    }
    case YAML::NodeType::Scalar: {
        const auto& text = node.Scalar();
        // A quoted scalar is a string whatever it holds.
        if (node.Tag() == "!") return text;
        if (text == "true") return true;
        if (text == "false") return false;
        if (text == "~" || text == "null") return nullptr;
        auto number = Json::parse(text, nullptr, false);
        if (!number.is_discarded() && number.is_number()) return number;
        return text;
    }
    default:
        return nullptr;
    }
}

[[nodiscard]] Json jsonOf(const YAML::Node& node) {
    JsonOfBudget budget;
    return jsonOf(node, budget, 0);
}

[[nodiscard]] std::string lowercase(std::string text) {
    for (auto& character : text) character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    return text;
}

[[nodiscard]] bool endsWith(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

[[nodiscard]] std::filesystem::path pathFromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

/** A file name for a message, whatever characters it holds. */
[[nodiscard]] std::string nameOf(const std::filesystem::path& file) {
    const auto name = file.filename().u8string();
    return std::string(reinterpret_cast<const char*>(name.data()), name.size());
}

[[nodiscard]] std::string trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t");
    return std::string(text.substr(first, last - first + 1));
}

/** Writes `text` beside `file`, then renames it over `file`. */
[[nodiscard]] std::optional<std::string> writeReplacing(const std::filesystem::path& file, std::string_view text) {
    auto temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return "cannot write " + nameOf(temporary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) return "cannot write " + nameOf(temporary);
    }
    std::error_code error;
    std::filesystem::rename(temporary, file, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return "cannot replace " + nameOf(file);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string> readText(const std::filesystem::path& file, std::string& text) {
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error) return "cannot read " + nameOf(file);
    if (size > maximumFileBytes) return nameOf(file) + " exceeds the 2 MiB limit";
    std::ifstream in(file, std::ios::binary);
    if (!in) return "cannot read " + nameOf(file);
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return std::nullopt;
}

[[nodiscard]] std::string issuesText(const std::vector<calibration::CalibrationIssue>& issues) {
    std::string text;
    for (const auto& issue : issues) {
        if (!text.empty()) text += "; ";
        text += issue.path.empty() ? issue.message : issue.path + ": " + issue.message;
    }
    return text;
}
} // namespace

std::filesystem::path savedEngineFile(const std::filesystem::path& folder, std::string_view name) {
    std::string stem;
    for (const auto character : trimmed(name)) {
        const auto code = static_cast<unsigned char>(character);
        const auto reserved = code < 32U || std::string_view("<>:\"/\\|?*").find(character) != std::string_view::npos;
        stem += reserved ? '_' : character;
    }
    // Windows drops trailing dots and spaces from a file name.
    while (!stem.empty() && (stem.back() == '.' || stem.back() == ' ')) stem.pop_back();
    if (stem.empty()) stem = "engine";
    // Not a calibration file by accident, whatever its case: the drop reads
    // "My.ECU.json" as one (audit DR-06).
    if (endsWith(lowercase(stem), ".ecu")) stem += '_';
    // Not a Windows device: "CON.json" cannot be written, nor "nul.v8.json"
    // (audit DR-10). The name before its first dot is what Windows reads.
    const auto device = lowercase(stem.substr(0, stem.find('.')));
    const auto reservedDevice = device == "con" || device == "prn" || device == "aux" || device == "nul"
        || ((device.starts_with("com") || device.starts_with("lpt")) && device.size() == 4
            && device[3] >= '1' && device[3] <= '9');
    if (reservedDevice) stem.insert(device.size(), 1, '_');
    return folder / pathFromUtf8(stem + ".json");
}

bool sameSavedEngineFile(const std::filesystem::path& first, const std::filesystem::path& second) {
#ifdef _WIN32
    // Windows file names ignore case: "A b.json" is "a B.json".
    const auto folded = [](const std::filesystem::path& path) {
        auto text = path.lexically_normal().generic_wstring();
        for (auto& character : text) character = static_cast<wchar_t>(std::towlower(character));
        return text;
    };
    return folded(first) == folded(second);
#else
    return first.lexically_normal() == second.lexically_normal();
#endif
}

std::filesystem::path savedCalibrationFile(const std::filesystem::path& engineFile) {
    auto file = engineFile;
    file.replace_extension(pathFromUtf8(calibrationSuffix));
    return file;
}

std::optional<std::string> savedEngineNameError(std::string_view name,
                                                const std::vector<std::string>& catalogueNames) {
    const auto clean = trimmed(name);
    if (clean.empty()) return "The name is empty.";
    if (clean.size() > maximumNameLength) return "The name is longer than 80 characters.";
    if (std::find(catalogueNames.begin(), catalogueNames.end(), clean) != catalogueNames.end())
        return "A catalogue engine already has this name.";
    return std::nullopt;
}

EngineFileFormat engineFileFormatOf(const std::filesystem::path& file) {
    const auto extension = lowercase(nameOf(file.extension()));
    return extension == ".yaml" || extension == ".yml" ? EngineFileFormat::yaml : EngineFileFormat::json;
}

DroppedFileKind droppedFileKind(const std::filesystem::path& file) {
    const auto name = lowercase(nameOf(file));
    if (endsWith(name, calibrationSuffix)) return DroppedFileKind::calibration;
    if (endsWith(name, ".json") || endsWith(name, ".yaml") || endsWith(name, ".yml")) return DroppedFileKind::engine;
    if (endsWith(name, ".els") || endsWith(name, ".engine")) return DroppedFileKind::engineScript;
    return DroppedFileKind::none;
}

std::string encodeEngineFile(const EngineConfig& config, const calibration::CalibrationSnapshot* calibration,
                             EngineFileFormat format) {
    if (format == EngineFileFormat::yaml) {
        auto text = YamlEngineSerializer {}.encode(config);
        if (calibration == nullptr) return text;
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << calibrationKey << YAML::Value;
        emitYaml(out, Json::parse(calibration::CalibrationJson::serialize(*calibration)));
        out << YAML::EndMap;
        if (!text.empty() && text.back() != '\n') text += '\n';
        return text + out.c_str() + '\n';
    }
    auto text = JsonEngineSerializer {}.encode(config);
    if (calibration == nullptr) return text;
    auto document = Json::parse(text);
    document[calibrationKey] = Json::parse(calibration::CalibrationJson::serialize(*calibration));
    return document.dump(2);
}

SavedEngineRead decodeEngineFile(std::string_view text, EngineFileFormat format, const std::filesystem::path& file) {
    SavedEngineRead result;
    // A hand-edited value outside its range is clamped, not a reason to
    // drop the engine from the menu.
    std::vector<std::string> repairs;
    EngineDecodeResult decoded;
    std::optional<std::string> calibrationText;
    try {
        if (format == EngineFileFormat::yaml) {
            decoded = YamlEngineSerializer {}.decode(text, &repairs);
            if (decoded) {
                const auto document = YAML::Load(std::string(text));
                if (const auto node = document[calibrationKey]; node && !node.IsNull())
                    calibrationText = jsonOf(node).dump();
            }
        } else {
            decoded = JsonEngineSerializer {}.decode(text, &repairs);
            if (decoded) {
                const auto document = Json::parse(text, nullptr, false);
                if (document.is_object() && document.contains(calibrationKey))
                    calibrationText = document.at(calibrationKey).dump();
            }
        }
    } catch (const std::exception& error) {
        result.error = nameOf(file) + ": " + error.what();
        return result;
    }
    if (!decoded) {
        result.error = nameOf(file) + ": " + decoded.error;
        return result;
    }
    SavedEngine engine;
    engine.config = std::move(*decoded.config);
    disableBackfires(engine.config);
    engine.file = file;
    if (calibrationText) {
        auto parsed = calibration::CalibrationJson::parse(*calibrationText);
        if (!parsed) {
            result.error = nameOf(file) + " (ECU calibration): " + issuesText(parsed.issues());
            return result;
        }
        engine.calibration = parsed.takeValue();
        calibration::addMissingDefaultSettings(*engine.calibration, engine.config);
    }
    result.engine = std::move(engine);
    for (auto& repair : repairs) result.warnings.push_back(nameOf(file) + ": " + std::move(repair));
    // The engine serializer reads the engine; its tables are this file's own.
    for (auto& key : decoded.unknownKeys)
        if (key != calibrationKey) result.unknownKeys.push_back(std::move(key));
    result.writtenBy = std::move(decoded.writtenBy);
    return result;
}

std::string unreadKeysLine(const std::filesystem::path& file, const SavedEngineRead& read) {
    auto line = nameOf(file) + ": ";
    if (!read.writtenBy.empty()) line += "saved by EngineLab " + read.writtenBy + ", ";
    line += "not read by this version: ";
    for (std::size_t index = 0; index < read.unknownKeys.size(); ++index)
        line += (index == 0 ? "" : ", ") + read.unknownKeys[index];
    return line;
}

std::optional<std::string> saveEngine(const std::filesystem::path& engineFile, const EngineConfig& config,
                                      const calibration::CalibrationSnapshot* calibration) {
    std::error_code error;
    std::filesystem::create_directories(engineFile.parent_path(), error);
    if (error) return "cannot create the folder of " + nameOf(engineFile);
    auto saved = config;
    disableBackfires(saved);
    const auto format = engineFileFormatOf(engineFile);
    auto text = encodeEngineFile(saved, calibration, format);
    // The reader refuses a file over its limit: a save it could not read back
    // lost the engine (audit DR-02). JSON without its indentation is a third
    // of the size; beyond that, the engine is not saved.
    if (text.size() > maximumFileBytes && format == EngineFileFormat::json) text = Json::parse(text).dump();
    if (text.size() > maximumFileBytes)
        return nameOf(engineFile) + " would exceed the 2 MiB limit of a saved engine";
    if (auto failed = writeReplacing(engineFile, text)) return failed;
    // An older save's tables beside it would outlive the ones now inside.
    std::filesystem::remove(savedCalibrationFile(engineFile), error);
    return std::nullopt;
}

std::size_t placeSavedEngine(std::vector<SavedEngine>& engines, SavedEngine saved) {
    std::erase_if(engines, [&saved](const SavedEngine& engine) {
        return !engine.file.empty()
            && (sameSavedEngineFile(engine.file, saved.file) || engine.config.name == saved.config.name);
    });
    const auto position = std::find_if(engines.begin(), engines.end(), [&saved](const SavedEngine& engine) {
        return !engine.file.empty() && saved.file < engine.file;
    });
    const auto index = static_cast<std::size_t>(std::distance(engines.begin(), position));
    engines.insert(position, std::move(saved));
    return index;
}

SavedEngineRead readSavedEngine(const std::filesystem::path& engineFile) {
    std::string text;
    if (auto failed = readText(engineFile, text)) {
        SavedEngineRead result;
        result.error = *failed;
        return result;
    }
    auto result = decodeEngineFile(text, engineFileFormatOf(engineFile), engineFile);
    if (!result.engine || result.engine->calibration) return result;
    // A save made by 0.9.1 or earlier: its tables beside it.
    const auto calibrationFile = savedCalibrationFile(engineFile);
    std::error_code error;
    if (std::filesystem::exists(calibrationFile, error)) {
        if (auto failed = readText(calibrationFile, text)) {
            result.engine.reset();
            result.error = *failed;
            return result;
        }
        auto parsed = calibration::CalibrationJson::parse(text);
        if (!parsed) {
            result.engine.reset();
            result.error = nameOf(calibrationFile) + ": " + issuesText(parsed.issues());
            return result;
        }
        result.engine->calibration = parsed.takeValue();
        calibration::addMissingDefaultSettings(*result.engine->calibration, result.engine->config);
    }
    return result;
}

SavedEngineLoad loadSavedEngines(const std::filesystem::path& folder, const std::filesystem::path& catalogueRoot) {
    SavedEngineLoad result;
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) return result;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        const auto& path = entry.path();
        if (entry.is_regular_file(error) && path.extension() == ".json" && path.stem().extension() != ".ecu")
            files.push_back(path);
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        auto read = readSavedEngine(file);
        if (!read.engine) {
            result.errors.push_back(std::move(read.error));
            continue;
        }
        for (auto& warning : read.warnings) result.warnings.push_back(std::move(warning));
        if (!read.unknownKeys.empty()) result.unreadKeys.push_back(unreadKeysLine(file, read));
        if (auto failed = restoreAudioVoicing(read.engine->config, catalogueRoot))
            result.errors.push_back(nameOf(file) + " voicing: " + *failed);
        result.engines.push_back(std::move(*read.engine));
    }
    return result;
}

std::optional<std::string> restoreAudioVoicing(EngineConfig& config, const std::filesystem::path& catalogueRoot) {
    if (config.audioVoicingKey.empty()) return std::nullopt;
    auto loaded = loadAudioVoicing(catalogueRoot, config.audioVoicingFamily, config.audioVoicingKey);
    if (!loaded) return std::move(loaded.error);
    config.audioVoicing = std::move(loaded.voicing);
    return std::nullopt;
}

namespace {

// Backfires are switched on the running engine, not edited into it.
std::string comparable(EngineConfig config) {
    disableBackfires(config);
    return JsonEngineSerializer {}.encode(config);
}

} // namespace

EngineBaseline::EngineBaseline(const EngineConfig& config, const calibration::CalibrationDraft& calibration)
    : config_(comparable(config)) {
    auto tables = calibration::CalibrationJson::serialize(calibration);
    if (tables) calibration_ = tables.takeValue();
}

bool EngineBaseline::configDiffers(const EngineConfig& config) const {
    return comparable(config) != config_;
}

bool EngineBaseline::calibrationDiffers(const calibration::CalibrationSnapshot& snapshot) const {
    auto tables = calibration::CalibrationJson::serialize(calibration::makeDraft(snapshot));
    return !tables || tables.takeValue() != calibration_;
}

} // namespace enginelab
