// Every off-by-default switch of an engine file has an entry in
// enginelab::offByDefaultFeatures (OffByDefaultFeatures.hpp), the list the
// app's "Features off by default" window shows.
//
// What counts as a switch: across the catalogue's engine files, (a) every
// boolean written false somewhere, and (b) every key the decoder asks for
// that the encoder leaves out (a block written only once it is fitted, such
// as `engine.nitrous`). Each must be either a listed feature's key, under a
// listed block, or one of the design choices below with its reason. A new
// off-by-default option fails here until it is listed, or named a choice.

#include "EngineKeyTracking.hpp"

#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/foundation/OffByDefaultFeatures.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {
using namespace enginelab;
using Json = nlohmann::json;

int failures = 0;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

/** Engine-file keys that are off on some engine but are how the engine is
 *  built, not a feature it gains: each with the reason it is not listed. */
struct DesignChoice final {
    std::string_view key;
    std::string_view reason;
};

constexpr DesignChoice designChoices[] {
    { "engine.forced_induction.enabled", "natural aspiration or a compressor: the engine's induction" },
    { "engine.intake.carburettor.enabled", "the fuel system, chosen in New engine" },
    { "engine.intake_paths[].geometry.carburettor.enabled", "the fuel system, chosen in New engine" },
    { "engine.intake.carburettor.fixed_venturi", "a carburettor's kind (slide or fixed venturi)" },
    { "engine.intake_paths[].geometry.carburettor.fixed_venturi", "a carburettor's kind" },
    { "engine.intake.pod_filter", "the air intake's style, chosen in New engine" },
    { "engine.intake_paths[].geometry.pod_filter", "the air intake's style" },
    { "engine.thermal.engine_driven_fan", "an air-cooled engine's blower" },
    { "engine.thermal.liquid_cooled", "liquid or air cooling" },
    { "engine.transmission.centrifugal_clutch", "a CVT's start clutch kind (a scooter's)" },
    { "engine.transmission.auto_blipper", "the gearbox's shift style" },
    { "engine.transmission.variator_cruise_rpm", "a CVT's held speed typed in; absent, from idle and limit" },
    { "engine.transmission.variator_full_throttle_rpm", "a CVT's held speed typed in; absent, from the limit" },
    { "engine.transmission.variator_roller_mass_g", "a scooter's rollers typed in; absent, sized for the engine" },
    { "engine.transmission.variator_spring_force_ratio", "a scooter's rear spring against the fitted one" },
    { "engine.starter_free_speed_rpm", "the starter's speed typed in; absent, 760 rpm" },
    { "engine.camshafts.exhaust_port_diameter_mm", "a port size typed in; absent, derived from the valves" },
    { "engine.banks[].camshafts.exhaust_port_diameter_mm", "a port size typed in; absent, derived" },
    { "engine.camshafts.exhaust_port_head_area_fraction", "a port size typed in; absent, derived" },
    { "engine.banks[].camshafts.exhaust_port_head_area_fraction", "a port size typed in; absent, derived" },
    { "engine.exhaust_paths[].graph.connections[].from_port", "a connection's port, written when not the default" },
    { "engine.exhaust_paths[].graph.connections[].to_port", "a connection's port, written when not the default" },
    { "engine.two_stroke", "a two-stroke's ports: the engine's cycle" },
    { "engine.two_stroke.intake", "where a two-stroke's carburettor delivers (reed or cylinder port)" },
    { "engine.two_stroke.intake_port_open_deg_btdc", "a cylinder-port intake's timing" },
    { "engine.two_stroke.intake_port_width_mm", "a cylinder-port intake's width" },
    { "engine.two_stroke.intake_port_reed", "a cylinder-port intake with or without a reed" },
    { "engine.two_stroke.power_valve_opening_start_rpm", "part of the power valve (listed)" },
    { "engine.two_stroke.power_valve_fully_open_rpm", "part of the power valve (listed)" },
    { "engine.rotary", "a rotary's rotors: the engine's cycle" },
    { "engine.forced_induction.unit_sizes", "turbocharger sizes, all 1 by default: not on or off" },
    { "engine.ignition.knock_limit_curve", "a measured knock limit, written by the designer" },
    { "engine.vehicle.driven_axle_brake_fraction", "a brake split typed in; 0, derived from the weight" },
};

