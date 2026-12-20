// Engines past the eight-path cap that audio, validation and the path editor
// held until December 2026: a designed V16 two-stroke (one expansion chamber,
// one intake circuit and one exhaust path a cylinder: 16 of each) and the
// catalogue's V12 split by the path editor into one exhaust path a cylinder.
// Each is designed or edited as a user would, saved and read back as an
// engine file, then run and heard through the offline renderer, which is the
// application's audio path. Before the caps were lifted the V16 was refused
// by validation and the V12's ninth split by the editor.
//
// An optional argument names a folder that receives each engine's file and
// its master WAV, to load and listen to in the application.
#include <enginelab/audio/OfflineAudioExporter.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/catalog/SavedEngines.hpp>
#include <enginelab/exhaust/ExhaustPathTopologyEditor.hpp>
#include <enginelab/foundation/EngineTypes.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
}

class TemporaryDirectory final {
public:
    TemporaryDirectory() {
        std::random_device device;
        path_ = std::filesystem::temp_directory_path()
            / ("enginelab-large-" + std::to_string(device()));
        std::filesystem::create_directories(path_);
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

[[nodiscard]] enginelab::EngineConfig designedV16TwoStroke() {
    enginelab::EngineSpec spec;
    spec.name = "S12 V16 two-stroke";
    spec.cycle = enginelab::EngineCycle::twoStroke;
    spec.use = enginelab::EngineUse::sportMotorcycle;
    spec.layout = enginelab::EngineLayout::vLayout;
    spec.cylinderCount = 16;
    spec.bankAngleDegrees = 45.0;
    spec.boreMm = 64.0;
    spec.strokeMm = 54.0;
    const auto designed = enginelab::designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value(), "the V16 two-stroke is designed: " + designed.error);
    return *designed.config;
}

[[nodiscard]] enginelab::EngineConfig v12OnePathPerCylinder() {
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    const auto selected = enginelab::selectSingleEngineCatalogEntry(catalog.entries, "Merlin");
    require(selected.entry != nullptr, "the catalogue's V12 is found");
    auto config = selected.entry->config;
    config.name = "S12 V12 twelve stacks";
    // Every cylinder its own path, as the path editor's "own path" does it.
    for (const auto& cylinder : std::vector(config.cylinders)) {
        const auto owner = std::find_if(config.exhaustPaths.begin(), config.exhaustPaths.end(),
            [&cylinder](const auto& path) {
                return std::find(path.cylinderIds.begin(), path.cylinderIds.end(), cylinder.id)
                    != path.cylinderIds.end();
            });
        require(owner != config.exhaustPaths.end(), "every cylinder has a path");
        if (owner->cylinderIds.size() == 1U) continue;
        const auto result = enginelab::ExhaustPathTopologyEditor::createPathFromCylinder(
            config, owner->id, cylinder.id);
        require(result.error.empty(), "the path editor gives cylinder "
            + std::to_string(cylinder.id) + " its own path: " + result.error);
    }
    return config;
}

[[nodiscard]] enginelab::EngineConfig savedAndRead(const enginelab::EngineConfig& config,
                                                    const std::filesystem::path& file) {
    const auto format = enginelab::engineFileFormatOf(file);
    const auto text = enginelab::encodeEngineFile(config, nullptr, format);
    {
        std::ofstream output(file, std::ios::binary);
        output << text;
        require(static_cast<bool>(output), "the engine file is written");
    }
    const auto read = enginelab::decodeEngineFile(text, format, file);
    require(read.engine.has_value(), "the engine file reads back: " + read.error);
    return read.engine->config;
}

void runAndHear(const enginelab::EngineConfig& engine, double rpm,
                const std::filesystem::path& outputDirectory) {
    enginelab::OfflineAudioExportRequest request;
    request.engine = engine;
    // Cranked, then governed from idle to the target and held there.
    const auto idle = std::max(300.0, engine.idleRpm);
    request.scenario = { "large-engine", {
        { .name = "crank", .durationSeconds = 1.5,
          .ignitionEnabled = true, .starterEngaged = true, .governed = false,
          .throttleStart = 0.0, .throttleEnd = 0.0, .loadStart = 0.0, .loadEnd = 0.0,
          .targetRpmStart = 0.0, .targetRpmEnd = 0.0 },
        { .name = "rise", .durationSeconds = 2.0,
          .ignitionEnabled = true, .starterEngaged = false, .governed = true,
          .throttleStart = 0.7, .throttleEnd = 0.7, .loadStart = 0.0, .loadEnd = 0.0,
          .targetRpmStart = idle, .targetRpmEnd = rpm },
        { .name = "held", .durationSeconds = 2.0,
          .ignitionEnabled = true, .starterEngaged = false, .governed = true,
          .throttleStart = 0.7, .throttleEnd = 0.7, .loadStart = 0.0, .loadEnd = 0.0,
          .targetRpmStart = rpm, .targetRpmEnd = rpm },
    } };
    request.outputDirectory = outputDirectory;
    request.assetRoot = ENGINELAB_CATALOG_ROOT;
    request.sampleRateHz = 48'000;
    request.format = enginelab::OfflineWaveFormat::float32;
    request.writeStems = false;
    request.loadAuthoredImpulseResponses = false;
    request.overwriteExistingFiles = true;
    const auto result = enginelab::exportOfflineAudio(request);
    require(result.success, engine.name + " renders: " + result.error);
    require(result.compiledExhaustTopologyActive,
        engine.name + ": the physical exhaust network carries every path");
    require(std::isfinite(result.masterPeak) && std::isfinite(result.masterRms)
            && result.masterPeak > 1.0e-3 && result.masterRms > 1.0e-4,
        engine.name + ": the master is finite and audible");
    require(result.stageSpeeds.size() == 3U, engine.name + ": every stage is reported");
    const auto settled = result.stageSpeeds.back().settledRpm;
    require(std::abs(settled - rpm) < 0.10 * rpm,
        engine.name + ": the engine runs and holds its target, settled at "
            + std::to_string(settled) + " rpm");
    require(result.droppedPressureSamples == 0 && result.droppedFiringEvents == 0,
        engine.name + ": no telemetry was dropped");
    std::cout << engine.name << ": paths=" << engine.exhaustPaths.size()
              << " intake_paths=" << engine.intakePaths.size()
              << " cylinders=" << engine.cylinders.size()
              << " settled_rpm=" << settled << " peak=" << result.masterPeak << " rms=" << result.masterRms
              << " delay_truncations=" << result.delayTruncationCount << '\n';
}

} // namespace

