#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/foundation/PathText.hpp>
#include <enginelab/foundation/TwoStrokePorts.hpp>
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <optional>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

namespace enginelab {
namespace {
[[nodiscard]] std::uint8_t decodeOptionalCrossoverPort(
    const YAML::Node& object, const char* key) {
    const auto encoded = object[key];
    if (!encoded) return unspecifiedExhaustComponentPort;
    const auto value = encoded.as<unsigned>();
    // 0 and 1 are a crossover's ports, 2 a merge's or a splitter's side
    // branch (an H-pipe's balance pipe); validation says which fits where.
    if (value > exhaustSideBranchPort)
        throw std::invalid_argument(
            std::string("Exhaust port must be 0, 1 or 2 (a side branch): ") + key);
    return static_cast<std::uint8_t>(value);
}
[[nodiscard]] ExhaustAfterfireStrategy decodeAfterfireStrategy(
    std::string_view value) {
    // The anti-lag and chopped-fuel strategies were removed: files that still
    // name them read as a clean fuel cut.
    if (value == "clean_dfco" || value == "continuous_anti_lag"
        || value == "discrete_afterfire")
        return ExhaustAfterfireStrategy::cleanDfco;
    if (value == "late_spark_overrun")
        return ExhaustAfterfireStrategy::lateSparkOverrun;
    throw std::invalid_argument(
        "Unknown exhaust afterfire strategy: " + std::string(value));
}

[[nodiscard]] ExhaustComponentConfig exhaustComponent(
    std::uint32_t id, ExhaustComponentType type, double lengthMm,
    double diameterMm) {
    ExhaustComponentConfig component;
    component.id = id;
    component.type = type;
    component.lengthMm = lengthMm;
    component.diameterMm = diameterMm;
    return component;
}

/** Compile catalogue scalar hardware into a component DAG once at load time.
 * This is a canonical representation, not the old reduced audio fallback: the
 * same graph is subsequently consumed by gas dynamics, acoustics, the editor
 * and exported snapshots. */
void compileCatalogueExhaustPath(ExhaustPathConfig& path,
                                 std::string_view presetKey,
                                 std::size_t facesPerPort = 1) {
    if (path.network || path.cylinderIds.empty()) return;
    const auto& geometry = path.geometry;
    ExhaustNetworkConfig network;
    const auto primaryLength = std::max(20.0, geometry.primaryLengthMm);
    const auto primaryDiameter = std::max(10.0, geometry.primaryDiameterMm);
    const auto collectorDiameter = std::max(
        primaryDiameter, geometry.collectorDiameterMm);
    const auto addConnection = [&network](std::uint32_t from,
                                          std::uint32_t to) {
        network.connections.push_back({ from, to });
    };

    if (presetKey == "aircraft_manifold") {
        // Short independent ejector stacks: no atmosphere-side merge, no
        // invented 450 mm muffler. All outlets may share an audio bus while
        // remaining disconnected physical terminals in the global network.
        for (std::size_t index = 0; index < path.cylinderIds.size(); ++index) {
            const auto outletId = static_cast<std::uint32_t>(500 + index);
            auto outlet = exhaustComponent(outletId,
                // An ejector stack is itself the terminal duct. Representing
                // it as a pipe followed by a second outlet duct doubled every
                // stack's cells and interfaces while adding no geometry. The
                // inlet diameter carries the tube; outletDiameterMm carries
                // the authored open lip/taper on that same 150 mm element.
                ExhaustComponentType::outlet,
                primaryLength, primaryDiameter);
            outlet.outletDiameterMm = std::max(
                primaryDiameter, geometry.outletDiameterMm);
            outlet.dischargeCoefficient =
                geometry.outletDischargeCoefficient;
            outlet.acousticPositionM = path.acousticPositionM;
            outlet.acousticPositionM.x += 0.055
                * (static_cast<double>(index)
                    - 0.5 * static_cast<double>(path.cylinderIds.size() - 1));
            outlet.acousticAxis = path.acousticAxis;
            outlet.acousticTermination = path.acousticTermination;
            network.components.push_back(outlet);
            network.cylinderConnections.push_back({
                path.cylinderIds[index], outletId });
        }
        path.network = std::move(network);
        return;
    }

    std::vector<std::uint32_t> primaryIds;
    primaryIds.reserve(path.cylinderIds.size());
    for (std::size_t first = 0; first < path.cylinderIds.size(); first += facesPerPort) {
        const auto id = static_cast<std::uint32_t>(100 + primaryIds.size());
        network.components.push_back(exhaustComponent(
            id, ExhaustComponentType::pipe,
            primaryLength, primaryDiameter));
        if (facesPerPort == 1) {
            network.cylinderConnections.push_back({ path.cylinderIds[first], id });
        } else {
            // A rotor's faces open in turn onto one port: its passage, a
            // merge of the primary's bore 2.5 bores long (as the designer's).
            const auto passageId = static_cast<std::uint32_t>(800 + primaryIds.size());
            auto passage = exhaustComponent(passageId, ExhaustComponentType::merge, 0.0, primaryDiameter);
            passage.volumeLitres = std::numbers::pi * 0.25 * primaryDiameter * primaryDiameter
                * 2.5 * primaryDiameter * 1.0e-6;
            network.components.push_back(passage);
            for (auto face = first; face < std::min(path.cylinderIds.size(), first + facesPerPort); ++face)
                network.cylinderConnections.push_back({ path.cylinderIds[face], passageId });
            addConnection(passageId, id);
        }
        primaryIds.push_back(id);
    }

    auto terminalComponent = std::uint32_t {};
    if (presetKey == "motorcycle_4_2_1"
        && primaryIds.size() == 4) {
        const auto secondaryDiameter = std::min(collectorDiameter,
            primaryDiameter * 1.28);
        // A conventional inline-four 4-2-1 pairs the two outside cylinders
        // (1+4) and the two inside cylinders (2+3). Pairing adjacent entries
        // made consecutive firing pulses collide in one secondary and erased
        // the alternating collector signature the layout is chosen for.
        constexpr std::array<std::array<std::size_t, 2>, 2> pairs {{
            {{ 0, 3 }}, {{ 1, 2 }}
        }};
        for (std::size_t pair = 0; pair < pairs.size(); ++pair) {
            const auto mergeId = static_cast<std::uint32_t>(200 + pair);
            auto merge = exhaustComponent(mergeId,
                ExhaustComponentType::merge, 90.0, secondaryDiameter);
            merge.volumeLitres = 0.20;
            network.components.push_back(merge);
            const auto secondaryId = static_cast<std::uint32_t>(300 + pair);
            network.components.push_back(exhaustComponent(secondaryId,
                ExhaustComponentType::pipe,
                primaryLength * 0.42, secondaryDiameter));
            addConnection(primaryIds[pairs[pair][0]], mergeId);
            addConnection(primaryIds[pairs[pair][1]], mergeId);
            addConnection(mergeId, secondaryId);
        }
        auto merge = exhaustComponent(400,
            ExhaustComponentType::merge, 130.0, collectorDiameter);
        // Zero (no authored body): what the merge's trunk sweeps.
        merge.volumeLitres = geometry.collectorVolumeLitres > 0.0
            ? std::max(0.20, geometry.collectorVolumeLitres) : 0.0;
        network.components.push_back(merge);
        addConnection(300, 400);
        addConnection(301, 400);
        terminalComponent = 400;
    } else if (primaryIds.size() == 1) {
        terminalComponent = primaryIds.front();
    } else {
        auto merge = exhaustComponent(200,
            ExhaustComponentType::merge,
            std::max(120.0, primaryLength * 0.35), collectorDiameter);
        merge.volumeLitres = geometry.collectorVolumeLitres > 0.0
            ? std::max(0.05, geometry.collectorVolumeLitres) : 0.0;
        network.components.push_back(merge);
        for (const auto primaryId : primaryIds)
            addConnection(primaryId, 200);
        terminalComponent = 200;
    }

    if (geometry.midpipeLengthMm > 0.0) {
        const auto midpipeId = std::uint32_t { 500 };
        const auto upstreamDiameter = primaryIds.size() == 1
            ? primaryDiameter : collectorDiameter;
        network.components.push_back(exhaustComponent(midpipeId,
            ExhaustComponentType::pipe, geometry.midpipeLengthMm,
            geometry.midpipeDiameterMm > 0.0
                ? geometry.midpipeDiameterMm : upstreamDiameter));
        addConnection(terminalComponent, midpipeId);
        terminalComponent = midpipeId;
    }

    const auto chamberConfigured =
        geometry.mufflerChamberDiameterMm > 1.0
        && geometry.mufflerChamberLengthMm > 1.0;
    const auto downstreamId = std::uint32_t { 600 };
    if (chamberConfigured) {
        auto muffler = exhaustComponent(downstreamId,
            ExhaustComponentType::muffler,
            geometry.mufflerChamberLengthMm, collectorDiameter);
        const auto radiusM = geometry.mufflerChamberDiameterMm * 0.0005;
        muffler.volumeLitres = std::numbers::pi * radiusM * radiusM
            * geometry.mufflerChamberLengthMm;
        muffler.restriction = geometry.mufflerRestriction;
        muffler.packingFlowResistivityPaSPerM2 =
            geometry.mufflerPackingFlowResistivityPaSPerM2;
        muffler.packingThicknessMm =
            geometry.mufflerPackingThicknessMm;
        muffler.perforatedOpenAreaRatio =
            geometry.mufflerPerforatedOpenAreaRatio;
        network.components.push_back(muffler);
    } else {
        network.components.push_back(exhaustComponent(downstreamId,
            ExhaustComponentType::pipe,
            std::max(100.0, primaryLength * 0.28), collectorDiameter));
    }
    addConnection(terminalComponent, downstreamId);

    auto outlet = exhaustComponent(700, ExhaustComponentType::outlet,
        // Boundary-only opening: the layout derives its minimum physically
        // resolvable terminal cell. An explicitly authored tailpipe remains a
        // pipe component upstream and keeps its real length.
        0.0, std::max(10.0, geometry.outletDiameterMm));
    outlet.dischargeCoefficient = geometry.outletDischargeCoefficient;
    outlet.acousticPositionM = path.acousticPositionM;
    outlet.acousticAxis = path.acousticAxis;
    outlet.acousticTermination = path.acousticTermination;
    network.components.push_back(outlet);
    addConnection(downstreamId, 700);
    path.network = std::move(network);
}

template <typename T>
void assignIfPresent(const YAML::Node& node, const char* key, T& value) {
    if (node && node[key]) value = node[key].as<T>();
}

void assignCarburettor(const YAML::Node& intake, CarburettorConfig& carburettor) {
    const auto node = intake["carburettor"];
    if (!node) return;
    assignIfPresent(node, "enabled", carburettor.enabled);
    assignIfPresent(node, "venturi_diameter_mm", carburettor.venturiDiameterMm);
    assignIfPresent(node, "main_jet_flow_number", carburettor.mainJetFlowNumber);
    assignIfPresent(node, "pilot_jet_flow_number", carburettor.pilotJetFlowNumber);
    assignIfPresent(node, "pilot_circuit_factor", carburettor.pilotCircuitFactor);
    assignIfPresent(node, "needle_clip_position", carburettor.needleClipPosition);
    assignIfPresent(node, "fixed_venturi", carburettor.fixedVenturi);
    assignIfPresent(node, "air_screw_turns", carburettor.airScrewTurns);
    assignIfPresent(node, "idle_screw_turns", carburettor.idleScrewTurns);
    assignIfPresent(node, "jet_lift_mm", carburettor.jetLiftMm);
    assignIfPresent(node, "jet_discharge_coefficient", carburettor.jetDischargeCoefficient);
    assignIfPresent(node, "wall_film_fraction", carburettor.wallFilmFraction);
    assignIfPresent(node, "wall_film_time_constant_s", carburettor.wallFilmTimeConstantSeconds);
    assignIfPresent(node, "accelerator_pump_stroke_cc", carburettor.acceleratorPumpStrokeCc);
    assignIfPresent(node, "accelerator_pump_time_constant_s", carburettor.acceleratorPumpTimeConstantSeconds);
    assignIfPresent(node, "starter_jet_flow_number", carburettor.starterJetFlowNumber);
}

[[nodiscard]] AcousticPoint3M decodePoint(
    const YAML::Node& node, AcousticPoint3M fallback = {}) {
    return { node["x"].as<double>(fallback.x), node["y"].as<double>(fallback.y),
        node["z"].as<double>(fallback.z) };
}

[[nodiscard]] EngineLayout parseLayout(const std::string& value) {
    if (value == "inline") return EngineLayout::inlineLayout;
    if (value == "v") return EngineLayout::vLayout;
    if (value == "flat") return EngineLayout::flat;
    if (value == "radial") return EngineLayout::radial;
    if (value == "custom") return EngineLayout::custom;
    throw std::runtime_error("Unknown engine layout: " + value);
}

[[nodiscard]] std::string voicingFileKey(std::string_view value) {
    std::string result;
    result.reserve(value.size());
    auto previousSeparator = false;
    for (const auto character : value) {
        const auto byte = static_cast<unsigned char>(character);
        if (std::isalnum(byte)) {
            result.push_back(static_cast<char>(std::tolower(byte)));
            previousSeparator = false;
        } else if (!previousSeparator && !result.empty()) {
            result.push_back('_');
            previousSeparator = true;
        }
    }
    while (!result.empty() && result.back() == '_') result.pop_back();
    return result;
}

void requireKnownKeys(const YAML::Node& node,
                      const std::set<std::string>& allowed,
                      std::string_view context) {
    if (!node || !node.IsMap())
        throw std::runtime_error(std::string(context) + " must be a map");
    for (const auto& item : node) {
        const auto key = item.first.as<std::string>();
        if (!allowed.contains(key))
            throw std::runtime_error(std::string(context)
                + ": unknown key `" + key + "`");
    }
}

void assignVoicingNumber(const YAML::Node& node, const char* key,
                         double minimum, double maximum, double& destination) {
    if (!node[key]) return;
    const auto value = node[key].as<double>();
    if (!std::isfinite(value) || value < minimum || value > maximum)
        throw std::runtime_error(std::string("voicing.") + key
            + " must be finite and in [" + std::to_string(minimum)
            + ", " + std::to_string(maximum) + "]");
    destination = value;
}

/** `YAML::LoadFile` takes a narrow name, which cannot spell every folder on
 *  Windows: the file is opened by its path instead. */
[[nodiscard]] YAML::Node loadYamlFile(const std::filesystem::path& file) {
    std::ifstream input(file);
    if (!input) throw YAML::BadFile(pathText(file));
    return YAML::Load(input);
}

void applyVoicingFile(const std::filesystem::path& file,
                      AudioVoicingConfig& voicing) {
    const auto document = loadYamlFile(file);
    requireKnownKeys(document, { "schema_version", "voicing" },
        pathText(file.filename()));
    if (document["schema_version"].as<int>(1) != 1)
        throw std::runtime_error(pathText(file.filename())
            + ": unsupported schema_version");
    const auto node = document["voicing"];
    if (!node) return;
    requireKnownKeys(node, {
        "volume", "convolution", "high_frequency_gain",
        "low_frequency_gain", "low_frequency_noise",
        "high_frequency_noise", "combustion_gain", "exhaust_gain",
        "intake_gain", "mechanical_gain", "stereo_width",
        "outlet_jet_gain", "saturation_drive", "saturation_placement",
        "monitor_mode"
    }, pathText(file.filename()) + ".voicing");
    assignVoicingNumber(node, "volume", 0.0, 2.0, voicing.volume);
    assignVoicingNumber(node, "convolution", 0.0, 1.0, voicing.convolution);
    assignVoicingNumber(node, "high_frequency_gain", 0.2, 2.5,
        voicing.highFrequencyGain);
    assignVoicingNumber(node, "low_frequency_gain", 0.2, 2.5,
        voicing.lowFrequencyGain);
    assignVoicingNumber(node, "low_frequency_noise", 0.0, 1.5,
        voicing.lowFrequencyNoise);
    assignVoicingNumber(node, "high_frequency_noise", 0.0, 1.5,
        voicing.highFrequencyNoise);
    assignVoicingNumber(node, "combustion_gain", 0.0, 2.0,
        voicing.combustionGain);
    assignVoicingNumber(node, "exhaust_gain", 0.0, 2.0,
        voicing.exhaustGain);
    assignVoicingNumber(node, "intake_gain", 0.0, maximumIntakeGain,
        voicing.intakeGain);
    assignVoicingNumber(node, "mechanical_gain", 0.0, 2.0,
        voicing.mechanicalGain);
    assignVoicingNumber(node, "stereo_width", 0.0, 2.0,
        voicing.stereoWidth);
    assignVoicingNumber(node, "outlet_jet_gain", 0.0, 2.0,
        voicing.outletJetGain);
    assignVoicingNumber(node, "saturation_drive", 0.0, 4.0,
        voicing.saturationDrive);
    if (node["saturation_placement"]) {
        const auto placement = node["saturation_placement"].as<std::string>();
        if (placement == "pre_shelf")
            voicing.saturationPlacement = AudioSaturationPlacement::preShelf;
        else if (placement == "post_shelf")
            voicing.saturationPlacement = AudioSaturationPlacement::postShelf;
        else
            throw std::runtime_error("voicing.saturation_placement must be pre_shelf or post_shelf");
    }
    if (node["monitor_mode"]) {
        const auto mode = node["monitor_mode"].as<std::string>();
        if (mode == "physical_reference")
            voicing.monitorMode = AudioMonitorMode::physicalReference;
        else if (mode == "capture_voiced")
            voicing.monitorMode = AudioMonitorMode::captureVoiced;
        else
            throw std::runtime_error(
                "voicing.monitor_mode must be physical_reference or capture_voiced");
    }
}

template <typename T>
[[nodiscard]] std::map<std::string, T> loadPartMap(const std::filesystem::path& file,
                                                   T (*decode)(const YAML::Node&)) {
    std::map<std::string, T> parts;
    if (!std::filesystem::exists(file)) return parts;
    const auto document = loadYamlFile(file);
    for (const auto& item : document) parts.emplace(item.first.as<std::string>(), decode(item.second));
    return parts;
}

[[nodiscard]] CamshaftConfig decodeCamshafts(const YAML::Node& node) {
    CamshaftConfig value;
    assignIfPresent(node, "intake_duration_deg", value.intakeDurationDegrees);
    assignIfPresent(node, "exhaust_duration_deg", value.exhaustDurationDegrees);
    assignIfPresent(node, "intake_lift_mm", value.intakeLiftMm);
    assignIfPresent(node, "exhaust_lift_mm", value.exhaustLiftMm);
    assignIfPresent(node, "intake_centerline_deg", value.intakeCenterlineDegrees);
    assignIfPresent(node, "exhaust_centerline_deg", value.exhaustCenterlineDegrees);
    assignIfPresent(node, "intake_flow_coefficient", value.intakeFlowCoefficient);
    assignIfPresent(node, "exhaust_flow_coefficient", value.exhaustFlowCoefficient);
    assignIfPresent(node, "exhaust_port_head_area_fraction", value.exhaustPortHeadAreaFraction);
    assignIfPresent(node, "exhaust_port_diameter_mm", value.exhaustPortDiameterMm);
    assignIfPresent(node, "variable_profile_enabled", value.variableProfileEnabled);
    assignIfPresent(node, "switch_rpm", value.switchRpm);
    assignIfPresent(node, "switch_throttle", value.switchThrottle);
    assignIfPresent(node, "high_intake_duration_deg", value.highIntakeDurationDegrees);
    assignIfPresent(node, "high_exhaust_duration_deg", value.highExhaustDurationDegrees);
    assignIfPresent(node, "high_intake_lift_mm", value.highIntakeLiftMm);
    assignIfPresent(node, "high_exhaust_lift_mm", value.highExhaustLiftMm);
    if (node["intake_lift_profile"]) {
        for (const auto& sample : node["intake_lift_profile"])
            value.intakeLiftProfile.push_back({ sample["angle_deg"].as<double>(), sample["lift_mm"].as<double>() });
    }
    if (node["exhaust_lift_profile"]) {
        for (const auto& sample : node["exhaust_lift_profile"])
            value.exhaustLiftProfile.push_back({ sample["angle_deg"].as<double>(), sample["lift_mm"].as<double>() });
    }
    if (node["high_intake_lift_profile"]) for (const auto& sample : node["high_intake_lift_profile"])
        value.highIntakeLiftProfile.push_back({ sample["angle_deg"].as<double>(), sample["lift_mm"].as<double>() });
    if (node["high_exhaust_lift_profile"]) for (const auto& sample : node["high_exhaust_lift_profile"])
        value.highExhaustLiftProfile.push_back({ sample["angle_deg"].as<double>(), sample["lift_mm"].as<double>() });
    if (node["intake_flow_curve"]) for (const auto& sample : node["intake_flow_curve"])
        value.intakeFlowCurve.push_back({ sample["lift_mm"].as<double>(), sample["discharge_coefficient"].as<double>() });
    if (node["exhaust_flow_curve"]) for (const auto& sample : node["exhaust_flow_curve"])
        value.exhaustFlowCurve.push_back({ sample["lift_mm"].as<double>(), sample["discharge_coefficient"].as<double>() });
    if (const auto control = node["continuous_control"]) {
        assignIfPresent(control, "enabled", value.continuousControl.enabled);
        assignIfPresent(control, "response_frequency_hz", value.continuousControl.responseFrequencyHz);
        if (control["samples"]) for (const auto& sample : control["samples"])
            value.continuousControl.samples.push_back({ sample["rpm"].as<double>(), sample["load"].as<double>(),
                sample["intake_advance_deg"].as<double>(), sample["exhaust_advance_deg"].as<double>(),
                sample["lift_multiplier"].as<double>() });
    }
    return value;
}

[[nodiscard]] ExhaustConfig decodeExhaust(const YAML::Node& node) {
    ExhaustConfig value;
    assignIfPresent(node, "primary_length_mm", value.primaryLengthMm);
    assignIfPresent(node, "primary_diameter_mm", value.primaryDiameterMm);
    assignIfPresent(node, "collector_diameter_mm", value.collectorDiameterMm);
    assignIfPresent(node, "muffler_restriction", value.mufflerRestriction);
    assignIfPresent(node, "outlet_diameter_mm", value.outletDiameterMm);
    assignIfPresent(node, "collector_volume_l", value.collectorVolumeLitres);
    assignIfPresent(node, "outlet_discharge_coefficient", value.outletDischargeCoefficient);
    assignIfPresent(node, "muffler_chamber_diameter_mm", value.mufflerChamberDiameterMm);
    assignIfPresent(node, "muffler_chamber_length_mm", value.mufflerChamberLengthMm);
    assignIfPresent(node, "muffler_packing_flow_resistivity_pa_s_m2",
        value.mufflerPackingFlowResistivityPaSPerM2);
    assignIfPresent(node, "muffler_packing_thickness_mm",
        value.mufflerPackingThicknessMm);
    assignIfPresent(node, "muffler_perforated_open_area_ratio",
        value.mufflerPerforatedOpenAreaRatio);
    assignIfPresent(node, "midpipe_length_mm", value.midpipeLengthMm);
    assignIfPresent(node, "midpipe_diameter_mm", value.midpipeDiameterMm);
    return value;
}

[[nodiscard]] ExhaustComponentType parseExhaustComponentType(const std::string& value) {
    if (value == "pipe") return ExhaustComponentType::pipe;
    if (value == "merge") return ExhaustComponentType::merge;
    if (value == "splitter") return ExhaustComponentType::splitter;
    if (value == "resonator") return ExhaustComponentType::resonator;
    if (value == "muffler") return ExhaustComponentType::muffler;
    if (value == "catalyst") return ExhaustComponentType::catalyst;
    if (value == "outlet") return ExhaustComponentType::outlet;
    if (value == "crossover") return ExhaustComponentType::crossover;
    throw std::runtime_error("Unknown exhaust component type: " + value);
}

[[nodiscard]] ExhaustNetworkConfig decodeExhaustNetwork(const YAML::Node& node) {
    ExhaustNetworkConfig network;
    if (const auto components = node["components"]) {
        for (const auto& encoded : components) {
            ExhaustComponentConfig component;
            component.id = encoded["id"].as<std::uint32_t>();
            component.type = parseExhaustComponentType(encoded["type"].as<std::string>());
            assignIfPresent(encoded, "length_mm", component.lengthMm);
            assignIfPresent(encoded, "diameter_mm", component.diameterMm);
            assignIfPresent(encoded, "outlet_diameter_mm", component.outletDiameterMm);
            assignIfPresent(encoded, "volume_l", component.volumeLitres);
            assignIfPresent(encoded, "restriction", component.restriction);
            assignIfPresent(encoded, "resonance_hz", component.resonanceHz);
            assignIfPresent(encoded, "acoustic_gain", component.acousticGain);
            assignIfPresent(encoded, "discharge_coefficient", component.dischargeCoefficient);
            assignIfPresent(encoded, "packing_flow_resistivity_pa_s_m2",
                component.packingFlowResistivityPaSPerM2);
            assignIfPresent(encoded, "packing_thickness_mm",
                component.packingThicknessMm);
            assignIfPresent(encoded, "perforated_open_area_ratio",
                component.perforatedOpenAreaRatio);
            assignIfPresent(encoded, "catalyst_cell_density_cpsi",
                component.catalystCellDensityCpsi);
            assignIfPresent(encoded, "catalyst_open_area_ratio",
                component.catalystOpenAreaRatio);
            assignIfPresent(encoded,
                "catalyst_substrate_volumetric_heat_capacity_j_m3_k",
                component.catalystSubstrateVolumetricHeatCapacityJPerM3K);
            assignIfPresent(encoded, "crossover_coupling",
                component.crossoverCoupling);
            if (encoded["inlet_valve"])
                component.inletValve = encoded["inlet_valve"].as<bool>();
            if (encoded["acoustic_position_m"])
                component.acousticPositionM = decodePoint(encoded["acoustic_position_m"]);
            if (encoded["acoustic_axis"])
                component.acousticAxis = decodePoint(
                    encoded["acoustic_axis"], component.acousticAxis);
            component.acousticTermination = encoded["acoustic_termination"]
                .as<std::string>("unflanged") == "flanged"
                ? AcousticTerminationType::flanged
                : AcousticTerminationType::unflanged;
            network.components.push_back(component);
        }
    }
    if (const auto cylinderConnections = node["cylinder_connections"]) {
        for (const auto& encoded : cylinderConnections)
            network.cylinderConnections.push_back({ encoded["cylinder_id"].as<std::uint32_t>(),
                encoded["to_component_id"].as<std::uint32_t>() });
    }
    if (const auto connections = node["connections"]) {
        for (const auto& encoded : connections)
            network.connections.push_back({
                encoded["from_component_id"].as<std::uint32_t>(),
                encoded["to_component_id"].as<std::uint32_t>(),
                decodeOptionalCrossoverPort(encoded, "from_port"),
                decodeOptionalCrossoverPort(encoded, "to_port") });
    }
    return network;
}

[[nodiscard]] TransmissionConfig decodeTransmission(const YAML::Node& node) {
    TransmissionConfig value;
    assignIfPresent(node, "gear_ratios", value.gearRatios);
    assignIfPresent(node, "final_drive_ratio", value.finalDriveRatio);
    assignIfPresent(node, "max_clutch_torque_nm", value.maxClutchTorqueNm);
    assignIfPresent(node, "driveline_efficiency", value.drivelineEfficiency);
    assignIfPresent(node, "driven_wheel_inertia_kg_m2", value.drivenWheelInertiaKgM2);
    assignIfPresent(node, "clutch_lock_speed_rpm", value.clutchLockSpeedRpm);
    assignIfPresent(node, "shift_duration_s", value.shiftDurationSeconds);
    assignIfPresent(node, "automatic_shifting", value.automaticShifting);
    assignIfPresent(node, "automatic_upshift_rpm", value.automaticUpshiftRpm);
    assignIfPresent(node, "automatic_downshift_rpm", value.automaticDownshiftRpm);
    assignIfPresent(node, "reverse_ratio", value.reverseRatio);
    assignIfPresent(node, "gearbox_input_inertia_kg_m2", value.gearboxInputInertiaKgM2);
    assignIfPresent(node, "differential_inertia_kg_m2", value.differentialInertiaKgM2);
    assignIfPresent(node, "clutch_thermal_capacity_j_per_c", value.clutchThermalCapacityJPerC);
    assignIfPresent(node, "clutch_cooling_w_per_c", value.clutchCoolingWPerC);
    assignIfPresent(node, "clutch_fade_start_temperature_c", value.clutchFadeStartTemperatureC);
    assignIfPresent(node, "clutch_failure_temperature_c", value.clutchFailureTemperatureC);
    assignIfPresent(node, "shift_torque_cut_fraction", value.shiftTorqueCutFraction);
    if (node["shift_style"]) {
        const auto styleName = node["shift_style"].as<std::string>();
        const auto style = parseShiftStyle(styleName);
        if (!style)
            throw std::invalid_argument("Unknown shift style: " + styleName);
        value.shiftStyle = *style;
    }
    assignIfPresent(node, "quickshifter", value.quickshifter);
    assignIfPresent(node, "quickshifter_cut_s", value.quickshifterCutSeconds);
    assignIfPresent(node, "auto_blipper", value.autoBlipper);
    assignIfPresent(node, "dual_clutch_upshift_retard_deg", value.dualClutchUpshiftRetardDegrees);
    assignIfPresent(node, "dual_clutch_upshift_cylinder_cut", value.dualClutchUpshiftCylinderCutFraction);
    assignIfPresent(node, "centrifugal_clutch", value.centrifugalClutch);
    assignIfPresent(node, "centrifugal_clutch_engage_rpm", value.centrifugalClutchEngageRpm);
    assignIfPresent(node, "variator_cruise_rpm", value.variatorCruiseRpm);
    assignIfPresent(node, "variator_full_throttle_rpm", value.variatorFullThrottleRpm);
    assignIfPresent(node, "variator_roller_mass_g", value.variatorRollerMassGrams);
    assignIfPresent(node, "variator_spring_force_ratio", value.variatorSpringForceRatio);
    return value;
}

[[nodiscard]] VehicleConfig decodeVehicle(const YAML::Node& node) {
    VehicleConfig value;
    assignIfPresent(node, "mass_kg", value.massKg);
    assignIfPresent(node, "drag_coefficient", value.dragCoefficient);
    assignIfPresent(node, "frontal_area_m2", value.frontalAreaM2);
    assignIfPresent(node, "tire_radius_m", value.tireRadiusM);
    assignIfPresent(node, "rolling_resistance_coefficient", value.rollingResistanceCoefficient);
    assignIfPresent(node, "tire_friction_coefficient", value.tireFrictionCoefficient);
    assignIfPresent(node, "tyre_grip_limit_enabled", value.tyreGripLimitEnabled);
    const auto drivenAxle = node["driven_axle_layout"].as<std::string>("rear");
    if (drivenAxle == "front")
        value.drivenAxleLayout = DrivenAxleLayout::front;
    else if (drivenAxle == "rear")
        value.drivenAxleLayout = DrivenAxleLayout::rear;
    else if (drivenAxle == "all")
        value.drivenAxleLayout = DrivenAxleLayout::all;
    else
        throw std::invalid_argument(
            "Unknown driven axle layout: " + drivenAxle);
    assignIfPresent(node, "driven_axle_weight_fraction", value.drivenAxleWeightFraction);
    assignIfPresent(node, "wheelbase_m", value.wheelbaseM);
    assignIfPresent(
        node, "center_of_gravity_height_m",
        value.centerOfGravityHeightM);
    assignIfPresent(node, "maximum_brake_force_n", value.maximumBrakeForceN);
    assignIfPresent(node, "driven_axle_brake_fraction", value.drivenAxleBrakeFraction);
    return value;
}

[[nodiscard]] StructuralNvhConfig decodeStructuralNvh(
    const YAML::Node& node) {
    StructuralNvhConfig value;
    const auto provenance =
        node["provenance"].as<std::string>("estimated_family");
    if (provenance == "estimated_family")
        value.provenance =
            StructuralNvhProvenance::estimatedFamily;
    else if (provenance == "calculated_geometry")
        value.provenance =
            StructuralNvhProvenance::calculatedGeometry;
    else if (provenance == "measured")
        value.provenance = StructuralNvhProvenance::measured;
    else
        throw std::invalid_argument(
            "Unknown structural NVH provenance: " + provenance);
    value.source = node["source"].as<std::string>("");
    if (const auto modes = node["modes"]) {
        value.modes.reserve(modes.size());
        for (const auto& item : modes) {
            StructuralModeConfig mode;
            mode.name = item["name"].as<std::string>();
            const auto drive = item["drive"].as<std::string>();
            if (drive == "head_gas")
                mode.drive = StructuralModeDrive::headGas;
            else if (drive == "bearing_axial")
                mode.drive = StructuralModeDrive::bearingAxial;
            else if (drive == "bearing_lateral")
                mode.drive = StructuralModeDrive::bearingLateral;
            else if (drive == "torsion")
                mode.drive = StructuralModeDrive::torsion;
            else
                throw std::invalid_argument(
                    "Unknown structural mode drive: " + drive);
            mode.frequencyHz =
                item["frequency_hz"].as<double>();
            mode.dampingRatio =
                item["damping_ratio"].as<double>();
            mode.modalMassKg =
                item["modal_mass_kg"].as<double>();
            mode.radiatingAreaM2 =
                item["radiating_area_m2"].as<double>();
            mode.radiationEfficiency =
                item["radiation_efficiency"].as<double>();
            mode.surfaceVelocityRmsScale =
                item["surface_velocity_rms_scale"].as<double>();
            mode.torqueRadiusM =
                item["torque_radius_m"].as<double>();
            mode.cylinderParticipation =
                item["cylinder_participation"]
                    .as<std::vector<double>>();
            value.modes.push_back(std::move(mode));
        }
    }
    return value;
}

[[nodiscard]] ForcedInductionConfig decodeForcedInduction(const YAML::Node& node) {
    ForcedInductionConfig value;
    assignIfPresent(node, "enabled", value.enabled);
    const auto type = node["type"].as<std::string>("turbocharger");
    if (type == "supercharger") value.type = ForcedInductionType::supercharger;
    else if (type != "turbocharger") throw std::runtime_error("Unknown forced-induction type: " + type);
    assignIfPresent(node, "pressure_ratio", value.pressureRatio);
    assignIfPresent(node, "full_boost_rpm", value.fullBoostRpm);
    assignIfPresent(node, "compressor_efficiency", value.compressorEfficiency);
    assignIfPresent(node, "charge_temperature_rise_c", value.chargeTemperatureRiseC);
    assignIfPresent(node, "turbine_efficiency", value.turbineEfficiency);
    assignIfPresent(node, "shaft_inertia_kg_m2", value.shaftInertiaKgM2);
    assignIfPresent(node, "wastegate_pressure_ratio", value.wastegatePressureRatio);
    assignIfPresent(node, "design_shaft_speed_rpm", value.designShaftSpeedRpm);
    assignIfPresent(node, "bearing_friction_power_w", value.bearingFrictionPowerWatts);
    assignIfPresent(node, "turbine_flow_area_mm2", value.turbineFlowAreaMm2);
    assignIfPresent(node, "wastegate_flow_area_mm2", value.wastegateFlowAreaMm2);
    assignIfPresent(node, "compressor_blade_count", value.compressorBladeCount);
    assignIfPresent(node, "turbine_blade_count", value.turbineBladeCount);
    assignIfPresent(node, "supercharger_lobe_count", value.superchargerLobeCount);
    assignIfPresent(node, "supercharger_drive_ratio", value.superchargerDriveRatio);
    assignIfPresent(node, "supercharger_displacement_l", value.superchargerDisplacementLitres);
    assignIfPresent(node, "supercharger_bypass_area_mm2", value.superchargerBypassAreaMm2);
    assignIfPresent(node, "compressor_inducer_diameter_mm", value.compressorInducerDiameterMm);
    assignIfPresent(node, "turbine_exducer_diameter_mm", value.turbineExducerDiameterMm);
    assignIfPresent(node, "blow_off_valve_flow_area_mm2", value.blowOffValveFlowAreaMm2);
    assignIfPresent(node, "blow_off_valve_opening_pressure_ratio", value.blowOffValveOpeningPressureRatio);
    assignIfPresent(node, "blow_off_valve_discharge_coefficient", value.blowOffValveDischargeCoefficient);
    assignIfPresent(node, "compressor_surge", value.compressorSurge);
    assignIfPresent(node, "charge_volume_l", value.chargeVolumeLitres);
    assignIfPresent(node, "tonal_acoustic_efficiency", value.tonalAcousticEfficiency);
    assignIfPresent(node, "turbulent_jet_noise_coefficient", value.turbulentJetNoiseCoefficient);
    assignIfPresent(node, "turbocharger_count", value.turbochargerCount);
    assignIfPresent(node, "compressor_design_mass_flow_kg_s", value.compressorDesignMassFlowKgPerSecond);
    assignIfPresent(node, "intercooler_effectiveness", value.intercoolerEffectiveness);
    assignIfPresent(node, "turbine_nozzle_and_rotor", value.turbineNozzleAndRotor);
    if (const auto sizes = node["unit_sizes"]; sizes && sizes.IsSequence())
        for (std::size_t unit = 0; unit < std::min<std::size_t>(sizes.size(), value.unitSizes.size()); ++unit)
            value.unitSizes[unit] = sizes[unit].as<double>();
    assignIfPresent(node, "sequential", value.sequential);
    assignIfPresent(node, "sequential_switch_rpm", value.sequentialSwitchRpm);
    assignIfPresent(node, "sequential_switch_boost_share", value.sequentialSwitchBoostShare);
    assignIfPresent(node, "sequential_hysteresis_rpm", value.sequentialHysteresisRpm);
    assignIfPresent(node, "sequential_return_boost_share", value.sequentialReturnBoostShare);
    assignIfPresent(node, "sequential_pre_spool_rpm", value.sequentialPreSpoolRpm);
    assignIfPresent(node, "sequential_pre_spool_area_share", value.sequentialPreSpoolAreaShare);
    assignIfPresent(node, "sequential_valve_s", value.sequentialValveSeconds);
    return value;
}

[[nodiscard]] ThermalConfig decodeThermal(const YAML::Node& node) {
    ThermalConfig value;
    assignIfPresent(node, "regulated", value.regulated);
    assignIfPresent(node, "regulated_coolant_c", value.regulatedCoolantTemperatureC);
    assignIfPresent(node, "regulated_oil_c", value.regulatedOilTemperatureC);
    assignIfPresent(node, "coolant_mass_kj_per_c", value.coolantMassKjPerC);
    assignIfPresent(node, "oil_mass_kj_per_c", value.oilMassKjPerC);
    assignIfPresent(node, "coolant_heat_share", value.coolantHeatShare);
    assignIfPresent(node, "oil_heat_share", value.oilHeatShare);
    assignIfPresent(node, "cooling_power_kw_per_c", value.coolingPowerKwPerC);
    assignIfPresent(node, "oil_cooling_power_kw_per_c", value.oilCoolingPowerKwPerC);
    assignIfPresent(node, "liquid_cooled", value.liquidCooled);
    assignIfPresent(node, "engine_driven_fan", value.engineDrivenFan);
    return value;
}

[[nodiscard]] FuelConfig decodeFuel(const YAML::Node& node) {
    FuelConfig value;
    assignIfPresent(node, "name", value.name);
    assignIfPresent(node, "lower_heating_value_mj_per_kg", value.lowerHeatingValueMjPerKg);
    assignIfPresent(node, "density_kg_per_l", value.densityKgPerL);
    assignIfPresent(node, "stoichiometric_afr", value.stoichiometricAirFuelRatio);
    assignIfPresent(node, "molar_mass_g_per_mol", value.molarMassGramsPerMole);
    assignIfPresent(node, "oxygen_moles_per_fuel_mole", value.oxygenMolesPerFuelMole);
    assignIfPresent(node, "product_moles_per_fuel_mole", value.productMolesPerFuelMole);
    assignIfPresent(node, "laminar_flame_speed_mps", value.laminarFlameSpeedMps);
    assignIfPresent(node, "turbulence_flame_speed_gain", value.turbulenceFlameSpeedGain);
    assignIfPresent(node, "cetane_number", value.cetaneNumber);
    return value;
}

[[nodiscard]] InjectionConfig decodeInjection(const YAML::Node& node) {
    InjectionConfig value;
    const auto mode = node["mode"].as<std::string>("direct");
    if (mode == "port") {
        value.mode = InjectionMode::port;
        value.startAngleDegrees = 250.0;
        value.endAngleDegrees = 620.0;
        value.injectorFlowMgPerSecond = 5'000.0;
        value.railPressureBar = 4.0;
        value.referencePressureBar = 4.0;
        value.wallFilmFraction = 0.22;
        value.vaporisationTimeConstantSeconds = 0.26;
    }
    else if (mode == "direct") value.mode = InjectionMode::direct;
    else throw std::runtime_error("Unknown injection mode: " + mode);
    assignIfPresent(node, "start_angle_deg", value.startAngleDegrees);
    assignIfPresent(node, "end_angle_deg", value.endAngleDegrees);
    assignIfPresent(node, "injector_flow_mg_s", value.injectorFlowMgPerSecond);
    assignIfPresent(node, "fuel_temperature_c", value.fuelTemperatureC);
    assignIfPresent(node, "rail_pressure_bar", value.railPressureBar);
    assignIfPresent(node, "reference_pressure_bar", value.referencePressureBar);
    assignIfPresent(node, "wall_film_fraction", value.wallFilmFraction);
    assignIfPresent(node, "vaporisation_time_constant_s", value.vaporisationTimeConstantSeconds);
    assignIfPresent(node, "latent_heat_kj_per_kg", value.latentHeatKjPerKg);
    assignIfPresent(node, "direct_charge_cooling_efficiency", value.directChargeCoolingEfficiency);
    assignIfPresent(node, "port_charge_cooling_efficiency", value.portChargeCoolingEfficiency);
    assignIfPresent(node, "direct_spray_vaporisation_time_constant_s",
                    value.directSprayVaporisationTimeConstantSeconds);
    assignIfPresent(node, "direct_spray_entrainment_time_constant_s",
                    value.directSprayEntrainmentTimeConstantSeconds);
    if (const auto limit = node["full_load_fuel_limit"]) {
        value.fullLoadFuelLimit.clear();
        for (const auto& sample : limit)
            value.fullLoadFuelLimit.push_back({
                sample["rpm"].as<double>(),
                sample["mg_per_cycle"].as<double>() });
    }
    return value;
}

template <typename T>
void applyPart(const std::map<std::string, T>& parts, const YAML::Node& uses, const char* key, T& target) {
    if (!uses || !uses[key]) return;
    const auto name = uses[key].as<std::string>();
    const auto found = parts.find(name);
    if (found == parts.end()) throw std::runtime_error(std::string("Unknown part reference: ") + key + "." + name);
    target = found->second;
}

[[nodiscard]] std::vector<CylinderConfig> decodeCylinders(const YAML::Node& engine) {
    if (engine["cylinders"]) {
        std::vector<CylinderConfig> cylinders;
        for (const auto& item : engine["cylinders"]) {
            CylinderConfig cylinder;
            cylinder.id = item["id"].as<std::uint32_t>();
            cylinder.boreMm = item["bore_mm"].as<double>();
            cylinder.strokeMm = item["stroke_mm"].as<double>();
            cylinder.connectingRodMm = item["connecting_rod_mm"].as<double>();
            cylinder.pistonMassGrams = item["piston_mass_g"].as<double>();
            assignIfPresent(item, "connecting_rod_mass_g", cylinder.connectingRodMassGrams);
            cylinder.compressionRatio = item["compression_ratio"].as<double>();
            assignIfPresent(item, "ignition_offset_deg", cylinder.ignitionOffsetDegrees);
            assignIfPresent(item, "efficiency_offset", cylinder.efficiencyOffset);
            assignIfPresent(item, "crank_offset_deg", cylinder.crankOffsetDegrees);
            assignIfPresent(item, "crank_journal_id", cylinder.crankJournalId);
            assignIfPresent(item, "bank_offset_deg", cylinder.bankOffsetDegrees);
            assignIfPresent(item, "bank_id", cylinder.bankId);
            assignIfPresent(item, "intake_runner_length_mm", cylinder.intakeRunnerLengthMm);
            assignIfPresent(item, "intake_runner_diameter_mm", cylinder.intakeRunnerDiameterMm);
            assignIfPresent(item, "exhaust_primary_length_mm", cylinder.exhaustPrimaryLengthMm);
            assignIfPresent(item, "sound_attenuation", cylinder.soundAttenuation);
            assignIfPresent(item, "blow_by_coefficient", cylinder.blowByCoefficient);
            assignIfPresent(item, "piston_friction_coefficient", cylinder.pistonFrictionCoefficient);
            assignIfPresent(item, "piston_breakaway_force_n", cylinder.pistonBreakawayForceN);
            assignIfPresent(item, "piston_breakaway_velocity_mps", cylinder.pistonBreakawayVelocityMps);
            assignIfPresent(item, "piston_viscous_friction_ns_per_m", cylinder.pistonViscousFrictionNsPerM);
            const auto rodType = item["connecting_rod_type"].as<std::string>("conventional");
            if (rodType == "master") cylinder.connectingRodType = ConnectingRodType::master;
            else if (rodType == "articulated") cylinder.connectingRodType = ConnectingRodType::articulated;
            else if (rodType != "conventional") throw std::runtime_error("Unknown connecting-rod type: " + rodType);
            assignIfPresent(item, "master_cylinder_id", cylinder.masterCylinderId);
            assignIfPresent(item, "articulated_journal_radius_mm", cylinder.articulatedJournalRadiusMm);
            assignIfPresent(item, "articulated_journal_angle_deg", cylinder.articulatedJournalAngleDegrees);
            assignIfPresent(item, "deck_height_mm", cylinder.deckHeightMm);
            assignIfPresent(item, "compression_height_mm", cylinder.compressionHeightMm);
            assignIfPresent(item, "wrist_pin_offset_mm", cylinder.wristPinOffsetMm);
            assignIfPresent(item, "piston_crown_volume_cc", cylinder.pistonCrownVolumeCc);
            assignIfPresent(item, "head_chamber_volume_cc", cylinder.headChamberVolumeCc);
            assignIfPresent(item, "head_gasket_thickness_mm", cylinder.headGasketThicknessMm);
            assignIfPresent(item, "connecting_rod_inertia_kg_m2", cylinder.connectingRodMomentOfInertiaKgM2);
            assignIfPresent(item, "intake_valve_count", cylinder.intakeValveCount);
            assignIfPresent(item, "exhaust_valve_count", cylinder.exhaustValveCount);
            assignIfPresent(item, "intake_valve_diameter_mm", cylinder.intakeValveDiameterMm);
            assignIfPresent(item, "exhaust_valve_diameter_mm", cylinder.exhaustValveDiameterMm);
            cylinders.push_back(cylinder);
        }
        return cylinders;
    }

    const auto count = engine["cylinder_count"].as<std::uint32_t>();
    const auto cylinderNode = engine["cylinder_template"];
    std::vector<CylinderConfig> cylinders;
    cylinders.reserve(count);
    for (std::uint32_t index = 1; index <= count; ++index) {
        CylinderConfig cylinder;
        cylinder.id = index;
        cylinder.boreMm = cylinderNode["bore_mm"].as<double>();
        cylinder.strokeMm = cylinderNode["stroke_mm"].as<double>();
        cylinder.connectingRodMm = cylinderNode["connecting_rod_mm"].as<double>();
        cylinder.pistonMassGrams = cylinderNode["piston_mass_g"].as<double>();
        assignIfPresent(cylinderNode, "connecting_rod_mass_g", cylinder.connectingRodMassGrams);
        cylinder.compressionRatio = cylinderNode["compression_ratio"].as<double>();
        assignIfPresent(cylinderNode, "ignition_offset_deg", cylinder.ignitionOffsetDegrees);
        assignIfPresent(cylinderNode, "efficiency_offset", cylinder.efficiencyOffset);
        assignIfPresent(cylinderNode, "crank_journal_id", cylinder.crankJournalId);
        assignIfPresent(cylinderNode, "bank_offset_deg", cylinder.bankOffsetDegrees);
        assignIfPresent(cylinderNode, "bank_id", cylinder.bankId);
        assignIfPresent(cylinderNode, "intake_runner_length_mm", cylinder.intakeRunnerLengthMm);
        assignIfPresent(cylinderNode, "intake_runner_diameter_mm", cylinder.intakeRunnerDiameterMm);
        assignIfPresent(cylinderNode, "exhaust_primary_length_mm", cylinder.exhaustPrimaryLengthMm);
        assignIfPresent(cylinderNode, "sound_attenuation", cylinder.soundAttenuation);
        assignIfPresent(cylinderNode, "blow_by_coefficient", cylinder.blowByCoefficient);
        assignIfPresent(cylinderNode, "piston_friction_coefficient", cylinder.pistonFrictionCoefficient);
        assignIfPresent(cylinderNode, "piston_breakaway_force_n", cylinder.pistonBreakawayForceN);
        assignIfPresent(cylinderNode, "piston_breakaway_velocity_mps", cylinder.pistonBreakawayVelocityMps);
        assignIfPresent(cylinderNode, "piston_viscous_friction_ns_per_m", cylinder.pistonViscousFrictionNsPerM);
        assignIfPresent(cylinderNode, "connecting_rod_inertia_kg_m2", cylinder.connectingRodMomentOfInertiaKgM2);
        assignIfPresent(cylinderNode, "intake_valve_count", cylinder.intakeValveCount);
        assignIfPresent(cylinderNode, "exhaust_valve_count", cylinder.exhaustValveCount);
        assignIfPresent(cylinderNode, "intake_valve_diameter_mm", cylinder.intakeValveDiameterMm);
        assignIfPresent(cylinderNode, "exhaust_valve_diameter_mm", cylinder.exhaustValveDiameterMm);
        assignIfPresent(cylinderNode, "deck_height_mm", cylinder.deckHeightMm);
        assignIfPresent(cylinderNode, "compression_height_mm", cylinder.compressionHeightMm);
        assignIfPresent(cylinderNode, "wrist_pin_offset_mm", cylinder.wristPinOffsetMm);
        assignIfPresent(cylinderNode, "piston_crown_volume_cc", cylinder.pistonCrownVolumeCc);
        assignIfPresent(cylinderNode, "head_chamber_volume_cc", cylinder.headChamberVolumeCc);
        assignIfPresent(cylinderNode, "head_gasket_thickness_mm", cylinder.headGasketThicknessMm);
        cylinders.push_back(cylinder);
    }
    return cylinders;
}

void applyCrankOffsets(EngineConfig& config) {
    const auto spacing = cycleDegreesOf(config.cycle) / static_cast<double>(config.firingOrder.size());
    for (std::size_t index = 0; index < config.cylinders.size(); ++index) {
        auto& cylinder = config.cylinders[index];
        const auto found = std::find(config.firingOrder.begin(), config.firingOrder.end(), cylinder.id);
        if (found == config.firingOrder.end()) continue;
        cylinder.crankOffsetDegrees = static_cast<double>(std::distance(config.firingOrder.begin(), found)) * spacing;
        if (config.layout == EngineLayout::vLayout) {
            cylinder.bankOffsetDegrees = cylinder.id % 2U == 0U ? config.bankAngleDegrees * 0.5 : -config.bankAngleDegrees * 0.5;
        } else if (config.layout == EngineLayout::flat) {
            cylinder.bankOffsetDegrees = cylinder.id % 2U == 0U ? 90.0 : -90.0;
        } else if (config.layout == EngineLayout::radial) {
            cylinder.bankOffsetDegrees = static_cast<double>(index) * (360.0 / static_cast<double>(config.cylinders.size()));
        }
    }
}

[[nodiscard]] EngineSpec decodeEngineSpec(const YAML::Node& node) {
    requireKnownKeys(node, { "name", "cycle", "fuel", "use", "layout", "cylinders", "rotors", "bank_count", "bank_angle_deg",
        "bank_angles_deg", "bore_mm", "stroke_mm", "displacement_l", "induction", "boost_pressure_ratio", "turbochargers",
        "sequential_turbochargers",
        "firing_order", "crank_offsets_deg", "crank_pins", "two_stroke_intake", "two_stroke_intake_reed",
        "exhaust_system", "exhaust_silencer", "fuel_system", "intake_style", "overrides" }, "design");
    EngineSpec spec;
    spec.name = node["name"].as<std::string>();
    const auto cycle = node["cycle"].as<std::string>("four_stroke");
    if (cycle == "four_stroke") spec.cycle = EngineCycle::fourStroke;
    else if (cycle == "two_stroke") spec.cycle = EngineCycle::twoStroke;
    else if (cycle == "rotary") spec.cycle = EngineCycle::rotary;
    else throw std::runtime_error("Unknown engine cycle: " + cycle);
    const auto fuel = node["fuel"].as<std::string>("gasoline");
    if (fuel == "gasoline") spec.fuel = FuelType::gasoline;
    else if (fuel == "diesel") spec.fuel = FuelType::diesel;
    else throw std::runtime_error("Unknown fuel type: " + fuel);
    const auto use = node["use"].as<std::string>("road_car");
    const auto parsedUse = parseEngineUse(use);
    if (!parsedUse) throw std::runtime_error("Unknown engine use: " + use);
    spec.use = *parsedUse;
    spec.layout = parseLayout(node["layout"].as<std::string>("inline"));
    // A rotary's count is its rotors.
    spec.cylinderCount = node[node["rotors"] ? "rotors" : "cylinders"].as<std::uint32_t>();
    assignIfPresent(node, "bank_count", spec.bankCount);
    assignIfPresent(node, "bank_angle_deg", spec.bankAngleDegrees);
    assignIfPresent(node, "bank_angles_deg", spec.bankAnglesDegrees);
    assignIfPresent(node, "bore_mm", spec.boreMm);
    assignIfPresent(node, "stroke_mm", spec.strokeMm);
    assignIfPresent(node, "displacement_l", spec.displacementLitres);
    const auto induction = node["induction"].as<std::string>("natural");
    if (induction == "natural") spec.induction = Induction::natural;
    else if (induction == "turbocharged") spec.induction = Induction::turbocharged;
    else if (induction == "supercharged") spec.induction = Induction::supercharged;
    else if (induction == "centrifugal_supercharged") spec.induction = Induction::centrifugalSupercharged;
    else throw std::runtime_error("Unknown induction: " + induction);
    assignIfPresent(node, "boost_pressure_ratio", spec.boostPressureRatio);
    assignIfPresent(node, "turbochargers", spec.turbochargerCount);
    assignIfPresent(node, "sequential_turbochargers", spec.sequentialTurbochargers);
    assignIfPresent(node, "firing_order", spec.firingOrder);
    assignIfPresent(node, "crank_offsets_deg", spec.crankOffsetsDegrees);
    const auto pins = node["crank_pins"].as<std::string>("automatic");
    const auto parsedPins = parseCrankPins(pins);
    if (!parsedPins) throw std::runtime_error("Unknown crank pins: " + pins + " (automatic, shared or separate)");
    spec.crankPins = *parsedPins;
    if (const auto intake = node["two_stroke_intake"]) {
        const auto name = intake.as<std::string>();
        const auto parsed = parseTwoStrokeIntake(name);
        if (!parsed)
            throw std::runtime_error("Unknown two-stroke intake: " + name + " (crankcase_reed or cylinder_port)");
        spec.twoStrokeIntake = *parsed;
    }
    assignIfPresent(node, "two_stroke_intake_reed", spec.twoStrokeIntakeReed);
    const auto choice = [&node](const char* key, auto parse, auto& target, const char* options) {
        const auto value = node[key];
        if (!value) return;
        const auto name = value.template as<std::string>();
        const auto parsed = parse(name);
        if (!parsed) throw std::runtime_error(std::string("Unknown ") + key + ": " + name + " (" + options + ")");
        target = *parsed;
    };
    choice("exhaust_system", parseExhaustSystem, spec.exhaustSystem, "automatic, single, dual, h_pipe or x_pipe");
    choice("exhaust_silencer", parseExhaustSilencer, spec.exhaustSilencer,
        "automatic, packed_box, straight_through or none");
    choice("fuel_system", parseFuelSystem, spec.fuelSystem,
        "automatic, port_injection, direct_injection or carburettor");
    choice("intake_style", parseIntakeStyle, spec.intakeStyle,
        "automatic, airbox, pod_filter or velocity_stacks");
    choice("throttles", parseThrottleLayout, spec.throttles, "automatic, single, individual or plenum_bodies");
    if (const auto overrides = node["overrides"])
        for (const auto& item : overrides) spec.overrides[item.first.as<std::string>()] = item.second.as<double>();
    return spec;
}

[[nodiscard]] EngineConfig decodeEngineFile(const std::filesystem::path& path, const PartsLibrary& parts,
                                            std::vector<std::string>* repairs = nullptr) {
    const auto document = loadYamlFile(path);
    if (const auto design = document["design"]) {
        auto designed = designEngine(decodeEngineSpec(design), parts);
        if (!designed.config) throw std::runtime_error(designed.error);
        return std::move(*designed.config);
    }
    const auto engine = document["engine"];
    if (!engine) throw std::runtime_error("Missing engine node");

    EngineConfig config;
    config.schemaVersion = document["schema_version"].as<std::uint32_t>(1);
    config.name = engine["name"].as<std::string>();
    const auto cycle = engine["cycle"].as<std::string>("four_stroke");
    if (cycle == "four_stroke") config.cycle = EngineCycle::fourStroke;
    else if (cycle == "two_stroke") config.cycle = EngineCycle::twoStroke;
    else if (cycle == "rotary") config.cycle = EngineCycle::rotary;
    else throw std::runtime_error("Unknown engine cycle: " + cycle);
    const auto fuelType = engine["fuel"].as<std::string>("gasoline");
    if (fuelType == "gasoline") config.fuel = FuelType::gasoline;
    else if (fuelType == "diesel") config.fuel = FuelType::diesel;
    else throw std::runtime_error("Unknown fuel type: " + fuelType);
    config.layout = parseLayout(engine["layout"].as<std::string>("inline"));
    config.firingOrder = engine["firing_order"].as<std::vector<std::uint32_t>>();
    const auto hasExplicitCylinders = static_cast<bool>(engine["cylinders"]);
    config.cylinders = decodeCylinders(engine);

    assignIfPresent(engine, "idle_rpm", config.idleRpm);
    assignIfPresent(engine, "redline_rpm", config.redlineRpm);
    assignIfPresent(engine, "rotating_inertia_kg_m2", config.rotatingInertiaKgM2);
    assignIfPresent(engine, "starter_free_speed_rpm", config.starterFreeSpeedRpm);
    assignIfPresent(engine, "friction_coefficient", config.frictionCoefficient);
    assignIfPresent(engine, "octane_rating", config.octaneRating);
    assignIfPresent(engine, "ambient_pressure_kpa", config.ambientPressureKpa);
    assignIfPresent(engine, "ambient_temperature_c", config.ambientTemperatureC);
    assignIfPresent(engine, "cooling_efficiency", config.coolingEfficiency);
    assignIfPresent(engine, "plenum_volume_l", config.plenumVolumeLitres);
    assignIfPresent(engine, "throttle_diameter_mm", config.throttleDiameterMm);
    assignIfPresent(engine, "bank_angle_deg", config.bankAngleDegrees);
    assignIfPresent(engine, "peak_pressure_limit_bar", config.peakFiringPressureLimitBar);
    config.intake.plenumVolumeLitres = config.plenumVolumeLitres;
    config.intake.throttleDiameterMm = config.throttleDiameterMm;
    if (const auto intake = engine["intake"]) {
        assignIfPresent(intake, "plenum_volume_l", config.intake.plenumVolumeLitres);
        assignIfPresent(intake, "throttle_diameter_mm", config.intake.throttleDiameterMm);
        assignIfPresent(intake, "throttle_count", config.intake.throttleCount);
        assignIfPresent(intake, "throttle_discharge_coefficient", config.intake.throttleDischargeCoefficient);
        assignCarburettor(intake, config.intake.carburettor);
        assignIfPresent(intake, "runner_length_mm", config.intake.runnerLengthMm);
        assignIfPresent(intake, "runner_diameter_mm", config.intake.runnerDiameterMm);
        assignIfPresent(intake, "runner_plenum_diameter_mm", config.intake.runnerPlenumDiameterMm);
        assignIfPresent(intake, "airbox_volume_l", config.intake.airboxVolumeLitres);
        assignIfPresent(intake, "pod_filter", config.intake.podFilter);
        assignIfPresent(intake, "individual_throttles", config.intake.individualThrottles);
        assignIfPresent(intake, "throttle_distance_from_valve_mm", config.intake.throttleDistanceFromValveMm);
        assignIfPresent(intake, "inlet_duct_length_mm", config.intake.inletDuctLengthMm);
        assignIfPresent(intake, "inlet_duct_diameter_mm", config.intake.inletDuctDiameterMm);
        assignIfPresent(intake, "bellmouth_diameter_mm", config.intake.bellmouthDiameterMm);
        assignIfPresent(intake, "idle_bypass_area_mm2", config.intake.idleBypassAreaMm2);
        assignIfPresent(intake, "closed_throttle_leak_mm2", config.intake.closedThrottleLeakageAreaMm2);
        assignIfPresent(intake, "throttle_gamma", config.intake.throttleGamma);
        if (intake["throttle_closing_time_constant_s"])
            config.throttleClosingTimeConstantS = intake["throttle_closing_time_constant_s"].as<double>();
        if (intake["throttle_opening_time_constant_s"])
            config.throttleOpeningTimeConstantS = intake["throttle_opening_time_constant_s"].as<double>();
        config.plenumVolumeLitres = config.intake.plenumVolumeLitres;
        config.throttleDiameterMm = config.intake.throttleDiameterMm;
    }
    config.ignition.revLimitRpm = config.redlineRpm;
    if (const auto ignition = engine["ignition"]) {
        assignIfPresent(ignition, "rev_limit_rpm", config.ignition.revLimitRpm);
        assignIfPresent(ignition, "limiter_duration_s", config.ignition.limiterDurationSeconds);
        assignIfPresent(ignition, "limiter_keeps_fuel", config.ignition.limiterKeepsFuel);
        if (ignition["timing_curve"]) {
            config.ignition.timingCurve.clear();
            for (const auto& sample : ignition["timing_curve"])
                config.ignition.timingCurve.push_back({ sample["rpm"].as<double>(), sample["advance_deg"].as<double>() });
        }
        if (ignition["knock_limit_curve"]) {
            config.ignition.knockLimitCurve.clear();
            for (const auto& sample : ignition["knock_limit_curve"])
                config.ignition.knockLimitCurve.push_back({ sample["rpm"].as<double>(),
                    sample["advance_deg"].as<double>(), sample["map_kpa"].as<double>() });
        }
    }
    if (const auto injection = engine["injection"]) {
        config.injection = decodeInjection(injection);
    }
    if (const auto solver = engine["solver"]) {
        assignIfPresent(solver, "mechanical_frequency_hz", config.solver.mechanicalFrequencyHz);
        assignIfPresent(solver, "maximum_frequency_hz", config.solver.maximumMechanicalFrequencyHz);
        assignIfPresent(solver, "maximum_crank_deg_per_step", config.solver.maximumCrankDegreesPerStep);
        assignIfPresent(solver, "gas_substeps", config.solver.gasSubsteps);
        assignIfPresent(solver, "exhaust_outlet_refinement_mm", config.solver.exhaustOutletRefinementMm);
    }
    if (const auto rotary = engine["rotary"]) {
        assignIfPresent(rotary, "generating_radius_mm", config.rotary.generatingRadiusMm);
        assignIfPresent(rotary, "eccentricity_mm", config.rotary.eccentricityMm);
        assignIfPresent(rotary, "rotor_width_mm", config.rotary.rotorWidthMm);
        assignIfPresent(rotary, "rotor_count", config.rotary.rotorCount);
    }
    if (config.cycle == EngineCycle::rotary) applyRotaryFaceGeometry(config);
    if (!hasExplicitCylinders) applyCrankOffsets(config);

    const auto uses = engine["uses"];
    const auto exhaustPresetKey = uses && uses["exhaust"]
        ? uses["exhaust"].as<std::string>() : std::string {};
    applyPart(parts.fuels, uses, "fuel", config.fuelProperties);
    applyPart(parts.injections, uses, "injection", config.injection);
    applyPart(parts.camshafts, uses, "camshafts", config.camshafts);
    applyPart(parts.exhausts, uses, "exhaust", config.exhaust);
    applyPart(parts.transmissions, uses, "transmission", config.transmission);
    applyPart(parts.vehicles, uses, "vehicle", config.vehicle);
    if (engine["injection"]) config.injection = decodeInjection(engine["injection"]);
    if (engine["camshafts"]) config.camshafts = decodeCamshafts(engine["camshafts"]);
    if (engine["exhaust"]) config.exhaust = decodeExhaust(engine["exhaust"]);
    if (engine["transmission"]) config.transmission = decodeTransmission(engine["transmission"]);
    if (engine["vehicle"]) config.vehicle = decodeVehicle(engine["vehicle"]);
    if (engine["forced_induction"]) config.forcedInduction = decodeForcedInduction(engine["forced_induction"]);
    if (engine["thermal"]) config.thermal = decodeThermal(engine["thermal"]);
    if (const auto ports = engine["two_stroke"]) {
        assignIfPresent(ports, "exhaust_port_open_deg", config.twoStroke.exhaustPortOpenDegrees);
        assignIfPresent(ports, "transfer_port_open_deg", config.twoStroke.transferPortOpenDegrees);
        assignIfPresent(ports, "exhaust_port_width_mm", config.twoStroke.exhaustPortWidthMm);
        assignIfPresent(ports, "transfer_port_width_mm", config.twoStroke.transferPortWidthMm);
        assignIfPresent(ports, "port_discharge_coefficient", config.twoStroke.portDischargeCoefficient);
        assignIfPresent(ports, "crankcase_compression_ratio", config.twoStroke.crankcaseCompressionRatio);
        assignIfPresent(ports, "scavenge_loop_length_ratio", config.twoStroke.scavengeLoopLengthRatio);
        assignIfPresent(ports, "power_valve_closed_exhaust_port_open_deg",
            config.twoStroke.powerValveClosedExhaustPortOpenDegrees);
        assignIfPresent(ports, "power_valve_opening_start_rpm", config.twoStroke.powerValveOpeningStartRpm);
        assignIfPresent(ports, "power_valve_fully_open_rpm", config.twoStroke.powerValveFullyOpenRpm);
        if (const auto intake = ports["intake"]) {
            const auto name = intake.as<std::string>();
            const auto parsed = parseTwoStrokeIntake(name);
            if (!parsed)
                throw std::runtime_error("Unknown two-stroke intake: " + name + " (crankcase_reed or cylinder_port)");
            config.twoStroke.intake = *parsed;
        }
        assignIfPresent(ports, "intake_port_open_deg_btdc", config.twoStroke.intakePortOpenDegreesBtdc);
        assignIfPresent(ports, "intake_port_width_mm", config.twoStroke.intakePortWidthMm);
        assignIfPresent(ports, "intake_port_reed", config.twoStroke.intakePortReed);
        if (const auto node = ports["reed"]) {
            auto& reed = config.twoStroke.reed;
            assignIfPresent(node, "petals", reed.petalCount);
            assignIfPresent(node, "free_length_mm", reed.freeLengthMm);
            assignIfPresent(node, "width_mm", reed.widthMm);
            assignIfPresent(node, "thickness_mm", reed.thicknessMm);
            assignIfPresent(node, "youngs_modulus_gpa", reed.youngsModulusGpa);
            assignIfPresent(node, "density_kg_m3", reed.densityKgPerM3);
            assignIfPresent(node, "damping_ratio", reed.dampingRatio);
            assignIfPresent(node, "stop_lift_mm", reed.stopLiftMm);
            assignIfPresent(node, "window_area_mm2", reed.windowAreaMm2);
            assignIfPresent(node, "discharge_coefficient", reed.dischargeCoefficient);
        }
        if (const auto node = ports["inlet_tract"]) {
            assignIfPresent(node, "length_mm", config.twoStroke.inletTractLengthMm);
            assignIfPresent(node, "diameter_mm", config.twoStroke.inletTractDiameterMm);
            assignIfPresent(node, "slide_from_reed_mm", config.twoStroke.inletTractSlideFromReedMm);
        }
        if (const auto node = ports["scavenge_curve"]) {
            auto& curve = config.twoStroke.scavengeCurve;
            curve.enabled = true;
            assignIfPresent(node, "k0", curve.k0);
            assignIfPresent(node, "k1", curve.k1);
            assignIfPresent(node, "k2", curve.k2);
        }
        const auto readWindows = [&ports](const char* key, std::vector<TwoStrokePortWindow>& windows) {
            const auto list = ports[key];
            if (!list) return;
            windows.clear();
            for (const auto& node : list) {
                TwoStrokePortWindow window;
                assignIfPresent(node, "open_deg", window.openDegrees);
                assignIfPresent(node, "width_mm", window.widthMm);
                assignIfPresent(node, "top_corner_radius_mm", window.topCornerRadiusMm);
                assignIfPresent(node, "bottom_corner_radius_mm", window.bottomCornerRadiusMm);
                assignIfPresent(node, "power_valve", window.powerValve);
                assignIfPresent(node, "discharge_coefficient", window.dischargeCoefficient);
                assignIfPresent(node, "duct", window.duct);
                if (const auto map = node["discharge_map"]) {
                    const auto vector = [&map](const char* name) {
                        return map[name] ? map[name].as<std::vector<double>>() : std::vector<double> {};
                    };
                    window.dischargeMap.areaRatios = vector("area_ratios");
                    window.dischargeMap.pressureRatios = vector("pressure_ratios");
                    window.dischargeMap.forwardCd = vector("forward_cd");
                    window.dischargeMap.reverseCd = vector("reverse_cd");
                }
                windows.push_back(std::move(window));
            }
        };
        readWindows("exhaust_windows", config.twoStroke.exhaustWindows);
        readWindows("transfer_windows", config.twoStroke.transferWindows);
        if (const auto ducts = ports["transfer_ducts"]) {
            config.twoStroke.transferDucts.clear();
            for (const auto& node : ducts) {
                TwoStrokeTransferDuct duct;
                assignIfPresent(node, "length_mm", duct.lengthMm);
                assignIfPresent(node, "crankcase_area_mm2", duct.crankcaseAreaMm2);
                assignIfPresent(node, "port_area_mm2", duct.portAreaMm2);
                config.twoStroke.transferDucts.push_back(duct);
            }
        }
    }
    if (const auto calibration = engine["combustion_calibration"]) {
        assignIfPresent(calibration, "base_ignition_delay_s", config.combustionCalibration.baseIgnitionDelaySeconds);
        assignIfPresent(calibration, "ignition_delay_temperature_exponent", config.combustionCalibration.ignitionDelayTemperatureExponent);
        assignIfPresent(calibration, "ignition_delay_pressure_exponent", config.combustionCalibration.ignitionDelayPressureExponent);
        assignIfPresent(calibration, "wall_heat_transfer_w_per_k", config.combustionCalibration.wallHeatTransferCoefficientWPerK);
        assignIfPresent(calibration, "residual_dilution_sensitivity", config.combustionCalibration.residualDilutionSensitivity);
        assignIfPresent(calibration, "chamber_turbulence_intensity_ratio", config.combustionCalibration.chamberTurbulenceIntensityRatio);
        assignIfPresent(calibration, "ignition_site_count", config.combustionCalibration.ignitionSiteCount);
        assignIfPresent(calibration, "compression_ignition_delay_scale", config.combustionCalibration.compressionIgnitionDelayScale);
        assignIfPresent(calibration, "compression_ignition_mixing_time_s", config.combustionCalibration.compressionIgnitionMixingTimeSeconds);
        assignIfPresent(calibration, "compression_ignition_premixed_fraction", config.combustionCalibration.compressionIgnitionPremixedFraction);
        assignIfPresent(calibration, "compression_ignition_mixed_premix", config.combustionCalibration.compressionIgnitionMixedPremix);
        assignIfPresent(calibration, "cycle_variation_cov", config.combustionCalibration.cycleVariationCoefficientOfVariation);
        assignIfPresent(calibration, "cycle_variation_correlation", config.combustionCalibration.cycleVariationCorrelation);
    }
    if (const auto afterfire = engine["exhaust_afterfire"]) {
        assignIfPresent(afterfire, "enabled", config.exhaustAfterfire.enabled);
        if (afterfire["strategy"])
            config.exhaustAfterfire.strategy = decodeAfterfireStrategy(
                afterfire["strategy"].as<std::string>());
        assignIfPresent(afterfire, "ignition_temperature_k", config.exhaustAfterfire.ignitionTemperatureK);
        assignIfPresent(afterfire, "reaction_time_constant_s", config.exhaustAfterfire.reactionTimeConstantSeconds);
        assignIfPresent(afterfire, "reaction_efficiency", config.exhaustAfterfire.reactionEfficiency);
        assignIfPresent(afterfire, "overrun_minimum_rpm", config.exhaustAfterfire.overrunMinimumRpm);
        assignIfPresent(afterfire, "overrun_maximum_throttle", config.exhaustAfterfire.overrunMaximumThrottle);
        assignIfPresent(afterfire, "induction_time_s", config.exhaustAfterfire.inductionTimeSeconds);
        assignIfPresent(afterfire, "induction_reference_pressure_kpa", config.exhaustAfterfire.inductionReferencePressureKpa);
        assignIfPresent(afterfire, "induction_activation_temperature_k", config.exhaustAfterfire.inductionActivationTemperatureK);
        assignIfPresent(afterfire, "induction_pressure_exponent", config.exhaustAfterfire.inductionPressureExponent);
        assignIfPresent(afterfire, "induction_equivalence_ratio_exponent", config.exhaustAfterfire.inductionEquivalenceRatioExponent);
        assignIfPresent(afterfire, "induction_decay_time_s", config.exhaustAfterfire.inductionDecayTimeSeconds);
        assignIfPresent(afterfire, "minimum_equivalence_ratio", config.exhaustAfterfire.minimumEquivalenceRatio);
        assignIfPresent(afterfire, "maximum_equivalence_ratio", config.exhaustAfterfire.maximumEquivalenceRatio);
        assignIfPresent(afterfire, "quench_temperature_k", config.exhaustAfterfire.quenchTemperatureK);
        assignIfPresent(afterfire, "overrun_spark_advance_deg", config.exhaustAfterfire.overrunSparkAdvanceDegrees);
        assignIfPresent(afterfire, "pocket_mixing_time_s", config.exhaustAfterfire.pocketMixingTimeSeconds);
        assignIfPresent(afterfire, "overrun_spark_cut_fraction", config.exhaustAfterfire.overrunSparkCutFraction);
        assignIfPresent(afterfire, "overrun_air_charge", config.exhaustAfterfire.overrunAirCharge);
        assignIfPresent(afterfire, "burn_duration_s", config.exhaustAfterfire.burnDurationSeconds);
        assignIfPresent(afterfire, "overrun_firing_rate_hz", config.exhaustAfterfire.overrunFiringRateHz);
    }
    if (const auto acoustics = engine["runner_acoustics"]) {
        assignIfPresent(acoustics, "enabled", config.runnerAcoustics.enabled);
        assignIfPresent(acoustics, "damping_ratio", config.runnerAcoustics.dampingRatio);
        assignIfPresent(acoustics, "coupling_gain", config.runnerAcoustics.couplingGain);
        assignIfPresent(acoustics, "maximum_pressure_amplitude_kpa", config.runnerAcoustics.maximumPressureAmplitudeKpa);
    }
    if (const auto structuralNvh = engine["structural_nvh"])
        config.structuralNvh =
            decodeStructuralNvh(structuralNvh);
    if (engine["fuel_properties"]) config.fuelProperties = decodeFuel(engine["fuel_properties"]);
    if (const auto crankJournals = engine["crank_journals"]) {
        config.crankJournals.clear();
        for (const auto& journal : crankJournals)
            config.crankJournals.push_back({ journal["id"].as<std::uint32_t>(),
                journal["angle_deg"].as<double>(), journal["throw_mm"].as<double>(),
                journal["crankshaft_id"].as<std::uint32_t>(1) });
    }
    if (const auto crankshafts = engine["crankshafts"]) {
        config.crankshafts.clear();
        for (const auto& item : crankshafts) {
            CrankshaftConfig crankshaft;
            crankshaft.id = item["id"].as<std::uint32_t>();
            assignIfPresent(item, "position_x_mm", crankshaft.positionXMm);
            assignIfPresent(item, "position_y_mm", crankshaft.positionYMm);
            assignIfPresent(item, "phase_offset_deg", crankshaft.phaseOffsetDegrees);
            assignIfPresent(item, "rotation_ratio", crankshaft.rotationRatio);
            assignIfPresent(item, "mass_kg", crankshaft.massKg);
            assignIfPresent(item, "flywheel_mass_kg", crankshaft.flywheelMassKg);
            assignIfPresent(item, "moment_of_inertia_kg_m2", crankshaft.momentOfInertiaKgM2);
            assignIfPresent(item, "friction_torque_nm", crankshaft.frictionTorqueNm);
            config.crankshafts.push_back(crankshaft);
        }
    }
    if (const auto paths = engine["intake_paths"]) {
        config.intakePaths.clear();
        for (const auto& item : paths) {
            IntakePathConfig pathConfig;
            pathConfig.id = item["id"].as<std::uint32_t>();
            pathConfig.cylinderIds = item["cylinder_ids"].as<std::vector<std::uint32_t>>();
            if (const auto geometry = item["geometry"]) {
                assignIfPresent(geometry, "plenum_volume_l", pathConfig.geometry.plenumVolumeLitres);
                assignIfPresent(geometry, "throttle_diameter_mm", pathConfig.geometry.throttleDiameterMm);
                assignIfPresent(geometry, "throttle_count", pathConfig.geometry.throttleCount);
                assignIfPresent(geometry, "throttle_discharge_coefficient", pathConfig.geometry.throttleDischargeCoefficient);
                assignCarburettor(geometry, pathConfig.geometry.carburettor);
                assignIfPresent(geometry, "runner_length_mm", pathConfig.geometry.runnerLengthMm);
                assignIfPresent(geometry, "runner_diameter_mm", pathConfig.geometry.runnerDiameterMm);
                assignIfPresent(geometry, "runner_plenum_diameter_mm", pathConfig.geometry.runnerPlenumDiameterMm);
                assignIfPresent(geometry, "airbox_volume_l", pathConfig.geometry.airboxVolumeLitres);
                assignIfPresent(geometry, "pod_filter", pathConfig.geometry.podFilter);
                assignIfPresent(geometry, "individual_throttles", pathConfig.geometry.individualThrottles);
                assignIfPresent(geometry, "throttle_distance_from_valve_mm", pathConfig.geometry.throttleDistanceFromValveMm);
                assignIfPresent(geometry, "inlet_duct_length_mm", pathConfig.geometry.inletDuctLengthMm);
                assignIfPresent(geometry, "inlet_duct_diameter_mm", pathConfig.geometry.inletDuctDiameterMm);
                assignIfPresent(geometry, "bellmouth_diameter_mm", pathConfig.geometry.bellmouthDiameterMm);
                assignIfPresent(geometry, "idle_bypass_area_mm2", pathConfig.geometry.idleBypassAreaMm2);
                assignIfPresent(geometry, "closed_throttle_leak_mm2", pathConfig.geometry.closedThrottleLeakageAreaMm2);
                assignIfPresent(geometry, "throttle_gamma", pathConfig.geometry.throttleGamma);
            }
            config.intakePaths.push_back(std::move(pathConfig));
        }
    }
    if (const auto banks = engine["banks"]) {
        config.banks.clear();
        for (const auto& bankNode : banks) {
            CylinderBankConfig bank;
            bank.id = bankNode["id"].as<std::uint32_t>();
            bank.angleDegrees = bankNode["angle_deg"].as<double>(0.0);
            bank.cylinderIds = bankNode["cylinder_ids"].as<std::vector<std::uint32_t>>();
            bank.intakeId = bankNode["intake_id"].as<std::uint32_t>(0);
            bank.exhaustPathId = bankNode["exhaust_path_id"].as<std::uint32_t>(0);
            bank.camshafts = bankNode["camshafts"] ? decodeCamshafts(bankNode["camshafts"]) : config.camshafts;
            config.banks.push_back(std::move(bank));
        }
    }
    if (const auto observer = engine["acoustic_observer"]) {
        if (observer["left_microphone_m"])
            config.acousticObserver.leftMicrophoneM = decodePoint(
                observer["left_microphone_m"],
                config.acousticObserver.leftMicrophoneM);
        if (observer["right_microphone_m"])
            config.acousticObserver.rightMicrophoneM = decodePoint(
                observer["right_microphone_m"],
                config.acousticObserver.rightMicrophoneM);
        assignIfPresent(observer, "sound_speed_mps",
            config.acousticObserver.soundSpeedMps);
        assignIfPresent(observer, "listening_distance_m",
            config.acousticObserver.listeningDistanceM);
    }
    if (const auto paths = engine["exhaust_paths"]) {
        config.exhaustPaths.clear();
        for (const auto& pathNode : paths) {
            ExhaustPathConfig pathConfig;
            pathConfig.id = pathNode["id"].as<std::uint32_t>();
            pathConfig.cylinderIds = pathNode["cylinder_ids"].as<std::vector<std::uint32_t>>();
            pathConfig.geometry = pathNode["geometry"] ? decodeExhaust(pathNode["geometry"]) : config.exhaust;
            pathConfig.impulseResponsePath = pathNode["impulse_response"].as<std::string>("");
            pathConfig.audioVolume = pathNode["audio_volume"].as<double>(1.0);
            pathConfig.turbocharger = pathNode["turbocharger"].as<std::int32_t>(-1);
            if (pathNode["acoustic_position_m"])
                pathConfig.acousticPositionM = decodePoint(
                    pathNode["acoustic_position_m"]);
            if (pathNode["acoustic_axis"])
                pathConfig.acousticAxis = decodePoint(
                    pathNode["acoustic_axis"], pathConfig.acousticAxis);
            pathConfig.acousticTermination = pathNode["acoustic_termination"]
                .as<std::string>("unflanged") == "flanged"
                ? AcousticTerminationType::flanged
                : AcousticTerminationType::unflanged;
            if (const auto graph = pathNode["graph"])
                pathConfig.network = decodeExhaustNetwork(graph);
            config.exhaustPaths.push_back(std::move(pathConfig));
        }
    }

    if (config.banks.empty()) {
        if (config.layout == EngineLayout::vLayout || config.layout == EngineLayout::flat) {
            CylinderBankConfig left { 1, -config.bankAngleDegrees * 0.5, {}, config.camshafts, 0, 1 };
            CylinderBankConfig right { 2, config.bankAngleDegrees * 0.5, {}, config.camshafts, 0, 1 };
            for (auto& cylinder : config.cylinders) {
                auto& bank = cylinder.id % 2U == 0U ? right : left;
                bank.cylinderIds.push_back(cylinder.id);
                cylinder.bankId = bank.id;
            }
            config.banks = { std::move(left), std::move(right) };
        } else if (config.layout == EngineLayout::radial) {
            // A radial's bank angle is per cylinder. Grouping every cylinder
            // into the generic zero-degree inline bank makes bankAngleFor()
            // prefer that bank over each authored bank_offset_deg; all pistons
            // then move in phase while their valve/firing phases remain spread
            // around 720 degrees. The result is not a cosmetic layout error:
            // most cylinders open their valves on the wrong piston stroke.
            config.banks.reserve(config.cylinders.size());
            for (auto& cylinder : config.cylinders) {
                CylinderBankConfig bank {
                    cylinder.id,
                    cylinder.bankOffsetDegrees,
                    { cylinder.id },
                    config.camshafts,
                    0,
                    1,
                };
                cylinder.bankId = bank.id;
                config.banks.push_back(std::move(bank));
            }
        } else {
            CylinderBankConfig bank { 1, 0.0, {}, config.camshafts, 0, 1 };
            for (auto& cylinder : config.cylinders) { bank.cylinderIds.push_back(cylinder.id); cylinder.bankId = 1; }
            config.banks.push_back(std::move(bank));
        }
    }
    if (config.exhaustPaths.empty()) {
        ExhaustPathConfig pathConfig;
        pathConfig.id = 1;
        pathConfig.geometry = config.exhaust;
        pathConfig.inheritsGlobalGeometry = true;
        for (const auto& cylinder : config.cylinders) pathConfig.cylinderIds.push_back(cylinder.id);
        config.exhaustPaths.push_back(std::move(pathConfig));
    }
    // A rotary's paths list each rotor's three faces together (validated).
    for (auto& exhaustPath : config.exhaustPaths)
        compileCatalogueExhaustPath(exhaustPath, exhaustPresetKey,
            config.cycle == EngineCycle::rotary ? 3U : 1U);

    normaliseEngineConfig(config);
    if (repairs != nullptr) *repairs = repairEngineConfigRanges(config);
    if (const auto error = validateEngineConfig(config)) throw std::runtime_error(*error);
    return config;
}

[[nodiscard]] PartsLibrary loadParts(const std::filesystem::path& root) {
    const auto partsRoot = root / "parts";
    return {
        loadPartMap<FuelConfig>(partsRoot / "fuels.yaml", decodeFuel),
        loadPartMap<InjectionConfig>(partsRoot / "injections.yaml", decodeInjection),
        loadPartMap<CamshaftConfig>(partsRoot / "camshafts.yaml", decodeCamshafts),
        loadPartMap<ExhaustConfig>(partsRoot / "exhausts.yaml", decodeExhaust),
        loadPartMap<TransmissionConfig>(partsRoot / "transmissions.yaml", decodeTransmission),
        loadPartMap<VehicleConfig>(partsRoot / "vehicles.yaml", decodeVehicle)
    };
}
} // namespace

PartsLibrary loadPartsLibrary(const std::filesystem::path& rootDirectory) {
    return loadParts(rootDirectory);
}

std::vector<FuelPreset> loadFuelPresets(const std::filesystem::path& rootDirectory) {
    std::vector<FuelPreset> presets;
    const auto file = rootDirectory / "parts" / "fuels.yaml";
    if (!std::filesystem::exists(file)) return presets;
    // yaml-cpp keeps a map's keys in file order.
    for (const auto& item : loadYamlFile(file)) {
        FuelPreset preset;
        preset.key = item.first.as<std::string>();
        preset.properties = decodeFuel(item.second);
        assignIfPresent(item.second, "octane_rating", preset.octaneRating);
        assignIfPresent(item.second, "latent_heat_kj_per_kg", preset.latentHeatKjPerKg);
        presets.push_back(std::move(preset));
    }
    return presets;
}

void compileLegacyExhaustPath(ExhaustPathConfig& path, std::string_view presetKey, std::size_t facesPerPort) {
    compileCatalogueExhaustPath(path, presetKey, facesPerPort);
}

AudioVoicingLoadResult loadAudioVoicing(
    const std::filesystem::path& rootDirectory,
    std::string_view family,
    std::string_view engineKey) {
    AudioVoicingLoadResult result;
    const auto voicingRoot = rootDirectory / "voicing";
    const std::array candidates {
        voicingRoot / "default.yaml",
        voicingRoot / "families" / pathFromUtf8(voicingFileKey(family) + ".yaml"),
        voicingRoot / "engines" / pathFromUtf8(voicingFileKey(engineKey) + ".yaml")
    };
    try {
        for (const auto& file : candidates) {
            if (file.filename() == ".yaml" || !std::filesystem::exists(file))
                continue;
            applyVoicingFile(file, result.voicing);
            result.sources.push_back(file);
        }
    } catch (const std::exception& error) {
        result.voicing = {};
        result.sources.clear();
        result.error = error.what();
    }
    return result;
}

std::filesystem::file_time_type audioVoicingRevision(
    const std::filesystem::path& rootDirectory) noexcept {
    const auto voicingRoot = rootDirectory / "voicing";
    auto revision = std::filesystem::file_time_type::min();
    std::error_code error;
    if (!std::filesystem::is_directory(voicingRoot, error)) return revision;
    for (std::filesystem::recursive_directory_iterator iterator(
             voicingRoot,
             std::filesystem::directory_options::skip_permission_denied,
             error), end;
         iterator != end && !error; iterator.increment(error)) {
        if (!iterator->is_regular_file(error)) continue;
        const auto updated = iterator->last_write_time(error);
        if (!error) revision = std::max(revision, updated);
    }
    return revision;
}

EngineCatalogLoadResult loadEngineCatalog(const std::filesystem::path& rootDirectory) {
    EngineCatalogLoadResult result;
    const auto enginesRoot = rootDirectory / "engines";
    if (!std::filesystem::exists(enginesRoot)) {
        result.errors.push_back("Engine catalog not found: " + pathText(enginesRoot));
        return result;
    }

    PartsLibrary parts;
    try {
        parts = loadParts(rootDirectory);
    } catch (const std::exception& error) {
        result.errors.push_back(std::string("Failed to load parts library: ") + error.what());
        return result;
    }

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(enginesRoot)) {
        if (entry.is_regular_file() && entry.path().extension() == ".yaml") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        try {
            EngineCatalogEntry entry;
            std::vector<std::string> repairs;
            entry.config = decodeEngineFile(file, parts, &repairs);
            for (const auto& repair : repairs)
                result.warnings.push_back(pathText(file.filename()) + ": " + repair);
            entry.sourcePath = file;
            if (const auto document = loadYamlFile(file); document["family"])
                entry.family = document["family"].as<std::string>();
            entry.config.audioVoicingFamily = entry.family;
            entry.config.audioVoicingKey = pathText(file.stem());
            const auto voicing = loadAudioVoicing(rootDirectory, entry.family,
                entry.config.audioVoicingKey);
            if (voicing)
                entry.config.audioVoicing = voicing.voicing;
            else
                result.errors.push_back(pathText(file.filename())
                    + " voicing: " + voicing.error);
            result.entries.push_back(std::move(entry));
        } catch (const std::exception& error) {
            result.errors.push_back(pathText(file.filename()) + ": " + error.what());
        }
    }
    return result;
}