[[nodiscard]] std::string parentOf(const std::string& path) {
    const auto dot = path.rfind('.');
    return dot == std::string::npos ? std::string() : path.substr(0, dot);
}

[[nodiscard]] std::string leafOf(const std::string& path) {
    const auto dot = path.rfind('.');
    return dot == std::string::npos ? path : path.substr(dot + 1);
}

[[nodiscard]] std::set<std::string> listedEngineKeys() {
    std::set<std::string> keys;
    for (const auto& feature : offByDefaultFeatures)
        if (feature.kind == FeatureSwitch::engineFile)
            for (const auto key : feature.keys)
                if (!key.empty()) keys.emplace(key);
    return keys;
}

/** A listed key, a key under a listed block, or a design choice. */
[[nodiscard]] bool classified(const std::string& path, const std::set<std::string>& listed) {
    for (auto prefix = path; !prefix.empty(); prefix = parentOf(prefix)) {
        if (listed.contains(prefix)) return true;
        // "engine.two_stroke.exhaust_windows[]" lies under the listed
        // "engine.two_stroke.exhaust_windows".
        if (prefix.ends_with("[]") && listed.contains(prefix.substr(0, prefix.size() - 2))) return true;
    }
    return std::any_of(std::begin(designChoices), std::end(designChoices),
                       [&path](const DesignChoice& choice) { return choice.key == path; });
}

/** The document's objects by path (`[]` for every element), each with its
 *  keys, and its boolean leaves written false. */
void walk(const Json& node, const std::string& path, std::map<std::string, std::set<std::string>>& objects,
          std::set<std::string>& falseLeaves) {
    if (node.is_object()) {
        auto& keys = objects[path];
        for (const auto& [key, value] : node.items()) {
            keys.insert(key);
            walk(value, path.empty() ? key : path + "." + key, objects, falseLeaves);
        }
    } else if (node.is_array()) {
        for (const auto& element : node) walk(element, path + "[]", objects, falseLeaves);
    } else if (node.is_boolean() && !node.get<bool>()) {
        falseLeaves.insert(path);
    }
}

/** The leaf of `path` in `document`, if every step is there (the first
 *  element of an array stands for all). */
[[nodiscard]] const Json* find(const Json& document, const std::string& path) {
    const Json* node = &document;
    std::string rest = path;
    while (!rest.empty()) {
        const auto dot = rest.find('.');
        auto step = rest.substr(0, dot);
        rest = dot == std::string::npos ? std::string() : rest.substr(dot + 1);
        const auto each = step.ends_with("[]");
        if (each) step.resize(step.size() - 2);
        if (!node->is_object() || !node->contains(step)) return nullptr;
        node = &node->at(step);
        if (each) {
            if (!node->is_array() || node->empty()) return nullptr;
            node = &node->front();
        }
    }
    return node;
}

void checkEveryEngineSwitchIsListed(const EngineCatalogLoadResult& catalog) {
    const auto listed = listedEngineKeys();
    std::set<std::string> unlisted;
    std::set<std::string> candidates;
    std::map<std::string, std::set<std::string>> requested;
    for (const auto& entry : catalog.entries) {
        const auto document = Json::parse(JsonEngineSerializer {}.encode(entry.config));
        std::map<std::string, std::set<std::string>> objects;
        std::set<std::string> falseLeaves;
        walk(document, {}, objects, falseLeaves);
        for (const auto& leaf : falseLeaves) {
            candidates.insert(leaf);
            if (!classified(leaf, listed)) unlisted.insert(leaf);
        }

        const auto vocabulary = detail::engineKeyVocabulary(entry.config);
        require(!vocabulary.empty(), entry.config.name + " round-trips through the JSON decoder");
        for (const auto& [object, keys] : vocabulary) {
            if (!object.starts_with("engine")) continue;
            for (const auto& key : keys) {
                requested[object].insert(key);
                if (objects[object].contains(key)) continue;
                const auto path = object + "." + key;
                candidates.insert(path);
                if (!classified(path, listed)) unlisted.insert(path);
            }
        }
    }
    for (const auto& path : unlisted)
        require(false, "an engine-file switch off on a catalogue engine has no entry in offByDefaultFeatures "
                       "and is not a design choice: " + path);

    // Every listed key is one the decoder reads, down to the first object no
    // catalogue engine writes (a two-stroke's windows, an exhaust network's
    // components): a misspelt key would never turn anything on.
    for (const auto& key : listed) {
        auto known = false;
        auto reached = false;
        for (auto object = parentOf(key), leaf = leafOf(key); !object.empty();
             leaf = leafOf(object), object = parentOf(object)) {
            const auto found = requested.find(object);
            if (found == requested.end()) continue;
            reached = true;
            known = found->second.contains(leaf.ends_with("[]") ? leaf.substr(0, leaf.size() - 2) : leaf);
            break;
        }
        require(reached && known, "the listed key " + key + " is one the engine decoder reads");
    }
    for (const auto& choice : designChoices) {
        require(!listed.contains(std::string(choice.key)),
                "a design choice is not also a listed feature: " + std::string(choice.key));
        require(candidates.contains(std::string(choice.key)),
                "a design choice is still off or absent on some catalogue engine: " + std::string(choice.key));
    }
}

