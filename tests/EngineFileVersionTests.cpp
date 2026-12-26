// Engine files shared between EngineLab versions: a file loads as written,
// or the load names what it did not read, or it is refused with both
// versions named. Never a silent loss.
//
// tests/engine-files holds saved engines written by the schema-9 build (main
// at eda4347, 0.15.1 plus its unreleased work): they must read back exactly
// as written, only their header changing.

#include <enginelab/calibration/CalibrationStore.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/SavedEngines.hpp>
#include <enginelab/serialization/EngineFileVersion.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <enginelab/serialization/YamlEngineSerializer.hpp>

#include <nlohmann/json.hpp>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace enginelab;
using Json = nlohmann::json;

int failures = 0;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
        return;
    }
    std::cout << "ok: " << message << '\n';
}

[[nodiscard]] bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

[[nodiscard]] std::string joined(const std::vector<std::string>& keys) {
    std::string text;
    for (const auto& key : keys) text += (text.empty() ? "" : ", ") + key;
    return text.empty() ? "(none)" : text;
}

/** A saved engine as the application saves it, its ECU tables with it. */
[[nodiscard]] std::string encodeWithTables(const SavedEngine& engine, EngineFileFormat format) {
    calibration::CalibrationStore store;
    if (!store.publish(*engine.calibration, { 0, "saved" }).published) return {};
    return encodeEngineFile(engine.config, store.snapshot().get(), format);
}

/** A file's text with any CR removed: a checkout may have added them. */
[[nodiscard]] std::string textOf(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::erase(text, '\r');
    return text;
}

[[nodiscard]] std::string withoutTrailingNewlines(std::string text) {
    while (!text.empty() && text.back() == '\n') text.pop_back();
    return text;
}

[[nodiscard]] std::string yamlText(const YAML::Node& node) {
    YAML::Emitter out;
    out << node;
    return out.c_str();
}

