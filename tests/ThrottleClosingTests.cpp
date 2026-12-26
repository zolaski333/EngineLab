// The throttle plate's closing lag (EngineConfig::throttleClosingTimeConstantS,
// `engine.intake.throttle_closing_time_constant_s`). Unset, the plate follows
// the ECU's command both ways through a 0.1 s first-order lag: on a lift it is
// under 2 % only after 0.39 s, and the overrun fuel cut waits for that. Set,
// the plate closes through the engine's own lag, or at once (zero); opening is
// never changed. Written to a file only when set; a change is an intake edit,
// taken live.
//
// `--measure <engine> <default|instant|seconds>` (measurement only) prints an
// unloaded lift from 5,000 rpm at full throttle: the peak speed, when and how
// often the fuel is cut, and the speed and spread of the idle it falls back to.

#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/serialization/EngineEditScope.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <enginelab/serialization/YamlEngineSerializer.hpp>
#include <enginelab/simulation/DynoAbsorberController.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace {

using namespace enginelab;

int failures = 0;

void require(bool condition, const std::string& message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
}

constexpr double frameSeconds = 1.0 / 240.0;

EngineConfig catalogueEngine(const std::string& name) {
    const auto catalog = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    for (const auto& entry : catalog.entries)
        if (entry.config.name.find(name) != std::string::npos) return entry.config;
    std::cerr << "FAIL: the " << name << " is in the catalogue\n";
    std::exit(1);
}

struct Rig final {
    explicit Rig(EngineConfig engine)
        : config(std::move(engine)), exhaust(ExhaustGraph::makeForEngine(config)),
          simulator(std::make_unique<EngineSimulator>(config, ecu, physics, events, exhaust)) {
        config = simulator->config();
        ecu.initialiseCalibration(config);
    }
    EngineConfig config;
    SimpleEcuModel ecu;
    SimplifiedGasolinePhysics physics;
    FourStrokeEventGenerator events;
    ExhaustGraph exhaust;
    std::unique_ptr<EngineSimulator> simulator;

    /** Started on the starter, then left at idle until `seconds`. */
    void start(double seconds) {
        for (int frame = 0; frame < static_cast<int>(seconds / frameSeconds); ++frame) {
            EngineControls controls;
            controls.ignitionEnabled = true;
            controls.starterEngaged = frame * frameSeconds < 1.1;
            controls.throttle = frame * frameSeconds < 1.5 ? 0.2 : 0.0;
            static_cast<void>(simulator->step(frameSeconds, controls));
        }
    }
};

struct Idle final {
    double meanRpm { 0.0 };
    double stddevRpm { 0.0 };
};

/** The engine's speed over `seconds` of idle, the pedal released. */
Idle idleFor(Rig& rig, double seconds) {
    double sum = 0.0;
    double squares = 0.0;
    const auto frames = static_cast<int>(seconds / frameSeconds);
    for (int frame = 0; frame < frames; ++frame) {
        EngineControls controls;
        controls.ignitionEnabled = true;
        const auto rpm = rig.simulator->step(frameSeconds, controls).state.rpm;
        sum += rpm;
        squares += rpm * rpm;
    }
    const auto mean = sum / frames;
    return { mean, std::sqrt(std::max(0.0, squares / frames - mean * mean)) };
}

struct Lift final {
    double fromRpm { 0.0 };
    double peakRpm { 0.0 };
    /** From the lift to the first frame with the overrun fuel cut on. */
    double fuelCutSeconds { -1.0 };
    /** The plate one frame after the lift, and its 0.1 s. */
    double plateAfterOneFrame { 1.0 };
    double plateAfterTenthSecond { 1.0 };
    /** Times the overrun fuel cut came on, over the lift and the idle. */
    int fuelCuts { 0 };
    Idle idleAfter;
    bool fuelOnAtEnd { false };
};

/** Started, full throttle held at 5,000 rpm by the dyno for 3 s, then the
 *  pedal released and the absorber let go: 4 s, 3 s more to settle, then 4 s
 *  of idle read. */