void checkOffOnANewEngine() {
    // A new engine is EngineConfig{}: every listed boolean is false or absent.
    const auto document = Json::parse(JsonEngineSerializer {}.encode(EngineConfig {}));
    for (const auto& feature : offByDefaultFeatures) {
        if (feature.kind != FeatureSwitch::engineFile) continue;
        for (const auto key : feature.keys) {
            if (key.empty()) continue;
            const auto* value = find(document, std::string(key));
            require(value == nullptr || (value->is_boolean() && !value->get<bool>())
                        || (value->is_number() && value->get<double>() == 0.0),
                    std::string(feature.name) + " is off on a new engine (" + std::string(key) + ")");
        }
    }
}

void checkEcuSwitches(const EngineCatalogLoadResult& catalog) {
    const std::string_view known[] { calibration::keys::launchLimit, calibration::keys::overboostCut,
                                     calibration::keys::antiLagEnabled };
    auto ecuEntries = 0;
    for (const auto& feature : offByDefaultFeatures) {
        if (feature.kind != FeatureSwitch::ecuTable) continue;
        ++ecuEntries;
        require(std::find(std::begin(known), std::end(known), feature.keys[0]) != std::end(known),
                std::string(feature.name) + " names an ECU key: " + std::string(feature.keys[0]));
        // Off in every catalogue engine's default tables.
        for (const auto& entry : catalog.entries) {
            const auto draft = calibration::makeDefaultEcuCalibration(entry.config);
            const auto* found = draft.find(feature.keys[0]);
            const auto* scalar = found != nullptr ? std::get_if<calibration::ScalarCalibration>(found) : nullptr;
            require(found == nullptr || (scalar != nullptr && scalar->value == 0.0),
                    std::string(feature.name) + " is off in " + entry.config.name + "'s default ECU tables");
        }
    }
    require(ecuEntries == static_cast<int>(std::size(known)), "every ECU switch that is off by default is listed");
}

void checkEntries() {
    std::set<std::string_view> names;
    for (const auto& feature : offByDefaultFeatures) {
        const auto what = std::string(feature.name);
        require(names.insert(feature.name).second, "one entry per feature: " + what);
        require(!feature.description.empty() && feature.description.find('\n') == std::string_view::npos,
                what + " has a one-line description");
        require(!feature.whereOn.empty(), what + " says where it is turned on");
        require(!feature.cost.empty(), what + " gives its cost");
        require(feature.costSource == "not measured"
                    || (feature.costSource.starts_with("journal 2026-") && feature.costSource.size() >= 18),
                what + " dates its cost from the journal, or says it is not measured");
        require(!feature.keys[0].empty(), what + " names its switch");
    }
}

} // namespace

int main() {
    const auto catalog = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(catalog.entries.size() >= 10, "the catalogue loads");
    checkEntries();
    checkEveryEngineSwitchIsListed(catalog);
    checkOffOnANewEngine();
    checkEcuSwitches(catalog);
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "Off-by-default features: " << offByDefaultFeatures.size() << " listed, every engine switch covered PASS\n";
    return 0;
}