struct Folder final {
    std::filesystem::path path;
    Folder() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("enginelab-file-version-" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }
    ~Folder() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

const std::string version(engineLabVersion());
const std::string newerSchema = std::to_string(currentEngineSchemaVersion + 1);

/** The JSON and the YAML an engine is written in carry schema 10 and this
    build's version, read back with no key left unread and nothing changed. */
void checkWrittenAndReadBack(const EngineConfig& config, std::string_view what) {
    const std::string name(what);
    const JsonEngineSerializer json;
    const auto jsonText = json.encode(config);
    const auto jsonTree = Json::parse(jsonText);
    require(jsonTree.at("schema_version") == currentEngineSchemaVersion && currentEngineSchemaVersion == 10
                && jsonTree.at("enginelab_version") == version,
            name + ": JSON carries schema 10 and EngineLab " + version);
    const auto fromJson = json.decode(jsonText);
    require(fromJson && fromJson.unknownKeys.empty() && fromJson.writtenBy == version,
            name + ": JSON reads back with every key read (unread: "
                + (fromJson ? joined(fromJson.unknownKeys) : fromJson.error) + ")");
    require(fromJson && json.encode(*fromJson.config) == jsonText, name + ": JSON reads back unchanged");

    const YamlEngineSerializer yaml;
    const auto yamlEncoded = yaml.encode(config);
    const auto yamlTree = YAML::Load(yamlEncoded);
    require(yamlTree["schema_version"].as<std::uint32_t>() == currentEngineSchemaVersion
                && yamlTree["enginelab_version"].as<std::string>() == version,
            name + ": YAML carries schema 10 and EngineLab " + version);
    const auto fromYaml = yaml.decode(yamlEncoded);
    require(fromYaml && fromYaml.unknownKeys.empty() && fromYaml.writtenBy == version,
            name + ": YAML reads back with every key read (unread: "
                + (fromYaml ? joined(fromYaml.unknownKeys) : fromYaml.error) + ")");
    require(fromYaml && yaml.encode(*fromYaml.config) == yamlEncoded, name + ": YAML reads back unchanged");
}

/** Every catalogue engine, and blocks written only when fitted (a nitrous
    kit, an engine brake, a measured knock limit): the decoders read every
    key the encoders write. */
void checkCatalogue(const EngineCatalogLoadResult& catalogue) {
    for (const auto& entry : catalogue.entries) checkWrittenAndReadBack(entry.config, entry.config.name);
    int nitrous = 0;
    int brake = 0;
    int knock = 0;
    for (const auto& entry : catalogue.entries) {
        auto kit = entry.config;
        kit.nitrous.fitted = true;
        if (!validateEngineConfig(kit)) {
            checkWrittenAndReadBack(kit, entry.config.name + " with nitrous");
            ++nitrous;
        }
        auto braked = entry.config;
        braked.engineBrake.fitted = true;
        if (!validateEngineConfig(braked)) {
            checkWrittenAndReadBack(braked, entry.config.name + " with an engine brake");
            ++brake;
        }
        auto limited = entry.config;
        limited.ignition.knockLimitCurve = { { 2'000.0, 18.0, 100.0 }, { 6'000.0, 30.0, 100.0 } };
        if (!validateEngineConfig(limited)) {
            checkWrittenAndReadBack(limited, entry.config.name + " with a knock limit");
            ++knock;
        }
    }
    require(nitrous > 0 && brake > 0 && knock > 0,
            "the fitted blocks were checked (" + std::to_string(nitrous) + " nitrous, " + std::to_string(brake)
                + " engine brake, " + std::to_string(knock) + " knock limit)");
}

/** A saved engine the schema-9 build wrote, in JSON: it reads with nothing
    unread or corrected, and the engine writes back as it was written, its
    header (schema 10, the version) the only change. */
void checkSchemaNineJson(const std::filesystem::path& file) {
    const auto name = file.filename().string();
    const auto text = textOf(file);
    const auto read = decodeEngineFile(text, EngineFileFormat::json, file);
    require(read.engine.has_value(), name + " loads (" + read.error + ")");
    if (!read.engine) return;
    require(read.unknownKeys.empty() && read.warnings.empty() && read.writtenBy.empty(),
            name + ": nothing unread (" + joined(read.unknownKeys) + "), nothing corrected, no writer named");
    require(read.engine->calibration.has_value(), name + ": its ECU tables load with it");
    require(read.engine->config.schemaVersion == currentEngineSchemaVersion, name + ": migrates to schema 10");
    auto expected = Json::parse(text);
    expected.erase("ecu_calibration");
    expected["schema_version"] = currentEngineSchemaVersion;
    expected["enginelab_version"] = version;
    const auto written = Json::parse(JsonEngineSerializer {}.encode(read.engine->config));
    require(written.dump(2) == expected.dump(2), name + ": the engine writes back as it was written");
}

/** The same in YAML, compared as text. */
void checkSchemaNineYaml(const std::filesystem::path& file, const std::filesystem::path& sameEngineInJson) {
    const auto name = file.filename().string();
    const auto text = textOf(file);
    const auto read = decodeEngineFile(text, EngineFileFormat::yaml, file);
    require(read.engine.has_value(), name + " loads (" + read.error + ")");
    if (!read.engine) return;
    require(read.unknownKeys.empty() && read.warnings.empty() && read.writtenBy.empty(),
            name + ": nothing unread (" + joined(read.unknownKeys) + "), nothing corrected, no writer named");
    require(read.engine->calibration.has_value(), name + ": its ECU tables load with it");
    const auto tables = text.find("\necu_calibration:");
    require(tables != std::string::npos, name + " holds its ECU tables");
    const std::string oldHeader = "schema_version: 9\n";
    require(text.starts_with(oldHeader), name + " starts with schema 9");
    const auto expected = "schema_version: 10\nenginelab_version: " + version + "\n"
        + text.substr(oldHeader.size(), tables + 1 - oldHeader.size());
    const auto written = YamlEngineSerializer {}.encode(read.engine->config);
    require(withoutTrailingNewlines(written) == withoutTrailingNewlines(expected),
            name + ": the engine writes back as it was written");
    const auto inJson = decodeEngineFile(textOf(sameEngineInJson), EngineFileFormat::json, sameEngineInJson);
    require(inJson.engine
                && JsonEngineSerializer {}.encode(inJson.engine->config)
                    == JsonEngineSerializer {}.encode(read.engine->config),
            name + " and " + sameEngineInJson.filename().string() + " load the same engine");
}

/** Keys this version does not read, at the top, in the engine, in every
    element of an array and inside a known block, are named; the rest of the
    engine loads as if they were not there. */
void checkUnknownKeys(const EngineConfig& source, const std::filesystem::path& savedFixture) {
    const std::vector<std::string> expectedKeys { "engine.cylinders[].squish_area_mm2", "engine.swirl_ratio",
                                                  "engine.transmission.launch_control", "future_block" };
    const JsonEngineSerializer json;
    const auto plain = json.decode(json.encode(source));
    require(plain && plain.unknownKeys.empty(), "the plain engine reads with every key read");
    if (!plain) return;
    const auto plainText = json.encode(*plain.config);

    auto tree = Json::parse(json.encode(source));
    tree["enginelab_version"] = "0.99.0";
    tree["future_block"] = { { "enabled", true } };
    tree["engine"]["swirl_ratio"] = 1.2;
    for (auto& cylinder : tree["engine"]["cylinders"]) cylinder["squish_area_mm2"] = 3.5;
    tree["engine"]["transmission"]["launch_control"] = true;
    const auto fromJson = json.decode(tree.dump(2));
    require(fromJson && fromJson.unknownKeys == expectedKeys,
            "JSON names the keys it does not read: " + (fromJson ? joined(fromJson.unknownKeys) : fromJson.error));
    require(fromJson && fromJson.writtenBy == "0.99.0", "JSON says which version wrote the file");
    // The keys go back where they stood; taken off, the engine is the plain one.
    const auto withoutUnread = [](const EngineDecodeResult& decoded) {
        auto config = *decoded.config;
        config.unreadSettings.clear();
        return JsonEngineSerializer {}.encode(config);
    };
    const auto keeps = [&tree](const std::string& text) {
        const auto saved = Json::parse(text);
        for (const auto& cylinder : saved["engine"]["cylinders"])
            if (cylinder.value("squish_area_mm2", 0.0) != 3.5) return false;
        return saved.contains("future_block") && saved["future_block"] == tree["future_block"]
            && saved["engine"].value("swirl_ratio", 0.0) == 1.2
            && saved["engine"]["transmission"].value("launch_control", false);
    };
    require(fromJson && withoutUnread(fromJson) == plainText, "JSON loads the rest of the engine unchanged");
    require(fromJson && keeps(json.encode(*fromJson.config)), "JSON writes back the keys it does not read");
    if (fromJson) {
        const auto again = json.decode(json.encode(*fromJson.config));
        require(again && again.unknownKeys == expectedKeys, "a second load still names them");
        // Edited since: a cylinder more, and the values of the old ones could
        // land on another; the rest stays.
        auto edited = *fromJson.config;
        edited.crankshafts.clear();
        edited.cylinders.pop_back();
        const auto shorter = Json::parse(json.encode(edited));
        require(!shorter["engine"]["cylinders"][0].contains("squish_area_mm2")
                    && shorter["engine"].value("swirl_ratio", 0.0) == 1.2,
                "an array whose length changed keeps none of its unread keys");
    }

    const YamlEngineSerializer yaml;
    auto node = YAML::Load(yaml.encode(source));
    node["enginelab_version"] = "0.99.0";
    node["future_block"]["enabled"] = true;
    node["engine"]["swirl_ratio"] = 1.2;
    for (auto cylinder : node["engine"]["cylinders"]) cylinder["squish_area_mm2"] = 3.5;
    node["engine"]["transmission"]["launch_control"] = true;
    const auto fromYaml = yaml.decode(yamlText(node));
    require(fromYaml && fromYaml.unknownKeys == expectedKeys,
            "YAML names the keys it does not read: " + (fromYaml ? joined(fromYaml.unknownKeys) : fromYaml.error));
    require(fromYaml && fromYaml.writtenBy == "0.99.0", "YAML says which version wrote the file");
    require(fromYaml && withoutUnread(fromYaml) == plainText, "YAML loads the rest of the engine unchanged");
    require(fromYaml && keeps(json.encode(*fromYaml.config)), "an engine read from YAML keeps them in JSON");
    if (fromYaml) {
        const auto again = YamlEngineSerializer {}.decode(YamlEngineSerializer {}.encode(*fromYaml.config));
        require(again && again.unknownKeys == expectedKeys && withoutUnread(again) == plainText
                    && keeps(json.encode(*again.config)),
                "YAML writes back the keys it does not read, and the same engine");
    }

    const auto notice = unknownEngineKeysNotice("0.99.0", expectedKeys);
    require(contains(notice, "EngineLab 0.99.0") && contains(notice, "(" + version + ")")
                && std::all_of(expectedKeys.begin(), expectedKeys.end(),
                               [&notice](const std::string& key) { return contains(notice, "\n  " + key); }),
            "the notice names the writer, this version and every key");
    require(unknownEngineKeysNotice("0.99.0", {}).empty(), "no keys, no notice");

    // A key 0.4 wrote and this version retired is not read either: named.
    auto retired = Json::parse(json.encode(source));
    retired["schema_version"] = 6;
    retired["engine"]["exhaust_afterfire"]["overrun_pulse_hz"] = 18.0;
    const auto fromOld = json.decode(retired.dump());
    require(fromOld && fromOld.unknownKeys == std::vector<std::string> { "engine.exhaust_afterfire.overrun_pulse_hz" },
            "a retired key of an old file is named, not dropped in silence");

    // A saved engine: its ECU tables are the file's own, never "not read".
    auto saved = Json::parse(textOf(savedFixture));
    saved["schema_version"] = currentEngineSchemaVersion;
    saved["enginelab_version"] = "0.99.0";
    saved["engine"]["swirl_ratio"] = 1.2;
    Folder folder;
    const auto file = folder.path / "shared.json";
    std::ofstream(file, std::ios::binary) << saved.dump(2);
    const auto read = readSavedEngine(file);
    require(read.engine && read.engine->calibration
                && read.unknownKeys == std::vector<std::string> { "engine.swirl_ratio" } && read.writtenBy == "0.99.0",
            "a saved engine loads with its tables and names its unread key: " + joined(read.unknownKeys));
    require(unreadKeysLine(file, read)
                == "shared.json: saved by EngineLab 0.99.0, not read by this version: engine.swirl_ratio",
            "its report line: " + unreadKeysLine(file, read));
    if (read.engine) {
        for (const auto format : { EngineFileFormat::json, EngineFileFormat::yaml }) {
            const auto text = encodeWithTables(*read.engine, format);
            const auto resaved = decodeEngineFile(text, format, file);
            require(resaved.engine && resaved.engine->calibration
                        && resaved.unknownKeys == std::vector<std::string> { "engine.swirl_ratio" },
                    "saved again with its tables, once, and its unread key: " + resaved.error);
        }
    }
    const auto loaded = loadSavedEngines(folder.path, ENGINELAB_CATALOG_ROOT);
    require(loaded.engines.size() == 1 && loaded.unreadKeys.size() == 1 && loaded.errors.empty(),
            "the engine menu loads it and reports it once");
}

/** A newer schema is refused, its message naming the writer, this version
    and the schemas this one reads, before anything else in the file can
    fail. */
void checkNewerSchemaRefused(const EngineConfig& source) {
    const auto refusalNamesBoth = [](const EngineDecodeResult& decoded, bool writerKnown) {
        return !decoded
            && contains(decoded.error, writerKnown ? "saved by EngineLab 0.99.0" : "saved by a newer EngineLab")
            && contains(decoded.error, "schema " + newerSchema)
            && contains(decoded.error, "EngineLab " + version + " reads engine file schemas 1 to "
                                           + std::to_string(currentEngineSchemaVersion))
            && contains(decoded.error, "update EngineLab");
    };
    const JsonEngineSerializer json;
    auto tree = Json::parse(json.encode(source));
    tree["schema_version"] = currentEngineSchemaVersion + 1;
    tree["enginelab_version"] = "0.99.0";
    const auto newer = json.decode(tree.dump());
    require(refusalNamesBoth(newer, true) && newer.writtenBy == "0.99.0", "JSON refuses a newer schema: " + newer.error);
    tree.erase("enginelab_version");
    const auto unsigned_ = json.decode(tree.dump());
    require(refusalNamesBoth(unsigned_, false), "JSON refuses it without a version: " + unsigned_.error);
    const Json bare { { "schema_version", currentEngineSchemaVersion + 1 }, { "enginelab_version", "0.99.0" } };
    const auto reshaped = json.decode(bare.dump());
    require(refusalNamesBoth(reshaped, true), "JSON names the versions whatever else changed: " + reshaped.error);
    tree["schema_version"] = 0;
    const auto zero = json.decode(tree.dump());
    require(!zero && contains(zero.error, "Unsupported engine file schema 0"), "schema 0: " + zero.error);

    const YamlEngineSerializer yaml;
    auto node = YAML::Load(yaml.encode(source));
    node["schema_version"] = currentEngineSchemaVersion + 1;
    node["enginelab_version"] = "0.99.0";
    const auto newerYaml = yaml.decode(yamlText(node));
    require(refusalNamesBoth(newerYaml, true), "YAML refuses a newer schema: " + newerYaml.error);
    node.remove("enginelab_version");
    const auto unsignedYaml = yaml.decode(yamlText(node));
    require(refusalNamesBoth(unsignedYaml, false), "YAML refuses it without a version: " + unsignedYaml.error);

    tree["schema_version"] = currentEngineSchemaVersion + 1;
    tree["enginelab_version"] = "0.99.0";
    const auto read = decodeEngineFile(tree.dump(), EngineFileFormat::json, "newer.json");
    require(!read.engine && read.error.starts_with("newer.json: This engine was saved by EngineLab 0.99.0"),
            "a saved engine names its file and both versions: " + read.error);
}

/** A catalogue engine as an older EngineLab shipped it, with today's shared
    parts: it loads, and saves as this version's file. */
void checkOlderSchema(const std::filesystem::path& file, std::uint32_t schema) {
    const auto name = file.filename().string();
    const auto document = YAML::Load(textOf(file));
    require(document["schema_version"].as<std::uint32_t>() == schema, name + " is of schema " + std::to_string(schema));
    const auto listed = document["engine"]["cylinders"];
    const auto cylinders = listed ? listed.size() : document["engine"]["cylinder_count"].as<std::size_t>();
    Folder root;
    std::filesystem::create_directories(root.path / "engines");
    std::filesystem::copy_file(file, root.path / "engines" / file.filename());
    std::filesystem::copy(std::filesystem::path(ENGINELAB_CATALOG_ROOT) / "parts", root.path / "parts",
                          std::filesystem::copy_options::recursive);
    const auto loaded = loadEngineCatalog(root.path);
    require(loaded.entries.size() == 1 && loaded.errors.empty() && loaded.warnings.empty(),
            name + " loads, nothing corrected (" + joined(loaded.errors) + joined(loaded.warnings) + ")");
    if (loaded.entries.size() != 1) return;
    const auto& config = loaded.entries.front().config;
    require(config.schemaVersion == currentEngineSchemaVersion
                && config.name == document["engine"]["name"].as<std::string>()
                && config.cylinders.size() == cylinders,
            name + ": the same engine, in this version's schema");
    const auto saved = JsonEngineSerializer {}.encode(config);
    const auto again = decodeEngineFile(saved, EngineFileFormat::json, "again.json");
    require(again.engine && again.unknownKeys.empty(), name + ": saved, it reads back whole (" + again.error + ")");
}

/** Every released version leaves a file it wrote: this one's too, or the
    release is not ready. It reads back, whatever version runs. */
void checkReleaseSamples(const std::filesystem::path& folder) {
    require(std::filesystem::exists(folder / ("k20a-" + version + ".json")),
            "tests/engine-files holds k20a-" + version
                + ".json (written by: EngineLabEngineFileVersionTests --write-sample tests/engine-files)");
    auto samples = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        const auto name = entry.path().filename().string();
        if (!name.starts_with("k20a-") || name.starts_with("k20a-schema") || !name.ends_with(".json")) continue;
        ++samples;
        const auto writer = name.substr(5, name.size() - 10);
        const auto read = decodeEngineFile(textOf(entry.path()), EngineFileFormat::json, entry.path());
        require(read.engine && read.engine->calibration && read.writtenBy == writer && read.unknownKeys.empty()
                    && read.warnings.empty(),
                name + ": loads whole, with its ECU tables (" + read.error + joined(read.unknownKeys) + ")");
    }
    require(samples > 0, "a release's sample was read");
}

} // namespace