int main(int argc, char** argv) {
    TemporaryDirectory temporary;
    const auto keep = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path {};
    const auto folder = keep.empty() ? temporary.path() : keep;
    std::filesystem::create_directories(folder);

    const auto v16 = designedV16TwoStroke();
    require(v16.cylinders.size() == 16U && v16.exhaustPaths.size() == 16U
            && v16.intakePaths.size() == 16U,
        "the V16 two-stroke has a chamber and an intake circuit a cylinder");
    require(!enginelab::validateEngineConfig(v16).has_value(), "the V16 two-stroke validates");

    const auto v12 = v12OnePathPerCylinder();
    require(v12.cylinders.size() == 12U && v12.exhaustPaths.size() == 12U,
        "the V12 has one exhaust path a cylinder");
    const auto v12Error = enginelab::validateEngineConfig(v12);
    require(!v12Error.has_value(), "the V12 validates: " + v12Error.value_or(""));

    const auto v16Read = savedAndRead(v16, folder / "s12-v16-two-stroke.engine.json");
    const auto v12Read = savedAndRead(v12, folder / "s12-v12-twelve-stacks.engine.json");
    require(v16Read.exhaustPaths.size() == 16U && v16Read.intakePaths.size() == 16U,
        "the V16's paths survive its file");
    require(v12Read.exhaustPaths.size() == 12U, "the V12's paths survive its file");

    runAndHear(v16Read, 7'000.0, folder / "v16");
    runAndHear(v12Read, 2'400.0, folder / "v12");
    return 0;
}