Lift liftFrom5000(Rig& rig) {
    rig.start(1.5);
    DynoAbsorberController absorber(rig.config);
    absorber.reset(rig.simulator->state().rpm, rig.simulator->state().torqueNm);
    const auto spoolFrames = static_cast<int>(3.0 / frameSeconds);
    for (int frame = 0; frame < spoolFrames; ++frame) {
        EngineControls controls;
        controls.ignitionEnabled = true;
        controls.throttle = 1.0;
        controls.dynamometerTorqueNm = absorber.advance(frameSeconds, 5'000.0, rig.simulator->state()).brakeTorqueNm;
        static_cast<void>(rig.simulator->step(frameSeconds, controls));
    }
    Lift result;
    result.fromRpm = rig.simulator->state().rpm;
    const auto liftFrames = static_cast<int>(7.0 / frameSeconds);
    auto cut = false;
    for (int frame = 0; frame < liftFrames; ++frame) {
        EngineControls controls;
        controls.ignitionEnabled = true;
        const auto& state = rig.simulator->step(frameSeconds, controls).state;
        const auto seconds = (frame + 1) * frameSeconds;
        result.peakRpm = std::max(result.peakRpm, state.rpm);
        if (frame == 0) result.plateAfterOneFrame = state.throttle;
        if (frame + 1 == static_cast<int>(std::lround(0.1 / frameSeconds))) result.plateAfterTenthSecond = state.throttle;
        if (result.fuelCutSeconds < 0.0 && state.ecuDecelerationFuelCutActive) result.fuelCutSeconds = seconds;
        if (state.ecuDecelerationFuelCutActive && !cut) ++result.fuelCuts;
        cut = state.ecuDecelerationFuelCutActive;
    }
    result.idleAfter = idleFor(rig, 4.0);
    if (rig.simulator->state().ecuDecelerationFuelCutActive && !cut) ++result.fuelCuts;
    result.fuelOnAtEnd = !rig.simulator->state().ecuDecelerationFuelCutActive && rig.simulator->state().rpm > 300.0;
    return result;
}

void print(const std::string& name, const Lift& lift) {
    std::cout << name << ": lift from " << lift.fromRpm << " rpm, peak " << lift.peakRpm << " rpm, fuel cut at "
              << lift.fuelCutSeconds << " s, plate " << lift.plateAfterOneFrame << " after a frame, "
              << lift.plateAfterTenthSecond << " at 0.1 s; fuel cut " << lift.fuelCuts << " time(s); idle after " << lift.idleAfter.meanRpm << " rpm (sd "
              << lift.idleAfter.stddevRpm << "), fuel on at the end " << lift.fuelOnAtEnd << std::endl;
}

/** Saved only when set, in both formats, and read back as written. */
void theFileCarriesItOnlyWhenSet() {
    auto config = catalogueEngine("Audi I5");
    require(!config.throttleClosingTimeConstantS, "a catalogue engine leaves the closing time unset");
    const JsonEngineSerializer json;
    const YamlEngineSerializer yaml;
    const std::string key = "throttle_closing_time_constant_s";
    require(json.encode(config).find(key) == std::string::npos, "unset, the JSON file does not carry it");
    require(yaml.encode(config).find(key) == std::string::npos, "unset, the YAML file does not carry it");
    for (const auto value : { 0.0, 0.05 }) {
        config.throttleClosingTimeConstantS = value;
        const auto fromJson = json.decode(json.encode(config));
        require(fromJson.config && fromJson.config->throttleClosingTimeConstantS
                    && *fromJson.config->throttleClosingTimeConstantS == value && fromJson.unknownKeys.empty(),
                "the JSON file reads back a closing time of " + std::to_string(value) + " s");
        const auto fromYaml = yaml.decode(yaml.encode(config));
        require(fromYaml.config && fromYaml.config->throttleClosingTimeConstantS
                    && *fromYaml.config->throttleClosingTimeConstantS == value,
                "the YAML file reads back a closing time of " + std::to_string(value) + " s");
    }
    config.throttleClosingTimeConstantS = 3.0;
    require(validateEngineConfig(config).has_value(), "a 3 s closing lag is refused (0 to 2 s)");
}

/** A closing time alone is an intake edit, taken live. */
void aChangeIsAnIntakeEdit() {
    const auto running = catalogueEngine("Audi I5");
    auto edited = running;
    edited.throttleClosingTimeConstantS = 0.0;
    const auto scope = engineEditScope(running, edited);
    require(scope.intake && !scope.other, "a closing time alone is an intake edit, not a restart");
}

/** The opening lag's own file key, live edit and effect: a blip opens the
 *  plate at once, slower than the default, or as today. */
void theOpeningHasItsOwnLag() {
    auto config = catalogueEngine("Audi I5");
    require(!config.throttleOpeningTimeConstantS, "a catalogue engine leaves the opening time unset");
    const JsonEngineSerializer json;
    const YamlEngineSerializer yaml;
    require(json.encode(config).find("throttle_opening_time_constant_s") == std::string::npos,
            "unset, the file does not carry the opening time");
    const auto running = config;
    config.throttleOpeningTimeConstantS = 0.4;
    const auto fromJson = json.decode(json.encode(config));
    const auto fromYaml = yaml.decode(yaml.encode(config));
    require(fromJson.config && fromJson.config->throttleOpeningTimeConstantS == 0.4 && fromJson.unknownKeys.empty()
                && fromYaml.config && fromYaml.config->throttleOpeningTimeConstantS == 0.4,
            "both formats read back the opening time");
    const auto scope = engineEditScope(running, config);
    require(scope.intake && !scope.other, "an opening time alone is an intake edit, not a restart");
    const auto plateAfterTenthSecond = [&running](std::optional<double> lag) {
        auto engine = running;
        engine.throttleOpeningTimeConstantS = lag;
        auto rig = std::make_unique<Rig>(engine);
        rig->start(2.0);
        double plate = 0.0;
        for (int frame = 0; frame < 24; ++frame) {
            EngineControls controls;
            controls.ignitionEnabled = true;
            controls.throttle = 1.0;
            plate = rig->simulator->step(frameSeconds, controls).state.throttle;
        }
        return plate;
    };
    const auto today = plateAfterTenthSecond(std::nullopt);
    const auto instant = plateAfterTenthSecond(0.0);
    const auto slow = plateAfterTenthSecond(0.4);
    std::cout << "plate 0.1 s after the pedal goes down: " << today << " by default, " << instant << " instant, "
              << slow << " at 0.4 s\n";
    require(today > 0.60 && today < 0.70, "unset, the plate is 63 % open after 0.1 s");
    require(instant > 0.99, "instant, it is open at once");
    require(slow > 0.18 && slow < 0.30, "at 0.4 s it is under a third open");
}

/** Instant, the plate is shut on the first frame of a lift and the fuel is
 *  cut within a few frames; unset, the 0.1 s lag of today. Each engine falls
 *  back to an idle with its fuel on. */
void theLiftFollowsTheSetting() {
    auto unset = catalogueEngine("Audi I5");
    auto instant = unset;
    instant.throttleClosingTimeConstantS = 0.0;
    auto rig = std::make_unique<Rig>(unset);
    const auto before = liftFrom5000(*rig);
    rig = std::make_unique<Rig>(instant);
    const auto shut = liftFrom5000(*rig);
    print("I5 unset", before);
    print("I5 instant", shut);
    // The default's first-order lag: 1 - exp(-0.1 / 0.1) of the way in 0.1 s.
    require(before.plateAfterTenthSecond > 0.30 && before.plateAfterTenthSecond < 0.40,
            "unset, the plate is still about 37 % open 0.1 s after the lift");
    require(before.fuelCutSeconds > 0.35, "unset, the fuel is cut only once the plate is under 2 % (0.39 s)");
    require(shut.plateAfterOneFrame < 0.02, "instant, the plate is shut after one frame");
    require(shut.fuelCutSeconds > 0.0 && shut.fuelCutSeconds < 0.05, "instant, the fuel is cut within 50 ms");
    require(shut.peakRpm < before.peakRpm - 300.0, "instant, the lift overshoots at least 300 rpm less");
    require(before.fuelOnAtEnd && shut.fuelOnAtEnd, "both fall back to idle with their fuel on");
    require(before.fuelCuts == 1 && shut.fuelCuts == 1, "each cuts its fuel once, on the overrun, and resumes");
    require(std::abs(shut.idleAfter.meanRpm - before.idleAfter.meanRpm) < 50.0,
            "instant, the idle after the lift is within 50 rpm of the default's");
    require(shut.idleAfter.stddevRpm < before.idleAfter.stddevRpm + 10.0,
            "instant, the idle after the lift spreads no more than the default's");
}

int measure(const std::string& engine, const std::string& setting) {
    auto config = catalogueEngine(engine);
    if (setting == "instant") config.throttleClosingTimeConstantS = 0.0;
    else if (setting != "default") config.throttleClosingTimeConstantS = std::atof(setting.c_str());
    auto rig = std::make_unique<Rig>(config);
    print(engine + " " + setting, liftFrom5000(*rig));
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 3 && std::string_view(argv[1]) == "--measure") return measure(argv[2], argv[3]);
    theFileCarriesItOnlyWhenSet();
    aChangeIsAnIntakeEdit();
    theOpeningHasItsOwnLag();
    theLiftFollowsTheSetting();
    if (failures > 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "throttle closing time: all checks passed\n";
    return 0;
}