int main(int argc, char** argv) {
    const auto catalogue = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(catalogue.errors.empty() && catalogue.entries.size() >= 10, "the catalogue loads");
    checkCatalogue(catalogue);

    const std::filesystem::path files(ENGINELAB_ENGINE_FILES_DIR);
    if (argc == 3 && std::string_view(argv[1]) == "--write-sample") {
        // The K20A of the schema-9 sample, tables included, as this version saves it.
        const auto source = decodeEngineFile(textOf(files / "k20a-schema9.json"), EngineFileFormat::json, "k20a");
        if (!source.engine || !source.engine->calibration) return EXIT_FAILURE;
        const auto file = std::filesystem::path(argv[2]) / ("k20a-" + version + ".json");
        std::ofstream out(file, std::ios::binary);
        out << encodeWithTables(*source.engine, EngineFileFormat::json) << '\n';
        std::cout << "wrote " << file.string() << '\n';
        return out ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    // 2, 3 and 7 never left a file in the repository.
    for (const auto schema : { 1U, 4U, 5U, 6U, 8U, 9U })
        checkOlderSchema(files / ("catalogue-schema" + std::to_string(schema) + ".yaml"), schema);
    checkReleaseSamples(files);
    checkSchemaNineJson(files / "k20a-schema9.json");
    checkSchemaNineJson(files / "rd350-schema9.json");
    checkSchemaNineYaml(files / "k20a-schema9.yaml", files / "k20a-schema9.json");

    const auto k20a = std::find_if(catalogue.entries.begin(), catalogue.entries.end(),
        [](const EngineCatalogEntry& entry) { return entry.config.name.find("K20A") != std::string::npos; });
    require(k20a != catalogue.entries.end(), "the K20A is in the catalogue");
    if (k20a != catalogue.entries.end()) {
        checkUnknownKeys(k20a->config, files / "k20a-schema9.json");
        checkNewerSchemaRefused(k20a->config);
    }
    if (failures != 0) std::cerr << failures << " check(s) failed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