std::vector<EngineConfig> makeCatalogOrBasePresets(const std::filesystem::path& rootDirectory) {
    auto loaded = loadEngineCatalog(rootDirectory);
    if (loaded.entries.empty()) return makeBaseEnginePresets();
    std::vector<EngineConfig> configs;
    configs.reserve(loaded.entries.size());
    for (auto& entry : loaded.entries) configs.push_back(std::move(entry.config));
    return configs;
}

EngineCatalogSelectionResult selectSingleEngineCatalogEntry(
    const std::vector<EngineCatalogEntry>& entries,
    std::string_view selector) {
    EngineCatalogSelectionResult result;
    if (selector.empty()) return result;

    const auto lowercase = [](std::string_view text) {
        std::string lowered(text);
        std::transform(lowered.begin(), lowered.end(), lowered.begin(),
            [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
        return lowered;
    };
    const auto requested = lowercase(selector);
    const auto addIfMissing = [](auto& matches, const EngineCatalogEntry& entry) {
        if (std::find(matches.begin(), matches.end(), &entry) == matches.end())
            matches.push_back(&entry);
    };

    for (const auto& entry : entries) {
        const auto key = lowercase(entry.config.audioVoicingKey);
        const auto stem = lowercase(pathText(entry.sourcePath.stem()));
        const auto name = lowercase(entry.config.name);
        if (requested == key || requested == stem || requested == name)
            addIfMissing(result.matches, entry);
    }

    if (!result.matches.empty()) {
        result.exactMatch = true;
    } else {
        for (const auto& entry : entries) {
            const auto key = lowercase(entry.config.audioVoicingKey);
            const auto stem = lowercase(pathText(entry.sourcePath.stem()));
            const auto name = lowercase(entry.config.name);
            if (key.find(requested) != std::string::npos
                    || stem.find(requested) != std::string::npos
                    || name.find(requested) != std::string::npos)
                addIfMissing(result.matches, entry);
        }
    }

    if (result.matches.size() == 1) {
        result.status = EngineCatalogSelectionStatus::unique;
        result.entry = result.matches.front();
    } else if (!result.matches.empty()) {
        result.status = EngineCatalogSelectionStatus::ambiguous;
    }
    return result;
}

} // namespace enginelab
