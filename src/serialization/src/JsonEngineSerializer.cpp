#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include "EngineKeyTracking.hpp"
#include <enginelab/foundation/TwoStrokePorts.hpp>
#include <enginelab/serialization/EngineFileVersion.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>

namespace enginelab {
namespace {
// Every object remembers the keys the decoder asked of it (EngineKeyTracking).
using Json = detail::TrackedJson;

/** The keys read as whole numbers (std::uint32_t). nlohmann converts 1.9
 *  to 1 and 4294967305 to 9 without a word, so an invalid value became
 *  another valid one (audit DR-08): they are checked before they are read. */
constexpr std::array<std::string_view, 25> wholeNumberKeys {
    "schema_version", "id", "bank_id", "crank_journal_id", "crankshaft_id",
    "cylinder_id", "cylinder_ids", "exhaust_path_id", "intake_id",
    "master_cylinder_id", "from_component_id", "to_component_id",
    "from_port", "to_port", "firing_order", "intake_valve_count",
    "exhaust_valve_count", "compressor_blade_count", "turbine_blade_count",
    "supercharger_lobe_count", "turbocharger_count", "ignition_site_count",
    "rotor_count", "stage_count", "throttle_count" };

[[nodiscard]] bool isWholeNumberKey(std::string_view key) {
    for (const auto name : wholeNumberKeys)
        if (name == key) return true;
    return false;
}

[[nodiscard]] bool isUnsigned32(const Json& value) {
    if (value.is_number_unsigned())
        return value.get<std::uint64_t>() <= std::numeric_limits<std::uint32_t>::max();
    if (value.is_number_integer()) {
        const auto signedValue = value.get<std::int64_t>();
        return signedValue >= 0 && signedValue <= std::numeric_limits<std::uint32_t>::max();
    }
    if (value.is_number_float()) {
        const auto number = value.get<double>();
        return std::isfinite(number) && number == std::floor(number) && number >= 0.0
            && number <= static_cast<double>(std::numeric_limits<std::uint32_t>::max());
    }
    return true; // not a number: the read itself names the wrong type
}

/** The first whole-number key holding a fraction, a negative or a value past
 *  std::uint32_t, anywhere under `node`. */
[[nodiscard]] std::optional<std::string> wholeNumberError(const Json& node) {
    if (node.is_array()) {
        for (const auto& item : node)
            if (auto error = wholeNumberError(item)) return error;
        return std::nullopt;
    }
    if (!node.is_object()) return std::nullopt;
    for (const auto& [key, value] : node.items()) {
        if (isWholeNumberKey(key)) {
            const auto bad = value.is_array()
                ? std::any_of(value.begin(), value.end(), [](const Json& item) { return !isUnsigned32(item); })
                : !isUnsigned32(value);
            if (bad)
                return "Engine value is not a whole number from 0 to 4294967295: " + key + " = " + value.dump();
        }
        if (auto error = wholeNumberError(value)) return error;
    }
    return std::nullopt;
}
[[nodiscard]] std::uint8_t decodeOptionalCrossoverPort(
    const Json& object, const char* key) {
    if (!object.contains(key)) return unspecifiedExhaustComponentPort;
    const auto value = object.at(key).get<unsigned>();
    // 0 and 1 are a crossover's ports, 2 a merge's or a splitter's side
    // branch (an H-pipe's balance pipe); validation says which fits where.
    if (value > exhaustSideBranchPort)
        throw std::invalid_argument(
            std::string("Exhaust port must be 0, 1 or 2 (a side branch): ") + key);
    return static_cast<std::uint8_t>(value);
}
[[nodiscard]] std::string cycleName(EngineCycle value) {
    return value == EngineCycle::fourStroke ? "four_stroke" : value == EngineCycle::rotary ? "rotary" : "two_stroke";
}
[[nodiscard]] std::string fuelName(FuelType value) { return value == FuelType::gasoline ? "gasoline" : "diesel"; }
[[nodiscard]] std::string injectionModeName(InjectionMode value) { return value == InjectionMode::port ? "port" : "direct"; }
[[nodiscard]] const char* afterfireStrategyName(
    ExhaustAfterfireStrategy value) noexcept {
    switch (value) {
    case ExhaustAfterfireStrategy::cleanDfco: return "clean_dfco";
    case ExhaustAfterfireStrategy::lateSparkOverrun:
        return "late_spark_overrun";
    }
    return "clean_dfco";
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
[[nodiscard]] std::string rodTypeName(ConnectingRodType value) {
    if (value == ConnectingRodType::master) return "master";
    if (value == ConnectingRodType::articulated) return "articulated";
    return "conventional";
}
[[nodiscard]] std::string forcedInductionTypeName(ForcedInductionType value) {
    return value == ForcedInductionType::supercharger ? "supercharger" : "turbocharger";
}
[[nodiscard]] const char* drivenAxleLayoutName(
    DrivenAxleLayout value) noexcept {
    switch (value) {
    case DrivenAxleLayout::front: return "front";
    case DrivenAxleLayout::rear: return "rear";
    case DrivenAxleLayout::all: return "all";
    }
    return "rear";
}
[[nodiscard]] DrivenAxleLayout decodeDrivenAxleLayout(
    std::string_view value) {
    if (value == "front") return DrivenAxleLayout::front;
    if (value == "rear") return DrivenAxleLayout::rear;
    if (value == "all") return DrivenAxleLayout::all;
    throw std::invalid_argument(
        "Unknown driven axle layout: " + std::string(value));
}
[[nodiscard]] const char* structuralNvhProvenanceName(
    StructuralNvhProvenance value) noexcept {
    switch (value) {
    case StructuralNvhProvenance::estimatedFamily:
        return "estimated_family";
    case StructuralNvhProvenance::calculatedGeometry:
        return "calculated_geometry";
    case StructuralNvhProvenance::measured: return "measured";
    }
    return "estimated_family";
}
[[nodiscard]] StructuralNvhProvenance decodeStructuralNvhProvenance(
    std::string_view value) {
    if (value == "estimated_family")
        return StructuralNvhProvenance::estimatedFamily;
    if (value == "calculated_geometry")
        return StructuralNvhProvenance::calculatedGeometry;
    if (value == "measured")
        return StructuralNvhProvenance::measured;
    throw std::invalid_argument(
        "Unknown structural NVH provenance: " + std::string(value));
}
[[nodiscard]] const char* structuralModeDriveName(
    StructuralModeDrive value) noexcept {
    switch (value) {
    case StructuralModeDrive::headGas: return "head_gas";
    case StructuralModeDrive::bearingAxial: return "bearing_axial";
    case StructuralModeDrive::bearingLateral: return "bearing_lateral";
    case StructuralModeDrive::torsion: return "torsion";
    }
    return "head_gas";
}
[[nodiscard]] StructuralModeDrive decodeStructuralModeDrive(
    std::string_view value) {
    if (value == "head_gas") return StructuralModeDrive::headGas;
    if (value == "bearing_axial")
        return StructuralModeDrive::bearingAxial;
    if (value == "bearing_lateral")
        return StructuralModeDrive::bearingLateral;
    if (value == "torsion") return StructuralModeDrive::torsion;
    throw std::invalid_argument(
        "Unknown structural mode drive: " + std::string(value));
}
[[nodiscard]] Json carburettorJson(const CarburettorConfig& carburettor) {
    return Json{
        {"enabled", carburettor.enabled},
        {"venturi_diameter_mm", carburettor.venturiDiameterMm},
        {"main_jet_flow_number", carburettor.mainJetFlowNumber},
        {"pilot_jet_flow_number", carburettor.pilotJetFlowNumber},
        {"pilot_circuit_factor", carburettor.pilotCircuitFactor},
        {"needle_clip_position", carburettor.needleClipPosition},
        {"fixed_venturi", carburettor.fixedVenturi},
        {"air_screw_turns", carburettor.airScrewTurns},
        {"idle_screw_turns", carburettor.idleScrewTurns},
        {"jet_lift_mm", carburettor.jetLiftMm},
        {"jet_discharge_coefficient", carburettor.jetDischargeCoefficient},
        {"wall_film_fraction", carburettor.wallFilmFraction},
        {"wall_film_time_constant_s", carburettor.wallFilmTimeConstantSeconds},
        {"accelerator_pump_stroke_cc", carburettor.acceleratorPumpStrokeCc},
        {"accelerator_pump_time_constant_s", carburettor.acceleratorPumpTimeConstantSeconds},
        {"starter_jet_flow_number", carburettor.starterJetFlowNumber},
    };
}

void readCarburettor(const Json& intake, CarburettorConfig& carburettor) {
    if (!intake.contains("carburettor")) return;
    const auto& node = intake.at("carburettor");
    carburettor.enabled = node.value("enabled", carburettor.enabled);
    carburettor.venturiDiameterMm = node.value("venturi_diameter_mm", carburettor.venturiDiameterMm);
    carburettor.mainJetFlowNumber = node.value("main_jet_flow_number", carburettor.mainJetFlowNumber);
    carburettor.pilotJetFlowNumber = node.value("pilot_jet_flow_number", carburettor.pilotJetFlowNumber);
    carburettor.pilotCircuitFactor = node.value("pilot_circuit_factor", carburettor.pilotCircuitFactor);
    carburettor.needleClipPosition = node.value("needle_clip_position", carburettor.needleClipPosition);
    carburettor.fixedVenturi = node.value("fixed_venturi", carburettor.fixedVenturi);
    carburettor.airScrewTurns = node.value("air_screw_turns", carburettor.airScrewTurns);
    carburettor.idleScrewTurns = node.value("idle_screw_turns", carburettor.idleScrewTurns);
    carburettor.jetLiftMm = node.value("jet_lift_mm", carburettor.jetLiftMm);
    carburettor.jetDischargeCoefficient = node.value("jet_discharge_coefficient", carburettor.jetDischargeCoefficient);
    carburettor.wallFilmFraction = node.value("wall_film_fraction", carburettor.wallFilmFraction);
    carburettor.wallFilmTimeConstantSeconds = node.value("wall_film_time_constant_s", carburettor.wallFilmTimeConstantSeconds);
    carburettor.acceleratorPumpStrokeCc = node.value("accelerator_pump_stroke_cc", carburettor.acceleratorPumpStrokeCc);
    carburettor.acceleratorPumpTimeConstantSeconds = node.value("accelerator_pump_time_constant_s", carburettor.acceleratorPumpTimeConstantSeconds);
    carburettor.starterJetFlowNumber = node.value("starter_jet_flow_number", carburettor.starterJetFlowNumber);
}

[[nodiscard]] Json structuralNvhJson(
    const StructuralNvhConfig& config) {
    auto modes = Json::array();
    for (const auto& mode : config.modes)
        modes.push_back({
            { "name", mode.name },
            { "drive", structuralModeDriveName(mode.drive) },
            { "frequency_hz", mode.frequencyHz },
            { "damping_ratio", mode.dampingRatio },
            { "modal_mass_kg", mode.modalMassKg },
            { "radiating_area_m2", mode.radiatingAreaM2 },
            { "radiation_efficiency", mode.radiationEfficiency },
            { "surface_velocity_rms_scale",
                mode.surfaceVelocityRmsScale },
            { "torque_radius_m", mode.torqueRadiusM },
            { "cylinder_participation",
                mode.cylinderParticipation },
        });
    return {
        { "provenance",
            structuralNvhProvenanceName(config.provenance) },
        { "source", config.source },
        { "modes", std::move(modes) },
    };
}
[[nodiscard]] StructuralNvhConfig decodeStructuralNvh(
    const Json& encoded) {
    StructuralNvhConfig config;
    config.provenance = decodeStructuralNvhProvenance(
        encoded.value("provenance",
            std::string { "estimated_family" }));
    config.source = encoded.value("source", std::string {});
    if (!encoded.contains("modes")) return config;
    for (const auto& item : encoded.at("modes")) {
        StructuralModeConfig mode;
        mode.name = item.at("name").get<std::string>();
        mode.drive = decodeStructuralModeDrive(
            item.at("drive").get<std::string>());
        mode.frequencyHz = item.at("frequency_hz").get<double>();
        mode.dampingRatio =
            item.at("damping_ratio").get<double>();
        mode.modalMassKg = item.at("modal_mass_kg").get<double>();
        mode.radiatingAreaM2 =
            item.at("radiating_area_m2").get<double>();
        mode.radiationEfficiency =
            item.at("radiation_efficiency").get<double>();
        mode.surfaceVelocityRmsScale =
            item.at("surface_velocity_rms_scale").get<double>();
        mode.torqueRadiusM =
            item.at("torque_radius_m").get<double>();
        mode.cylinderParticipation =
            item.at("cylinder_participation")
                .get<std::vector<double>>();
        config.modes.push_back(std::move(mode));
    }
    return config;
}
[[nodiscard]] const char* exhaustComponentTypeName(ExhaustComponentType value) noexcept {
    switch (value) {
    case ExhaustComponentType::pipe: return "pipe";
    case ExhaustComponentType::merge: return "merge";
    case ExhaustComponentType::splitter: return "splitter";
    case ExhaustComponentType::resonator: return "resonator";
    case ExhaustComponentType::muffler: return "muffler";
    case ExhaustComponentType::catalyst: return "catalyst";
    case ExhaustComponentType::outlet: return "outlet";
    case ExhaustComponentType::crossover: return "crossover";
    }
    return "pipe";
}
[[nodiscard]] std::optional<ExhaustComponentType> decodeExhaustComponentType(std::string_view value) noexcept {
    if (value == "pipe") return ExhaustComponentType::pipe;
    if (value == "merge") return ExhaustComponentType::merge;
    if (value == "splitter") return ExhaustComponentType::splitter;
    if (value == "resonator") return ExhaustComponentType::resonator;
    if (value == "muffler") return ExhaustComponentType::muffler;
    if (value == "catalyst") return ExhaustComponentType::catalyst;
    if (value == "outlet") return ExhaustComponentType::outlet;
    if (value == "crossover") return ExhaustComponentType::crossover;
    return std::nullopt;
}
[[nodiscard]] const char* terminationName(AcousticTerminationType value) noexcept {
    return value == AcousticTerminationType::flanged ? "flanged" : "unflanged";
}
[[nodiscard]] AcousticTerminationType decodeTermination(std::string_view value) noexcept {
    return value == "flanged" ? AcousticTerminationType::flanged
                              : AcousticTerminationType::unflanged;
}
[[nodiscard]] Json pointJson(const AcousticPoint3M& point) {
    return { { "x", point.x }, { "y", point.y }, { "z", point.z } };
}
[[nodiscard]] AcousticPoint3M decodePoint(
    const Json& value, AcousticPoint3M fallback = {}) {
    return { value.value("x", fallback.x), value.value("y", fallback.y),
        value.value("z", fallback.z) };
}
[[nodiscard]] std::string layoutName(EngineLayout value) {
    switch (value) {
    case EngineLayout::inlineLayout: return "inline";
    case EngineLayout::vLayout: return "v";
    case EngineLayout::flat: return "flat";
    case EngineLayout::radial: return "radial";
    case EngineLayout::custom: return "custom";
    }
    return "custom";
}

[[nodiscard]] Json liftProfileJson(const std::vector<ValveLiftSample>& profile) {
    Json output = Json::array();
    for (const auto& sample : profile)
        output.push_back({ { "angle_deg", sample.angleDegrees }, { "lift_mm", sample.liftMm } });
    return output;
}

[[nodiscard]] std::vector<ValveLiftSample> decodeLiftProfile(const Json& values) {
    std::vector<ValveLiftSample> profile;
    profile.reserve(values.size());
    for (const auto& sample : values)
        profile.push_back({ sample.at("angle_deg").get<double>(), sample.at("lift_mm").get<double>() });
    return profile;
}

[[nodiscard]] Json camshaftJson(const CamshaftConfig& cams) {
    Json intakeFlowCurve = Json::array();
    for (const auto& sample : cams.intakeFlowCurve)
        intakeFlowCurve.push_back({ { "lift_mm", sample.liftMm }, { "discharge_coefficient", sample.dischargeCoefficient } });
    Json exhaustFlowCurve = Json::array();
    for (const auto& sample : cams.exhaustFlowCurve)
        exhaustFlowCurve.push_back({ { "lift_mm", sample.liftMm }, { "discharge_coefficient", sample.dischargeCoefficient } });
    Json continuousSamples = Json::array();
    for (const auto& sample : cams.continuousControl.samples)
        continuousSamples.push_back({ { "rpm", sample.rpm }, { "load", sample.load },
            { "intake_advance_deg", sample.intakeAdvanceDegrees },
            { "exhaust_advance_deg", sample.exhaustAdvanceDegrees }, { "lift_multiplier", sample.liftMultiplier } });
    Json json = { {"intake_duration_deg", cams.intakeDurationDegrees}, {"exhaust_duration_deg", cams.exhaustDurationDegrees},
        {"intake_lift_mm", cams.intakeLiftMm}, {"exhaust_lift_mm", cams.exhaustLiftMm},
        {"intake_centerline_deg", cams.intakeCenterlineDegrees}, {"exhaust_centerline_deg", cams.exhaustCenterlineDegrees},
        {"intake_flow_coefficient", cams.intakeFlowCoefficient}, {"exhaust_flow_coefficient", cams.exhaustFlowCoefficient},
        {"intake_lift_profile", liftProfileJson(cams.intakeLiftProfile)},
        {"exhaust_lift_profile", liftProfileJson(cams.exhaustLiftProfile)},
        {"variable_profile_enabled", cams.variableProfileEnabled}, {"switch_rpm", cams.switchRpm},
        {"switch_throttle", cams.switchThrottle}, {"high_intake_duration_deg", cams.highIntakeDurationDegrees},
        {"high_exhaust_duration_deg", cams.highExhaustDurationDegrees}, {"high_intake_lift_mm", cams.highIntakeLiftMm},
        {"high_exhaust_lift_mm", cams.highExhaustLiftMm},
        {"high_intake_lift_profile", liftProfileJson(cams.highIntakeLiftProfile)},
        {"high_exhaust_lift_profile", liftProfileJson(cams.highExhaustLiftProfile)},
        {"intake_flow_curve", intakeFlowCurve}, {"exhaust_flow_curve", exhaustFlowCurve},
        {"continuous_control", {{"enabled", cams.continuousControl.enabled},
            {"response_frequency_hz", cams.continuousControl.responseFrequencyHz}, {"samples", continuousSamples}}} };
    if (cams.exhaustPortHeadAreaFraction > 0.0)
        json["exhaust_port_head_area_fraction"] = cams.exhaustPortHeadAreaFraction;
    if (cams.exhaustPortDiameterMm > 0.0) json["exhaust_port_diameter_mm"] = cams.exhaustPortDiameterMm;
    return json;
}

[[nodiscard]] CamshaftConfig decodeCamshaft(const Json& cams) {
    CamshaftConfig value;
    value.intakeDurationDegrees = cams.value("intake_duration_deg", value.intakeDurationDegrees);
    value.exhaustDurationDegrees = cams.value("exhaust_duration_deg", value.exhaustDurationDegrees);
    value.intakeLiftMm = cams.value("intake_lift_mm", value.intakeLiftMm);
    value.exhaustLiftMm = cams.value("exhaust_lift_mm", value.exhaustLiftMm);
    value.intakeCenterlineDegrees = cams.value("intake_centerline_deg", value.intakeCenterlineDegrees);
    value.exhaustCenterlineDegrees = cams.value("exhaust_centerline_deg", value.exhaustCenterlineDegrees);
    value.intakeFlowCoefficient = cams.value("intake_flow_coefficient", value.intakeFlowCoefficient);
    value.exhaustFlowCoefficient = cams.value("exhaust_flow_coefficient", value.exhaustFlowCoefficient);
    value.exhaustPortHeadAreaFraction = cams.value("exhaust_port_head_area_fraction", 0.0);
    value.exhaustPortDiameterMm = cams.value("exhaust_port_diameter_mm", 0.0);
    value.variableProfileEnabled = cams.value("variable_profile_enabled", false);
    value.switchRpm = cams.value("switch_rpm", value.switchRpm);
    value.switchThrottle = cams.value("switch_throttle", value.switchThrottle);
    value.highIntakeDurationDegrees = cams.value("high_intake_duration_deg", value.highIntakeDurationDegrees);
    value.highExhaustDurationDegrees = cams.value("high_exhaust_duration_deg", value.highExhaustDurationDegrees);
    value.highIntakeLiftMm = cams.value("high_intake_lift_mm", value.highIntakeLiftMm);
    value.highExhaustLiftMm = cams.value("high_exhaust_lift_mm", value.highExhaustLiftMm);
    if (cams.contains("intake_lift_profile")) value.intakeLiftProfile = decodeLiftProfile(cams.at("intake_lift_profile"));
    if (cams.contains("exhaust_lift_profile")) value.exhaustLiftProfile = decodeLiftProfile(cams.at("exhaust_lift_profile"));
    if (cams.contains("high_intake_lift_profile")) value.highIntakeLiftProfile = decodeLiftProfile(cams.at("high_intake_lift_profile"));
    if (cams.contains("high_exhaust_lift_profile")) value.highExhaustLiftProfile = decodeLiftProfile(cams.at("high_exhaust_lift_profile"));
    if (cams.contains("intake_flow_curve")) for (const auto& sample : cams.at("intake_flow_curve"))
        value.intakeFlowCurve.push_back({ sample.at("lift_mm"), sample.at("discharge_coefficient") });
    if (cams.contains("exhaust_flow_curve")) for (const auto& sample : cams.at("exhaust_flow_curve"))
        value.exhaustFlowCurve.push_back({ sample.at("lift_mm"), sample.at("discharge_coefficient") });
    if (cams.contains("continuous_control")) {
        const auto& control = cams.at("continuous_control");
        value.continuousControl.enabled = control.value("enabled", false);
        value.continuousControl.responseFrequencyHz = control.value("response_frequency_hz", value.continuousControl.responseFrequencyHz);
        if (control.contains("samples")) for (const auto& sample : control.at("samples"))
            value.continuousControl.samples.push_back({ sample.at("rpm"), sample.at("load"),
                sample.at("intake_advance_deg"), sample.at("exhaust_advance_deg"), sample.at("lift_multiplier") });
    }
    return value;
}
}

namespace {
/** Writes back a setting the file held and this version does not read, where
    it stood. Not when the engine now writes that key itself, nor when its
    block is gone or its array changed length. */
void restoreUnreadSetting(Json& document, const UnreadEngineSetting& setting) {
    auto* node = &document;
    for (std::size_t depth = 0; depth < setting.path.size(); ++depth) {
        const auto& step = setting.path[depth];
        if (step.key.empty()) {
            if (!node->is_array() || node->size() != step.arraySize || step.index >= node->size()) return;
            node = &(*node)[step.index];
            continue;
        }
        if (!node->is_object()) return;
        const auto known = node->contains(step.key);
        if (depth + 1U < setting.path.size()) {
            if (!known) return;
            node = &(*node)[step.key];
        } else if (!known) {
            auto value = Json::parse(setting.json, nullptr, false);
            if (!value.is_discarded()) (*node)[step.key] = std::move(value);
        }
    }
}
} // namespace

std::string JsonEngineSerializer::encode(const EngineConfig& config) const {
    Json cylinders = Json::array();
    for (const auto& cylinder : config.cylinders) cylinders.push_back({
        {"id", cylinder.id}, {"bore_mm", cylinder.boreMm}, {"stroke_mm", cylinder.strokeMm},
        {"connecting_rod_mm", cylinder.connectingRodMm}, {"piston_mass_g", cylinder.pistonMassGrams},
        {"connecting_rod_mass_g", cylinder.connectingRodMassGrams},
        {"compression_ratio", cylinder.compressionRatio}, {"ignition_offset_deg", cylinder.ignitionOffsetDegrees},
        {"efficiency_offset", cylinder.efficiencyOffset}, {"crank_offset_deg", cylinder.crankOffsetDegrees},
        {"crank_journal_id", cylinder.crankJournalId}, {"bank_offset_deg", cylinder.bankOffsetDegrees},
        {"bank_id", cylinder.bankId}, {"intake_runner_length_mm", cylinder.intakeRunnerLengthMm},
        {"intake_runner_diameter_mm", cylinder.intakeRunnerDiameterMm},
        {"exhaust_primary_length_mm", cylinder.exhaustPrimaryLengthMm},
        {"sound_attenuation", cylinder.soundAttenuation}, {"blow_by_coefficient", cylinder.blowByCoefficient},
        {"piston_friction_coefficient", cylinder.pistonFrictionCoefficient},
        {"piston_breakaway_force_n", cylinder.pistonBreakawayForceN},
        {"piston_breakaway_velocity_mps", cylinder.pistonBreakawayVelocityMps},
        {"piston_viscous_friction_ns_per_m", cylinder.pistonViscousFrictionNsPerM},
        {"connecting_rod_type", rodTypeName(cylinder.connectingRodType)},
        {"master_cylinder_id", cylinder.masterCylinderId},
        {"articulated_journal_radius_mm", cylinder.articulatedJournalRadiusMm},
        {"articulated_journal_angle_deg", cylinder.articulatedJournalAngleDegrees},
        {"deck_height_mm", cylinder.deckHeightMm}, {"compression_height_mm", cylinder.compressionHeightMm},
        {"wrist_pin_offset_mm", cylinder.wristPinOffsetMm}, {"piston_crown_volume_cc", cylinder.pistonCrownVolumeCc},
        {"head_chamber_volume_cc", cylinder.headChamberVolumeCc},
        {"head_gasket_thickness_mm", cylinder.headGasketThicknessMm},
        {"connecting_rod_inertia_kg_m2", cylinder.connectingRodMomentOfInertiaKgM2},
        {"intake_valve_count", cylinder.intakeValveCount},
        {"exhaust_valve_count", cylinder.exhaustValveCount},
        {"intake_valve_diameter_mm", cylinder.intakeValveDiameterMm},
        {"exhaust_valve_diameter_mm", cylinder.exhaustValveDiameterMm} });
    Json crankJournals = Json::array();
    for (const auto& journal : config.crankJournals) crankJournals.push_back({
        {"id", journal.id}, {"angle_deg", journal.angleDegrees}, {"throw_mm", journal.throwMm},
        {"crankshaft_id", journal.crankshaftId} });
    Json crankshafts = Json::array();
    for (const auto& crankshaft : config.crankshafts) crankshafts.push_back({
        {"id", crankshaft.id}, {"position_x_mm", crankshaft.positionXMm}, {"position_y_mm", crankshaft.positionYMm},
        {"phase_offset_deg", crankshaft.phaseOffsetDegrees}, {"rotation_ratio", crankshaft.rotationRatio},
        {"mass_kg", crankshaft.massKg}, {"flywheel_mass_kg", crankshaft.flywheelMassKg},
        {"moment_of_inertia_kg_m2", crankshaft.momentOfInertiaKgM2},
        {"friction_torque_nm", crankshaft.frictionTorqueNm} });
    Json intakePaths = Json::array();
    for (const auto& path : config.intakePaths) intakePaths.push_back({ {"id", path.id},
        {"cylinder_ids", path.cylinderIds}, {"geometry", {{"plenum_volume_l", path.geometry.plenumVolumeLitres},
            {"throttle_diameter_mm", path.geometry.throttleDiameterMm},
            {"throttle_count", path.geometry.throttleCount},
            {"throttle_discharge_coefficient", path.geometry.throttleDischargeCoefficient},
            {"carburettor", carburettorJson(path.geometry.carburettor)},
            {"runner_length_mm", path.geometry.runnerLengthMm}, {"runner_diameter_mm", path.geometry.runnerDiameterMm},
            {"runner_plenum_diameter_mm", path.geometry.runnerPlenumDiameterMm},
            {"airbox_volume_l", path.geometry.airboxVolumeLitres},
            {"pod_filter", path.geometry.podFilter},
            {"individual_throttles", path.geometry.individualThrottles},
            {"throttle_distance_from_valve_mm", path.geometry.throttleDistanceFromValveMm},
            {"inlet_duct_length_mm", path.geometry.inletDuctLengthMm},
            {"inlet_duct_diameter_mm", path.geometry.inletDuctDiameterMm},
            {"bellmouth_diameter_mm", path.geometry.bellmouthDiameterMm},
            {"idle_bypass_area_mm2", path.geometry.idleBypassAreaMm2}, {"closed_throttle_leak_mm2", path.geometry.closedThrottleLeakageAreaMm2}, {"throttle_gamma", path.geometry.throttleGamma}}} });
    Json banks = Json::array();
    for (const auto& bank : config.banks) banks.push_back({ {"id", bank.id}, {"angle_deg", bank.angleDegrees},
        {"cylinder_ids", bank.cylinderIds}, {"intake_id", bank.intakeId}, {"exhaust_path_id", bank.exhaustPathId},
        {"camshafts", camshaftJson(bank.camshafts)} });
    Json exhaustPaths = Json::array();
    for (const auto& path : config.exhaustPaths) {
        Json encodedPath = { {"id", path.id}, {"cylinder_ids", path.cylinderIds},
            {"impulse_response", path.impulseResponsePath}, {"audio_volume", path.audioVolume},
            {"turbocharger", path.turbocharger},
            {"acoustic_position_m", pointJson(path.acousticPositionM)},
            {"acoustic_axis", pointJson(path.acousticAxis)},
            {"acoustic_termination", terminationName(path.acousticTermination)},
            {"geometry", {{"primary_length_mm", path.geometry.primaryLengthMm},
                {"primary_diameter_mm", path.geometry.primaryDiameterMm},
                {"collector_diameter_mm", path.geometry.collectorDiameterMm},
                {"muffler_restriction", path.geometry.mufflerRestriction},
                {"outlet_diameter_mm", path.geometry.outletDiameterMm},
                {"collector_volume_l", path.geometry.collectorVolumeLitres},
                {"outlet_discharge_coefficient", path.geometry.outletDischargeCoefficient},
                {"muffler_chamber_diameter_mm", path.geometry.mufflerChamberDiameterMm},
                {"muffler_chamber_length_mm", path.geometry.mufflerChamberLengthMm},
                {"muffler_packing_flow_resistivity_pa_s_m2", path.geometry.mufflerPackingFlowResistivityPaSPerM2},
                {"muffler_packing_thickness_mm", path.geometry.mufflerPackingThicknessMm},
                {"muffler_perforated_open_area_ratio", path.geometry.mufflerPerforatedOpenAreaRatio},
                {"midpipe_length_mm", path.geometry.midpipeLengthMm},
                {"midpipe_diameter_mm", path.geometry.midpipeDiameterMm}}} };
        if (path.network) {
            Json components = Json::array();
            for (const auto& component : path.network->components)
                components.push_back({ {"id", component.id}, {"type", exhaustComponentTypeName(component.type)},
                    {"length_mm", component.lengthMm}, {"diameter_mm", component.diameterMm},
                    {"outlet_diameter_mm", component.outletDiameterMm},
                    {"volume_l", component.volumeLitres}, {"restriction", component.restriction},
                    {"resonance_hz", component.resonanceHz}, {"acoustic_gain", component.acousticGain},
                    {"discharge_coefficient", component.dischargeCoefficient},
                    {"packing_flow_resistivity_pa_s_m2", component.packingFlowResistivityPaSPerM2},
                    {"packing_thickness_mm", component.packingThicknessMm},
                    {"perforated_open_area_ratio", component.perforatedOpenAreaRatio},
                    {"catalyst_cell_density_cpsi", component.catalystCellDensityCpsi},
                    {"catalyst_open_area_ratio", component.catalystOpenAreaRatio},
                    {"catalyst_substrate_volumetric_heat_capacity_j_m3_k",
                        component.catalystSubstrateVolumetricHeatCapacityJPerM3K},
                    {"crossover_coupling", component.crossoverCoupling},
                    {"acoustic_position_m", pointJson(component.acousticPositionM)},
                    {"acoustic_axis", pointJson(component.acousticAxis)},
                    {"acoustic_termination", terminationName(component.acousticTermination)} });
            // Written on a valve only, so every other file is unchanged.
            for (std::size_t index = 0; index < path.network->components.size(); ++index)
                if (path.network->components[index].inletValve)
                    components[index]["inlet_valve"] = true;
            Json cylinderConnections = Json::array();
            for (const auto& connection : path.network->cylinderConnections)
                cylinderConnections.push_back({ {"cylinder_id", connection.cylinderId},
                    {"to_component_id", connection.componentId} });
            Json connections = Json::array();
            for (const auto& connection : path.network->connections) {
                Json encodedConnection {
                    {"from_component_id", connection.fromComponentId},
                    {"to_component_id", connection.toComponentId} };
                if (connection.fromPort != unspecifiedExhaustComponentPort)
                    encodedConnection["from_port"] =
                        static_cast<unsigned>(connection.fromPort);
                if (connection.toPort != unspecifiedExhaustComponentPort)
                    encodedConnection["to_port"] =
                        static_cast<unsigned>(connection.toPort);
                connections.push_back(std::move(encodedConnection));
            }
            encodedPath["graph"] = { {"components", std::move(components)},
                {"cylinder_connections", std::move(cylinderConnections)},
                {"connections", std::move(connections)} };
        }
        exhaustPaths.push_back(std::move(encodedPath));
    }
    Json timingCurve = Json::array();
    for (const auto& sample : config.ignition.timingCurve)
        timingCurve.push_back({ {"rpm", sample.rpm}, {"advance_deg", sample.advanceDegrees} });
    Json fullLoadFuelLimit = Json::array();
    for (const auto& sample : config.injection.fullLoadFuelLimit)
        fullLoadFuelLimit.push_back({
            { "rpm", sample.rpm },
            { "mg_per_cycle", sample.milligramsPerCycle } });
    Json document = { {"schema_version", currentEngineSchemaVersion}, {"engine", {
        {"name", config.name}, {"cycle", cycleName(config.cycle)}, {"fuel", fuelName(config.fuel)},
        {"fuel_properties", {{"name", config.fuelProperties.name},
                             {"lower_heating_value_mj_per_kg", config.fuelProperties.lowerHeatingValueMjPerKg},
                             {"density_kg_per_l", config.fuelProperties.densityKgPerL},
                             {"stoichiometric_afr", config.fuelProperties.stoichiometricAirFuelRatio},
                             {"molar_mass_g_per_mol", config.fuelProperties.molarMassGramsPerMole},
                             {"oxygen_moles_per_fuel_mole", config.fuelProperties.oxygenMolesPerFuelMole},
                             {"product_moles_per_fuel_mole", config.fuelProperties.productMolesPerFuelMole},
                             {"laminar_flame_speed_mps", config.fuelProperties.laminarFlameSpeedMps},
                             {"turbulence_flame_speed_gain", config.fuelProperties.turbulenceFlameSpeedGain},
                             {"cetane_number", config.fuelProperties.cetaneNumber}}},
        {"layout", layoutName(config.layout)},
        {"cylinders", cylinders}, {"firing_order", config.firingOrder}, {"idle_rpm", config.idleRpm},
        {"redline_rpm", config.redlineRpm}, {"rotating_inertia_kg_m2", config.rotatingInertiaKgM2},
        {"friction_coefficient", config.frictionCoefficient}, {"octane_rating", config.octaneRating},
        {"ambient_pressure_kpa", config.ambientPressureKpa}, {"ambient_temperature_c", config.ambientTemperatureC},
        {"cooling_efficiency", config.coolingEfficiency},
        {"plenum_volume_l", config.plenumVolumeLitres},
        {"throttle_diameter_mm", config.throttleDiameterMm},
        {"bank_angle_deg", config.bankAngleDegrees},
        {"peak_pressure_limit_bar", config.peakFiringPressureLimitBar},
        {"forced_induction", {{"enabled", config.forcedInduction.enabled},
                               {"type", forcedInductionTypeName(config.forcedInduction.type)},
                               {"pressure_ratio", config.forcedInduction.pressureRatio},
                               {"full_boost_rpm", config.forcedInduction.fullBoostRpm},
                               {"compressor_efficiency", config.forcedInduction.compressorEfficiency},
                               {"charge_temperature_rise_c", config.forcedInduction.chargeTemperatureRiseC},
                               {"turbine_efficiency", config.forcedInduction.turbineEfficiency},
                               {"shaft_inertia_kg_m2", config.forcedInduction.shaftInertiaKgM2},
                               {"wastegate_pressure_ratio", config.forcedInduction.wastegatePressureRatio},
                               {"design_shaft_speed_rpm", config.forcedInduction.designShaftSpeedRpm},
                               {"bearing_friction_power_w", config.forcedInduction.bearingFrictionPowerWatts},
                               {"turbine_flow_area_mm2", config.forcedInduction.turbineFlowAreaMm2},
                               {"wastegate_flow_area_mm2", config.forcedInduction.wastegateFlowAreaMm2},
                               {"compressor_blade_count", config.forcedInduction.compressorBladeCount},
                               {"turbine_blade_count", config.forcedInduction.turbineBladeCount},
                               {"supercharger_lobe_count", config.forcedInduction.superchargerLobeCount},
                               {"supercharger_drive_ratio", config.forcedInduction.superchargerDriveRatio},
                               {"supercharger_displacement_l", config.forcedInduction.superchargerDisplacementLitres},
                               {"supercharger_bypass_area_mm2", config.forcedInduction.superchargerBypassAreaMm2},
                               {"compressor_inducer_diameter_mm", config.forcedInduction.compressorInducerDiameterMm},
                               {"turbine_exducer_diameter_mm", config.forcedInduction.turbineExducerDiameterMm},
                               {"blow_off_valve_flow_area_mm2", config.forcedInduction.blowOffValveFlowAreaMm2},
                               {"blow_off_valve_opening_pressure_ratio", config.forcedInduction.blowOffValveOpeningPressureRatio},
                               {"blow_off_valve_discharge_coefficient", config.forcedInduction.blowOffValveDischargeCoefficient},
                               {"compressor_surge", config.forcedInduction.compressorSurge},
                               {"charge_volume_l", config.forcedInduction.chargeVolumeLitres},
                               {"tonal_acoustic_efficiency", config.forcedInduction.tonalAcousticEfficiency},
                               {"turbulent_jet_noise_coefficient", config.forcedInduction.turbulentJetNoiseCoefficient},
                               {"turbocharger_count", config.forcedInduction.turbochargerCount},
                               {"compressor_design_mass_flow_kg_s", config.forcedInduction.compressorDesignMassFlowKgPerSecond},
                               {"intercooler_effectiveness", config.forcedInduction.intercoolerEffectiveness}}},
        {"thermal", {{"regulated", config.thermal.regulated},
                      {"regulated_coolant_c", config.thermal.regulatedCoolantTemperatureC},
                      {"regulated_oil_c", config.thermal.regulatedOilTemperatureC},
                      {"coolant_mass_kj_per_c", config.thermal.coolantMassKjPerC},
                      {"oil_mass_kj_per_c", config.thermal.oilMassKjPerC},
                      {"coolant_heat_share", config.thermal.coolantHeatShare},
                      {"oil_heat_share", config.thermal.oilHeatShare},
                      {"cooling_power_kw_per_c", config.thermal.coolingPowerKwPerC},
                      {"oil_cooling_power_kw_per_c", config.thermal.oilCoolingPowerKwPerC},
                      {"liquid_cooled", config.thermal.liquidCooled},
                      {"engine_driven_fan", config.thermal.engineDrivenFan}}},
        {"combustion_calibration", {{"base_ignition_delay_s", config.combustionCalibration.baseIgnitionDelaySeconds},
                      {"ignition_delay_temperature_exponent", config.combustionCalibration.ignitionDelayTemperatureExponent},
                      {"ignition_delay_pressure_exponent", config.combustionCalibration.ignitionDelayPressureExponent},
                      {"wall_heat_transfer_w_per_k", config.combustionCalibration.wallHeatTransferCoefficientWPerK},
                      {"residual_dilution_sensitivity", config.combustionCalibration.residualDilutionSensitivity},
                      {"chamber_turbulence_intensity_ratio", config.combustionCalibration.chamberTurbulenceIntensityRatio},
                      {"ignition_site_count", config.combustionCalibration.ignitionSiteCount},
                      {"compression_ignition_delay_scale", config.combustionCalibration.compressionIgnitionDelayScale},
                      {"compression_ignition_mixing_time_s", config.combustionCalibration.compressionIgnitionMixingTimeSeconds},
                      {"compression_ignition_premixed_fraction", config.combustionCalibration.compressionIgnitionPremixedFraction},
                      {"compression_ignition_mixed_premix", config.combustionCalibration.compressionIgnitionMixedPremix},
                      {"cycle_variation_cov", config.combustionCalibration.cycleVariationCoefficientOfVariation},
                      {"cycle_variation_correlation", config.combustionCalibration.cycleVariationCorrelation}}},
        {"exhaust_afterfire", {{"enabled", config.exhaustAfterfire.enabled},
                      {"strategy", afterfireStrategyName(config.exhaustAfterfire.strategy)},
                      {"ignition_temperature_k", config.exhaustAfterfire.ignitionTemperatureK},
                      {"reaction_time_constant_s", config.exhaustAfterfire.reactionTimeConstantSeconds},
                      {"reaction_efficiency", config.exhaustAfterfire.reactionEfficiency},
                      {"overrun_minimum_rpm", config.exhaustAfterfire.overrunMinimumRpm},
                      {"overrun_maximum_throttle", config.exhaustAfterfire.overrunMaximumThrottle},
                      {"overrun_spark_advance_deg", config.exhaustAfterfire.overrunSparkAdvanceDegrees},
                      {"induction_time_s", config.exhaustAfterfire.inductionTimeSeconds},
                      {"induction_reference_pressure_kpa", config.exhaustAfterfire.inductionReferencePressureKpa},
                      {"induction_activation_temperature_k", config.exhaustAfterfire.inductionActivationTemperatureK},
                      {"induction_pressure_exponent", config.exhaustAfterfire.inductionPressureExponent},
                      {"induction_equivalence_ratio_exponent", config.exhaustAfterfire.inductionEquivalenceRatioExponent},
                      {"induction_decay_time_s", config.exhaustAfterfire.inductionDecayTimeSeconds},
                      {"minimum_equivalence_ratio", config.exhaustAfterfire.minimumEquivalenceRatio},
                      {"maximum_equivalence_ratio", config.exhaustAfterfire.maximumEquivalenceRatio},
                      {"quench_temperature_k", config.exhaustAfterfire.quenchTemperatureK},
                      {"pocket_mixing_time_s", config.exhaustAfterfire.pocketMixingTimeSeconds},
                      {"overrun_spark_cut_fraction", config.exhaustAfterfire.overrunSparkCutFraction}}},
        {"runner_acoustics", {{"enabled", config.runnerAcoustics.enabled},
                      {"damping_ratio", config.runnerAcoustics.dampingRatio},
                      {"coupling_gain", config.runnerAcoustics.couplingGain},
                      {"maximum_pressure_amplitude_kpa", config.runnerAcoustics.maximumPressureAmplitudeKpa}}},
        {"structural_nvh", structuralNvhJson(config.structuralNvh)},
        {"camshafts", camshaftJson(config.camshafts)},
        {"intake", {{"plenum_volume_l", config.intake.plenumVolumeLitres},
                     {"throttle_diameter_mm", config.intake.throttleDiameterMm},
                     {"throttle_count", config.intake.throttleCount},
                     {"throttle_discharge_coefficient", config.intake.throttleDischargeCoefficient},
                     {"runner_length_mm", config.intake.runnerLengthMm}, {"runner_diameter_mm", config.intake.runnerDiameterMm},
                     {"runner_plenum_diameter_mm", config.intake.runnerPlenumDiameterMm},
                     {"airbox_volume_l", config.intake.airboxVolumeLitres},
                     {"pod_filter", config.intake.podFilter},
                     {"individual_throttles", config.intake.individualThrottles},
                     {"throttle_distance_from_valve_mm", config.intake.throttleDistanceFromValveMm},
                     {"inlet_duct_length_mm", config.intake.inletDuctLengthMm},
                     {"inlet_duct_diameter_mm", config.intake.inletDuctDiameterMm},
                     {"bellmouth_diameter_mm", config.intake.bellmouthDiameterMm},
                     {"idle_bypass_area_mm2", config.intake.idleBypassAreaMm2}, {"closed_throttle_leak_mm2", config.intake.closedThrottleLeakageAreaMm2}, {"throttle_gamma", config.intake.throttleGamma},
                     {"carburettor", carburettorJson(config.intake.carburettor)}}},
        {"intake_paths", intakePaths}, {"banks", banks}, {"exhaust_paths", exhaustPaths},
        {"acoustic_observer", {
            {"left_microphone_m", pointJson(config.acousticObserver.leftMicrophoneM)},
            {"right_microphone_m", pointJson(config.acousticObserver.rightMicrophoneM)},
            {"sound_speed_mps", config.acousticObserver.soundSpeedMps},
            {"listening_distance_m",
             config.acousticObserver.listeningDistanceM}}},
        {"ignition", {{"rev_limit_rpm", config.ignition.revLimitRpm},
                        {"limiter_duration_s", config.ignition.limiterDurationSeconds},
                        {"limiter_keeps_fuel", config.ignition.limiterKeepsFuel},
                        {"timing_curve", timingCurve}}},
        {"injection", {{"mode", injectionModeName(config.injection.mode)},
                        {"start_angle_deg", config.injection.startAngleDegrees},
                        {"end_angle_deg", config.injection.endAngleDegrees},
                        {"injector_flow_mg_s", config.injection.injectorFlowMgPerSecond},
                        {"fuel_temperature_c", config.injection.fuelTemperatureC},
                        {"rail_pressure_bar", config.injection.railPressureBar},
                        {"reference_pressure_bar", config.injection.referencePressureBar},
                        {"wall_film_fraction", config.injection.wallFilmFraction},
                        {"vaporisation_time_constant_s", config.injection.vaporisationTimeConstantSeconds},
                        {"latent_heat_kj_per_kg", config.injection.latentHeatKjPerKg},
                        {"direct_charge_cooling_efficiency", config.injection.directChargeCoolingEfficiency},
                        {"port_charge_cooling_efficiency", config.injection.portChargeCoolingEfficiency},
                        {"direct_spray_vaporisation_time_constant_s", config.injection.directSprayVaporisationTimeConstantSeconds},
                        {"direct_spray_entrainment_time_constant_s", config.injection.directSprayEntrainmentTimeConstantSeconds},
                        {"full_load_fuel_limit", fullLoadFuelLimit}}},
        {"solver", {{"mechanical_frequency_hz", config.solver.mechanicalFrequencyHz},
                     {"maximum_frequency_hz", config.solver.maximumMechanicalFrequencyHz},
                     {"maximum_crank_deg_per_step", config.solver.maximumCrankDegreesPerStep},
                     {"gas_substeps", config.solver.gasSubsteps}}},
        {"crankshafts", crankshafts}, {"crank_journals", crankJournals},
        {"exhaust", {{"primary_length_mm", config.exhaust.primaryLengthMm},
                      {"primary_diameter_mm", config.exhaust.primaryDiameterMm},
                      {"collector_diameter_mm", config.exhaust.collectorDiameterMm},
                      {"muffler_restriction", config.exhaust.mufflerRestriction},
                      {"outlet_diameter_mm", config.exhaust.outletDiameterMm},
                      {"collector_volume_l", config.exhaust.collectorVolumeLitres},
                      {"outlet_discharge_coefficient", config.exhaust.outletDischargeCoefficient},
                      {"muffler_chamber_diameter_mm", config.exhaust.mufflerChamberDiameterMm},
                      {"muffler_chamber_length_mm", config.exhaust.mufflerChamberLengthMm},
                      {"muffler_packing_flow_resistivity_pa_s_m2", config.exhaust.mufflerPackingFlowResistivityPaSPerM2},
                      {"muffler_packing_thickness_mm", config.exhaust.mufflerPackingThicknessMm},
                      {"muffler_perforated_open_area_ratio", config.exhaust.mufflerPerforatedOpenAreaRatio},
                      {"midpipe_length_mm", config.exhaust.midpipeLengthMm},
                      {"midpipe_diameter_mm", config.exhaust.midpipeDiameterMm}}},
        {"transmission", {{"gear_ratios", config.transmission.gearRatios},
                           {"final_drive_ratio", config.transmission.finalDriveRatio},
                           {"max_clutch_torque_nm", config.transmission.maxClutchTorqueNm},
                           {"driveline_efficiency", config.transmission.drivelineEfficiency},
                           {"driven_wheel_inertia_kg_m2", config.transmission.drivenWheelInertiaKgM2},
                           {"clutch_lock_speed_rpm", config.transmission.clutchLockSpeedRpm},
                           {"shift_duration_s", config.transmission.shiftDurationSeconds},
                           {"automatic_shifting", config.transmission.automaticShifting},
                           {"automatic_upshift_rpm", config.transmission.automaticUpshiftRpm},
                           {"automatic_downshift_rpm", config.transmission.automaticDownshiftRpm},
                           {"reverse_ratio", config.transmission.reverseRatio},
                           {"gearbox_input_inertia_kg_m2", config.transmission.gearboxInputInertiaKgM2},
                           {"differential_inertia_kg_m2", config.transmission.differentialInertiaKgM2},
                           {"clutch_thermal_capacity_j_per_c", config.transmission.clutchThermalCapacityJPerC},
                           {"clutch_cooling_w_per_c", config.transmission.clutchCoolingWPerC},
                           {"clutch_fade_start_temperature_c", config.transmission.clutchFadeStartTemperatureC},
                           {"clutch_failure_temperature_c", config.transmission.clutchFailureTemperatureC},
                           {"shift_torque_cut_fraction", config.transmission.shiftTorqueCutFraction},
                           {"shift_style", shiftStyleName(config.transmission.shiftStyle)},
                           {"quickshifter", config.transmission.quickshifter},
                           {"quickshifter_cut_s", config.transmission.quickshifterCutSeconds},
                           {"auto_blipper", config.transmission.autoBlipper},
                           {"dual_clutch_upshift_retard_deg",
                            config.transmission.dualClutchUpshiftRetardDegrees},
                           {"dual_clutch_upshift_cylinder_cut",
                            config.transmission.dualClutchUpshiftCylinderCutFraction},
                           {"centrifugal_clutch", config.transmission.centrifugalClutch},
                           {"centrifugal_clutch_engage_rpm",
                            config.transmission.centrifugalClutchEngageRpm}}},
        {"vehicle", {{"mass_kg", config.vehicle.massKg},
                      {"drag_coefficient", config.vehicle.dragCoefficient},
                      {"frontal_area_m2", config.vehicle.frontalAreaM2},
                      {"tire_radius_m", config.vehicle.tireRadiusM},
                      {"rolling_resistance_coefficient", config.vehicle.rollingResistanceCoefficient},
                      {"tire_friction_coefficient", config.vehicle.tireFrictionCoefficient},
                      {"tyre_grip_limit_enabled", config.vehicle.tyreGripLimitEnabled},
                      {"driven_axle_layout", drivenAxleLayoutName(config.vehicle.drivenAxleLayout)},
                      {"driven_axle_weight_fraction", config.vehicle.drivenAxleWeightFraction},
                      {"wheelbase_m", config.vehicle.wheelbaseM},
                      {"center_of_gravity_height_m", config.vehicle.centerOfGravityHeightM},
                      {"maximum_brake_force_n", config.vehicle.maximumBrakeForceN}}} }} };
    // Who wrote the file, for the message of a reader that cannot read all of
    // it; nothing reads a decision off it.
    document["enginelab_version"] = std::string(engineLabVersion());
    // Written only when set, so a file without them writes back as it was.
    if (config.forcedInduction.turbineNozzleAndRotor)
        document["engine"]["forced_induction"]["turbine_nozzle_and_rotor"] = true;
    if (std::any_of(config.forcedInduction.unitSizes.begin(), config.forcedInduction.unitSizes.end(),
            [](double size) { return size != 1.0; }))
        document["engine"]["forced_induction"]["unit_sizes"] = config.forcedInduction.unitSizes;
    {
        // A sequential pair's keys, written once any of them is set.
        const auto& turbo = config.forcedInduction;
        const ForcedInductionConfig plain {};
        if (turbo.sequential || turbo.sequentialSwitchRpm != plain.sequentialSwitchRpm
            || turbo.sequentialSwitchBoostShare != plain.sequentialSwitchBoostShare
            || turbo.sequentialHysteresisRpm != plain.sequentialHysteresisRpm
            || turbo.sequentialReturnBoostShare != plain.sequentialReturnBoostShare
            || turbo.sequentialPreSpoolRpm != plain.sequentialPreSpoolRpm
            || turbo.sequentialPreSpoolAreaShare != plain.sequentialPreSpoolAreaShare
            || turbo.sequentialValveSeconds != plain.sequentialValveSeconds) {
            auto& forced = document["engine"]["forced_induction"];
            forced["sequential"] = turbo.sequential;
            forced["sequential_switch_rpm"] = turbo.sequentialSwitchRpm;
            forced["sequential_switch_boost_share"] = turbo.sequentialSwitchBoostShare;
            forced["sequential_hysteresis_rpm"] = turbo.sequentialHysteresisRpm;
            forced["sequential_return_boost_share"] = turbo.sequentialReturnBoostShare;
            forced["sequential_pre_spool_rpm"] = turbo.sequentialPreSpoolRpm;
            forced["sequential_pre_spool_area_share"] = turbo.sequentialPreSpoolAreaShare;
            forced["sequential_valve_s"] = turbo.sequentialValveSeconds;
        }
    }
    // The voicing itself lives in the catalogue's voicing files: an engine
    // names the one it speaks with, so a copy keeps its voice.
    if (!config.audioVoicingKey.empty())
        document["engine"]["audio_voicing"] = { {"family", config.audioVoicingFamily},
                                                {"key", config.audioVoicingKey} };
    // Written for a rotary only, so a piston engine's file is unchanged.
    if (config.cycle == EngineCycle::rotary)
        document["engine"]["rotary"] = { {"generating_radius_mm", config.rotary.generatingRadiusMm},
            {"eccentricity_mm", config.rotary.eccentricityMm}, {"rotor_width_mm", config.rotary.rotorWidthMm},
            {"rotor_count", config.rotary.rotorCount} };
    // Written with a valve fitted, so every other engine's file is unchanged.
    if (exhaustValveFitted(config))
        document["engine"]["exhaust_valve"] = {
            {"open_above_rpm", config.exhaustValve.openAboveRpm},
            {"open_above_throttle", config.exhaustValve.openAboveThrottle},
            {"travel_s", config.exhaustValve.travelSeconds} };
    // Written when a kit is fitted, so every other engine's file is unchanged.
    if (config.nitrous.fitted) {
        const auto& kit = config.nitrous;
        document["engine"]["nitrous"] = { {"fitted", true},
            {"type", kit.type == NitrousKitType::dry ? "dry" : "wet"},
            {"shot_kw", kit.shotKw}, {"bottle_kg", kit.bottleCapacityKg},
            {"unlimited_bottle", kit.unlimitedBottle}, {"bottle_heater", kit.bottleHeater},
            {"bottle_temperature_c", kit.bottleTemperatureC},
            {"minimum_throttle", kit.minimumThrottle}, {"minimum_rpm", kit.minimumRpm},
            {"maximum_rpm", kit.maximumRpm}, {"push_button", kit.pushButton},
            {"ramp_s", kit.rampSeconds}, {"spark_retard_deg_per_50hp", kit.sparkRetardDegreesPer50Hp},
            {"kit_lambda", kit.kitLambda} };
    }
    // Written when one is fitted, so every other engine's file is unchanged.
    if (config.engineBrake.fitted)
        document["engine"]["engine_brake"] = { {"fitted", true},
            {"valve_lift_mm", config.engineBrake.valveLiftMm},
            {"peak_after_tdc_deg", config.engineBrake.peakAfterTdcDegrees},
            {"duration_deg", config.engineBrake.durationDegrees},
            {"minimum_rpm", config.engineBrake.minimumRpm},
            {"stage_count", config.engineBrake.stageCount} };
    // Written for a two-stroke only, so a four-stroke file is unchanged.
    if (config.cycle == EngineCycle::twoStroke) {
        document["engine"]["two_stroke"] = { {"exhaust_port_open_deg", config.twoStroke.exhaustPortOpenDegrees}, {"transfer_port_open_deg", config.twoStroke.transferPortOpenDegrees}, {"exhaust_port_width_mm", config.twoStroke.exhaustPortWidthMm}, {"transfer_port_width_mm", config.twoStroke.transferPortWidthMm}, {"port_discharge_coefficient", config.twoStroke.portDischargeCoefficient}, {"crankcase_compression_ratio", config.twoStroke.crankcaseCompressionRatio}, {"scavenge_loop_length_ratio", config.twoStroke.scavengeLoopLengthRatio} };
        if (config.twoStroke.powerValveClosedExhaustPortOpenDegrees != 0.0) {
            auto& ports = document["engine"]["two_stroke"];
            ports["power_valve_closed_exhaust_port_open_deg"] = config.twoStroke.powerValveClosedExhaustPortOpenDegrees;
            ports["power_valve_opening_start_rpm"] = config.twoStroke.powerValveOpeningStartRpm;
            ports["power_valve_fully_open_rpm"] = config.twoStroke.powerValveFullyOpenRpm;
        }
        // Only a cylinder port: a crankcase reed's file is unchanged.
        if (config.twoStroke.intake == TwoStrokeIntake::cylinderPort) {
            auto& ports = document["engine"]["two_stroke"];
            ports["intake"] = twoStrokeIntakeName(config.twoStroke.intake);
            ports["intake_port_open_deg_btdc"] = config.twoStroke.intakePortOpenDegreesBtdc;
            ports["intake_port_width_mm"] = config.twoStroke.intakePortWidthMm;
            ports["intake_port_reed"] = config.twoStroke.intakePortReed;
        }
        // Only authored petals: a check-valve reed's file is unchanged.
        if (hasDynamicReed(config.twoStroke.reed)) {
            const auto& reed = config.twoStroke.reed;
            document["engine"]["two_stroke"]["reed"] = { {"petals", reed.petalCount}, {"free_length_mm", reed.freeLengthMm}, {"width_mm", reed.widthMm}, {"thickness_mm", reed.thicknessMm}, {"youngs_modulus_gpa", reed.youngsModulusGpa}, {"density_kg_m3", reed.densityKgPerM3}, {"damping_ratio", reed.dampingRatio}, {"stop_lift_mm", reed.stopLiftMm}, {"window_area_mm2", reed.windowAreaMm2}, {"discharge_coefficient", reed.dischargeCoefficient} };
        }
        // Only an authored inlet tract: an orifice carburettor's file is unchanged.
        if (config.twoStroke.inletTractLengthMm > 0.0)
            document["engine"]["two_stroke"]["inlet_tract"] = { {"length_mm", config.twoStroke.inletTractLengthMm}, {"diameter_mm", config.twoStroke.inletTractDiameterMm}, {"slide_from_reed_mm", config.twoStroke.inletTractSlideFromReedMm} };
        // Only a measured scavenging curve: a front-race file is unchanged.
        if (config.twoStroke.scavengeCurve.enabled)
            document["engine"]["two_stroke"]["scavenge_curve"] = { {"k0", config.twoStroke.scavengeCurve.k0},
                {"k1", config.twoStroke.scavengeCurve.k1}, {"k2", config.twoStroke.scavengeCurve.k2} };
        // Only authored windows: a file with one rectangle per port is unchanged.
        const auto windowsJson = [](const std::vector<TwoStrokePortWindow>& windows) {
            Json list = Json::array();
            for (const auto& window : windows) {
                Json node = { {"open_deg", window.openDegrees}, {"width_mm", window.widthMm},
                    {"top_corner_radius_mm", window.topCornerRadiusMm},
                    {"bottom_corner_radius_mm", window.bottomCornerRadiusMm},
                    {"power_valve", window.powerValve}, {"discharge_coefficient", window.dischargeCoefficient},
                    {"duct", window.duct} };
                if (!window.dischargeMap.empty()) {
                    const auto& map = window.dischargeMap;
                    node["discharge_map"] = { {"area_ratios", map.areaRatios}, {"pressure_ratios", map.pressureRatios},
                        {"forward_cd", map.forwardCd}, {"reverse_cd", map.reverseCd} };
                }
                list.push_back(std::move(node));
            }
            return list;
        };
        if (!config.twoStroke.exhaustWindows.empty())
            document["engine"]["two_stroke"]["exhaust_windows"] = windowsJson(config.twoStroke.exhaustWindows);
        if (!config.twoStroke.transferWindows.empty())
            document["engine"]["two_stroke"]["transfer_windows"] = windowsJson(config.twoStroke.transferWindows);
        if (!config.twoStroke.transferDucts.empty()) {
            Json ducts = Json::array();
            for (const auto& duct : config.twoStroke.transferDucts)
                ducts.push_back({ {"length_mm", duct.lengthMm}, {"crankcase_area_mm2", duct.crankcaseAreaMm2},
                                  {"port_area_mm2", duct.portAreaMm2} });
            document["engine"]["two_stroke"]["transfer_ducts"] = ducts;
        }
    }
    // Written once set: an engine without them reads back as it was written.
    if (config.exhaustAfterfire.overrunAirCharge != 0.0)
        document["engine"]["exhaust_afterfire"]["overrun_air_charge"] = config.exhaustAfterfire.overrunAirCharge;
    if (config.exhaustAfterfire.burnDurationSeconds != 0.0)
        document["engine"]["exhaust_afterfire"]["burn_duration_s"] = config.exhaustAfterfire.burnDurationSeconds;
    if (config.exhaustAfterfire.overrunFiringRateHz != 0.0)
        document["engine"]["exhaust_afterfire"]["overrun_firing_rate_hz"] = config.exhaustAfterfire.overrunFiringRateHz;
    // Written only when set, so an engine without it saves as it always did.
    if (config.throttleClosingTimeConstantS)
        document["engine"]["intake"]["throttle_closing_time_constant_s"] = *config.throttleClosingTimeConstantS;
    if (config.throttleOpeningTimeConstantS)
        document["engine"]["intake"]["throttle_opening_time_constant_s"] = *config.throttleOpeningTimeConstantS;
    if (config.starterFreeSpeedRpm > 0.0)
        document["engine"]["starter_free_speed_rpm"] = config.starterFreeSpeedRpm;
    if (config.transmission.variatorCruiseRpm > 0.0)
        document["engine"]["transmission"]["variator_cruise_rpm"] = config.transmission.variatorCruiseRpm;
    if (config.transmission.variatorFullThrottleRpm > 0.0)
        document["engine"]["transmission"]["variator_full_throttle_rpm"] = config.transmission.variatorFullThrottleRpm;
    if (config.transmission.variatorRollerMassGrams > 0.0)
        document["engine"]["transmission"]["variator_roller_mass_g"] = config.transmission.variatorRollerMassGrams;
    if (config.transmission.variatorSpringForceRatio != 1.0)
        document["engine"]["transmission"]["variator_spring_force_ratio"] = config.transmission.variatorSpringForceRatio;
    if (config.vehicle.drivenAxleBrakeFraction > 0.0)
        document["engine"]["vehicle"]["driven_axle_brake_fraction"] = config.vehicle.drivenAxleBrakeFraction;
    if (config.solver.exhaustOutletRefinementMm > 0.0)
        document["engine"]["solver"]["exhaust_outlet_refinement_mm"] = config.solver.exhaustOutletRefinementMm;
    // Only a measured limit: an uncalibrated file is unchanged.
    if (!config.ignition.knockLimitCurve.empty()) {
        Json knockLimitCurve = Json::array();
        for (const auto& sample : config.ignition.knockLimitCurve)
            knockLimitCurve.push_back({ {"rpm", sample.rpm}, {"advance_deg", sample.advanceDegrees},
                                        {"map_kpa", sample.manifoldPressureKpa} });
        document["engine"]["ignition"]["knock_limit_curve"] = knockLimitCurve;
    }
    for (const auto& setting : config.unreadSettings) restoreUnreadSetting(document, setting);
    return document.dump(2);
}

namespace {
/** The keys under `node` the decoder never asked for, as paths (an array's
    elements share theirs: `name[]`). Below a key it did ask for, the same
    question again: a known block can hold an unknown key. */
void collectUnreadKeys(const Json& node, const std::string& path, std::set<std::string>& unread,
                       std::vector<UnreadEngineSetting::Step>& steps, std::vector<UnreadEngineSetting>& kept) {
    if (node.is_object()) {
        const auto& object = node.get_ref<const Json::object_t&>();
        for (const auto& [key, child] : object) {
            auto childPath = detail::keyPath(path, key);
            steps.push_back({ key, 0U, 0U });
            if (!object.requested(key)) {
                unread.insert(std::move(childPath));
                if (steps.size() > 1U || key != detail::calibrationTablesKey) kept.push_back({ steps, child.dump() });
            } else collectUnreadKeys(child, childPath, unread, steps, kept);
            steps.pop_back();
        }
    } else if (node.is_array()) {
        for (std::size_t index = 0; index < node.size(); ++index) {
            steps.push_back({ {}, index, node.size() });
            collectUnreadKeys(node[index], path + "[]", unread, steps, kept);
            steps.pop_back();
        }
    }
}

/** The keys asked of each object under `node`, by its path. */
void collectVocabulary(const Json& node, const std::string& path, detail::KeyVocabulary& vocabulary) {
    if (node.is_object()) {
        const auto& object = node.get_ref<const Json::object_t&>();
        auto& known = vocabulary[path];
        known.insert(object.requestedKeys().begin(), object.requestedKeys().end());
        for (const auto& [key, child] : object) collectVocabulary(child, detail::keyPath(path, key), vocabulary);
    } else if (node.is_array()) {
        for (const auto& item : node) collectVocabulary(item, path + "[]", vocabulary);
    }
}

/** The engine of a parsed document. The schema is read first: a newer
    file's refusal names the versions before anything else can fail. */
EngineDecodeResult decodeEngineDocument(const Json& document, std::vector<std::string>* repairs) noexcept {
    try {
        const auto& schema = document.at("schema_version");
        if (!isUnsigned32(schema))
            return { std::nullopt, "Engine value is not a whole number from 0 to 4294967295: schema_version = "
                + schema.dump() };
        // Informational: a version string that is not one is ignored.
        std::string writtenBy;
        if (const auto version = document.find("enginelab_version");
                version != document.end() && version->is_string())
            writtenBy = version->get<std::string>();
        EngineConfig config;
        config.schemaVersion = schema.get<std::uint32_t>();
        if (config.schemaVersion < minimumSupportedEngineSchemaVersion
                || config.schemaVersion > currentEngineSchemaVersion) {
            EngineDecodeResult refused(std::nullopt, unsupportedEngineSchemaError(config.schemaVersion, writtenBy));
            refused.writtenBy = std::move(writtenBy);
            return refused;
        }
        const auto& engine = document.at("engine");
        if (auto error = wholeNumberError(engine)) return { std::nullopt, std::move(*error) };
        config.name = engine.at("name").get<std::string>();
        const auto cycle = engine.at("cycle").get<std::string>();
        if (cycle == "four_stroke") config.cycle = EngineCycle::fourStroke;
        else if (cycle == "two_stroke") config.cycle = EngineCycle::twoStroke;
        else if (cycle == "rotary") config.cycle = EngineCycle::rotary;
        else return { std::nullopt, "Unknown engine cycle: " + cycle };
        const auto fuel = engine.at("fuel").get<std::string>();
        if (fuel == "gasoline") config.fuel = FuelType::gasoline;
        else if (fuel == "diesel") config.fuel = FuelType::diesel;
        else return { std::nullopt, "Unknown fuel type: " + fuel };
        if (engine.contains("fuel_properties")) {
            const auto& properties = engine.at("fuel_properties");
            config.fuelProperties.name = properties.value("name", config.fuelProperties.name);
            config.fuelProperties.lowerHeatingValueMjPerKg = properties.value(
                "lower_heating_value_mj_per_kg", config.fuelProperties.lowerHeatingValueMjPerKg);
            config.fuelProperties.densityKgPerL = properties.value(
                "density_kg_per_l", config.fuelProperties.densityKgPerL);
            config.fuelProperties.stoichiometricAirFuelRatio = properties.value(
                "stoichiometric_afr", config.fuelProperties.stoichiometricAirFuelRatio);
            config.fuelProperties.molarMassGramsPerMole = properties.value(
                "molar_mass_g_per_mol", config.fuelProperties.molarMassGramsPerMole);
            config.fuelProperties.oxygenMolesPerFuelMole = properties.value(
                "oxygen_moles_per_fuel_mole", config.fuelProperties.oxygenMolesPerFuelMole);
            config.fuelProperties.productMolesPerFuelMole = properties.value(
                "product_moles_per_fuel_mole", config.fuelProperties.productMolesPerFuelMole);
            config.fuelProperties.laminarFlameSpeedMps = properties.value(
                "laminar_flame_speed_mps", config.fuelProperties.laminarFlameSpeedMps);
            config.fuelProperties.turbulenceFlameSpeedGain = properties.value(
                "turbulence_flame_speed_gain", config.fuelProperties.turbulenceFlameSpeedGain);
            config.fuelProperties.cetaneNumber = properties.value(
                "cetane_number", config.fuelProperties.cetaneNumber);
        }
        const auto layout = engine.value("layout", "inline");
        if (layout == "inline") config.layout = EngineLayout::inlineLayout;
        else if (layout == "v") config.layout = EngineLayout::vLayout;
        else if (layout == "flat") config.layout = EngineLayout::flat;
        else if (layout == "radial") config.layout = EngineLayout::radial;
        else if (layout == "custom") config.layout = EngineLayout::custom;
        else return { std::nullopt, "Unknown engine layout: " + layout };
        config.firingOrder = engine.at("firing_order").get<std::vector<std::uint32_t>>();
        config.idleRpm = engine.at("idle_rpm"); config.redlineRpm = engine.at("redline_rpm");
        config.rotatingInertiaKgM2 = engine.at("rotating_inertia_kg_m2");
        config.starterFreeSpeedRpm = engine.value("starter_free_speed_rpm", config.starterFreeSpeedRpm);
        config.frictionCoefficient = engine.at("friction_coefficient"); config.octaneRating = engine.at("octane_rating");
        config.ambientPressureKpa = engine.value("ambient_pressure_kpa", 101.325);
        config.ambientTemperatureC = engine.value("ambient_temperature_c", 22.0);
        config.coolingEfficiency = engine.value("cooling_efficiency", 1.0);
        config.plenumVolumeLitres = engine.value("plenum_volume_l", 3.0);
        config.throttleDiameterMm = engine.value("throttle_diameter_mm", 60.0);
        config.peakFiringPressureLimitBar = engine.value("peak_pressure_limit_bar", 0.0);
        config.bankAngleDegrees = engine.value("bank_angle_deg", config.layout == EngineLayout::vLayout ? 60.0
            : (config.layout == EngineLayout::flat ? 180.0 : (config.layout == EngineLayout::radial ? 72.0 : 0.0)));
        if (engine.contains("forced_induction")) {
            const auto& forced = engine.at("forced_induction");
            config.forcedInduction.enabled = forced.value("enabled", false);
            const auto type = forced.value("type", std::string { "turbocharger" });
            if (type == "turbocharger") config.forcedInduction.type = ForcedInductionType::turbocharger;
            else if (type == "supercharger") config.forcedInduction.type = ForcedInductionType::supercharger;
            else return { std::nullopt, "Unknown forced-induction type: " + type };
            config.forcedInduction.pressureRatio = forced.value("pressure_ratio", 1.0);
            config.forcedInduction.fullBoostRpm = forced.value("full_boost_rpm", 3'500.0);
            config.forcedInduction.compressorEfficiency = forced.value("compressor_efficiency", 0.68);
            config.forcedInduction.chargeTemperatureRiseC = forced.value("charge_temperature_rise_c", 35.0);
            config.forcedInduction.turbineEfficiency = forced.value("turbine_efficiency", config.forcedInduction.turbineEfficiency);
            config.forcedInduction.shaftInertiaKgM2 = forced.value("shaft_inertia_kg_m2", config.forcedInduction.shaftInertiaKgM2);
            config.forcedInduction.wastegatePressureRatio = forced.value("wastegate_pressure_ratio", config.forcedInduction.wastegatePressureRatio);
            config.forcedInduction.designShaftSpeedRpm = forced.value("design_shaft_speed_rpm", config.forcedInduction.designShaftSpeedRpm);
            config.forcedInduction.bearingFrictionPowerWatts = forced.value("bearing_friction_power_w", config.forcedInduction.bearingFrictionPowerWatts);
            config.forcedInduction.turbineFlowAreaMm2 = forced.value("turbine_flow_area_mm2", config.forcedInduction.turbineFlowAreaMm2);
            config.forcedInduction.wastegateFlowAreaMm2 = forced.value("wastegate_flow_area_mm2", config.forcedInduction.wastegateFlowAreaMm2);
            config.forcedInduction.compressorBladeCount = forced.value("compressor_blade_count", config.forcedInduction.compressorBladeCount);
            config.forcedInduction.turbineBladeCount = forced.value("turbine_blade_count", config.forcedInduction.turbineBladeCount);
            config.forcedInduction.superchargerLobeCount = forced.value("supercharger_lobe_count", config.forcedInduction.superchargerLobeCount);
            config.forcedInduction.superchargerDriveRatio = forced.value("supercharger_drive_ratio", config.forcedInduction.superchargerDriveRatio);
            config.forcedInduction.superchargerDisplacementLitres = forced.value("supercharger_displacement_l", config.forcedInduction.superchargerDisplacementLitres);
            config.forcedInduction.superchargerBypassAreaMm2 = forced.value("supercharger_bypass_area_mm2", config.forcedInduction.superchargerBypassAreaMm2);
            config.forcedInduction.compressorInducerDiameterMm = forced.value("compressor_inducer_diameter_mm", config.forcedInduction.compressorInducerDiameterMm);
            config.forcedInduction.turbineExducerDiameterMm = forced.value("turbine_exducer_diameter_mm", config.forcedInduction.turbineExducerDiameterMm);
            config.forcedInduction.blowOffValveFlowAreaMm2 = forced.value("blow_off_valve_flow_area_mm2", config.forcedInduction.blowOffValveFlowAreaMm2);
            config.forcedInduction.blowOffValveOpeningPressureRatio = forced.value("blow_off_valve_opening_pressure_ratio", config.forcedInduction.blowOffValveOpeningPressureRatio);
            config.forcedInduction.blowOffValveDischargeCoefficient = forced.value("blow_off_valve_discharge_coefficient", config.forcedInduction.blowOffValveDischargeCoefficient);
            config.forcedInduction.compressorSurge = forced.value("compressor_surge", config.forcedInduction.compressorSurge);
            config.forcedInduction.chargeVolumeLitres = forced.value("charge_volume_l", config.forcedInduction.chargeVolumeLitres);
            config.forcedInduction.tonalAcousticEfficiency = forced.value("tonal_acoustic_efficiency", config.forcedInduction.tonalAcousticEfficiency);
            config.forcedInduction.turbulentJetNoiseCoefficient = forced.value("turbulent_jet_noise_coefficient", config.forcedInduction.turbulentJetNoiseCoefficient);
            config.forcedInduction.turbochargerCount = forced.value("turbocharger_count", config.forcedInduction.turbochargerCount);
            config.forcedInduction.compressorDesignMassFlowKgPerSecond = forced.value("compressor_design_mass_flow_kg_s", config.forcedInduction.compressorDesignMassFlowKgPerSecond);
            config.forcedInduction.intercoolerEffectiveness = forced.value("intercooler_effectiveness", config.forcedInduction.intercoolerEffectiveness);
            config.forcedInduction.turbineNozzleAndRotor = forced.value("turbine_nozzle_and_rotor", config.forcedInduction.turbineNozzleAndRotor);
            if (forced.contains("unit_sizes")) {
                const auto sizes = forced.at("unit_sizes").get<std::vector<double>>();
                for (std::size_t unit = 0; unit < std::min(sizes.size(), config.forcedInduction.unitSizes.size()); ++unit)
                    config.forcedInduction.unitSizes[unit] = sizes[unit];
            }
            auto& turbo = config.forcedInduction;
            turbo.sequential = forced.value("sequential", turbo.sequential);
            turbo.sequentialSwitchRpm = forced.value("sequential_switch_rpm", turbo.sequentialSwitchRpm);
            turbo.sequentialSwitchBoostShare = forced.value("sequential_switch_boost_share", turbo.sequentialSwitchBoostShare);
            turbo.sequentialHysteresisRpm = forced.value("sequential_hysteresis_rpm", turbo.sequentialHysteresisRpm);
            turbo.sequentialReturnBoostShare = forced.value("sequential_return_boost_share", turbo.sequentialReturnBoostShare);
            turbo.sequentialPreSpoolRpm = forced.value("sequential_pre_spool_rpm", turbo.sequentialPreSpoolRpm);
            turbo.sequentialPreSpoolAreaShare = forced.value("sequential_pre_spool_area_share", turbo.sequentialPreSpoolAreaShare);
            turbo.sequentialValveSeconds = forced.value("sequential_valve_s", turbo.sequentialValveSeconds);
        }
        if (engine.contains("thermal")) {
            const auto& thermal = engine.at("thermal");
            config.thermal.regulated = thermal.value("regulated", config.thermal.regulated);
            config.thermal.regulatedCoolantTemperatureC = thermal.value("regulated_coolant_c", config.thermal.regulatedCoolantTemperatureC);
            config.thermal.regulatedOilTemperatureC = thermal.value("regulated_oil_c", config.thermal.regulatedOilTemperatureC);
            config.thermal.coolantMassKjPerC = thermal.value("coolant_mass_kj_per_c", config.thermal.coolantMassKjPerC);
            config.thermal.oilMassKjPerC = thermal.value("oil_mass_kj_per_c", config.thermal.oilMassKjPerC);
            config.thermal.coolantHeatShare = thermal.value("coolant_heat_share", config.thermal.coolantHeatShare);
            config.thermal.oilHeatShare = thermal.value("oil_heat_share", config.thermal.oilHeatShare);
            config.thermal.coolingPowerKwPerC = thermal.value("cooling_power_kw_per_c", config.thermal.coolingPowerKwPerC);
            config.thermal.oilCoolingPowerKwPerC = thermal.value("oil_cooling_power_kw_per_c", config.thermal.oilCoolingPowerKwPerC);
            config.thermal.liquidCooled = thermal.value("liquid_cooled", config.thermal.liquidCooled);
            config.thermal.engineDrivenFan = thermal.value("engine_driven_fan", config.thermal.engineDrivenFan);
        }
        if (engine.contains("rotary")) {
            const auto& rotary = engine.at("rotary");
            config.rotary.generatingRadiusMm = rotary.value("generating_radius_mm", config.rotary.generatingRadiusMm);
            config.rotary.eccentricityMm = rotary.value("eccentricity_mm", config.rotary.eccentricityMm);
            config.rotary.rotorWidthMm = rotary.value("rotor_width_mm", config.rotary.rotorWidthMm);
            config.rotary.rotorCount = rotary.value("rotor_count", config.rotary.rotorCount);
        }
        if (engine.contains("exhaust_valve")) {
            const auto& valve = engine.at("exhaust_valve");
            auto& value = config.exhaustValve;
            value.openAboveRpm = valve.value("open_above_rpm", value.openAboveRpm);
            value.openAboveThrottle = valve.value("open_above_throttle", value.openAboveThrottle);
            value.travelSeconds = valve.value("travel_s", value.travelSeconds);
        }
        if (engine.contains("nitrous")) {
            const auto& kit = engine.at("nitrous");
            auto& value = config.nitrous;
            value.fitted = kit.value("fitted", value.fitted);
            value.type = kit.value("type", std::string("wet")) == "dry" ? NitrousKitType::dry : NitrousKitType::wet;
            value.shotKw = kit.value("shot_kw", value.shotKw);
            value.bottleCapacityKg = kit.value("bottle_kg", value.bottleCapacityKg);
            value.unlimitedBottle = kit.value("unlimited_bottle", value.unlimitedBottle);
            value.bottleHeater = kit.value("bottle_heater", value.bottleHeater);
            value.bottleTemperatureC = kit.value("bottle_temperature_c", value.bottleTemperatureC);
            value.minimumThrottle = kit.value("minimum_throttle", value.minimumThrottle);
            value.minimumRpm = kit.value("minimum_rpm", value.minimumRpm);
            value.maximumRpm = kit.value("maximum_rpm", value.maximumRpm);
            value.pushButton = kit.value("push_button", value.pushButton);
            value.rampSeconds = kit.value("ramp_s", value.rampSeconds);
            value.sparkRetardDegreesPer50Hp = kit.value("spark_retard_deg_per_50hp", value.sparkRetardDegreesPer50Hp);
            value.kitLambda = kit.value("kit_lambda", value.kitLambda);
        }
        if (engine.contains("engine_brake")) {
            const auto& brake = engine.at("engine_brake");
            auto& value = config.engineBrake;
            value.fitted = brake.value("fitted", value.fitted);
            value.valveLiftMm = brake.value("valve_lift_mm", value.valveLiftMm);
            value.peakAfterTdcDegrees = brake.value("peak_after_tdc_deg", value.peakAfterTdcDegrees);
            value.durationDegrees = brake.value("duration_deg", value.durationDegrees);
            value.minimumRpm = brake.value("minimum_rpm", value.minimumRpm);
            value.stageCount = brake.value("stage_count", value.stageCount);
        }
        if (engine.contains("two_stroke")) {
            const auto& ports = engine.at("two_stroke");
            config.twoStroke.exhaustPortOpenDegrees = ports.value("exhaust_port_open_deg", config.twoStroke.exhaustPortOpenDegrees);
            config.twoStroke.transferPortOpenDegrees = ports.value("transfer_port_open_deg", config.twoStroke.transferPortOpenDegrees);
            config.twoStroke.exhaustPortWidthMm = ports.value("exhaust_port_width_mm", config.twoStroke.exhaustPortWidthMm);
            config.twoStroke.transferPortWidthMm = ports.value("transfer_port_width_mm", config.twoStroke.transferPortWidthMm);
            config.twoStroke.portDischargeCoefficient = ports.value("port_discharge_coefficient", config.twoStroke.portDischargeCoefficient);
            config.twoStroke.crankcaseCompressionRatio = ports.value("crankcase_compression_ratio", config.twoStroke.crankcaseCompressionRatio);
            config.twoStroke.scavengeLoopLengthRatio = ports.value("scavenge_loop_length_ratio", config.twoStroke.scavengeLoopLengthRatio);
            config.twoStroke.powerValveClosedExhaustPortOpenDegrees = ports.value("power_valve_closed_exhaust_port_open_deg", config.twoStroke.powerValveClosedExhaustPortOpenDegrees);
            config.twoStroke.powerValveOpeningStartRpm = ports.value("power_valve_opening_start_rpm", config.twoStroke.powerValveOpeningStartRpm);
            config.twoStroke.powerValveFullyOpenRpm = ports.value("power_valve_fully_open_rpm", config.twoStroke.powerValveFullyOpenRpm);
            if (ports.contains("intake")) {
                const auto parsed = parseTwoStrokeIntake(ports.at("intake").get<std::string>());
                if (!parsed) throw std::runtime_error("Unknown two-stroke intake (crankcase_reed or cylinder_port)");
                config.twoStroke.intake = *parsed;
            }
            config.twoStroke.intakePortOpenDegreesBtdc = ports.value("intake_port_open_deg_btdc", config.twoStroke.intakePortOpenDegreesBtdc);
            config.twoStroke.intakePortWidthMm = ports.value("intake_port_width_mm", config.twoStroke.intakePortWidthMm);
            config.twoStroke.intakePortReed = ports.value("intake_port_reed", config.twoStroke.intakePortReed);
            if (ports.contains("reed")) {
                const auto& node = ports.at("reed");
                auto& reed = config.twoStroke.reed;
                reed.petalCount = node.value("petals", reed.petalCount);
                reed.freeLengthMm = node.value("free_length_mm", reed.freeLengthMm);
                reed.widthMm = node.value("width_mm", reed.widthMm);
                reed.thicknessMm = node.value("thickness_mm", reed.thicknessMm);
                reed.youngsModulusGpa = node.value("youngs_modulus_gpa", reed.youngsModulusGpa);
                reed.densityKgPerM3 = node.value("density_kg_m3", reed.densityKgPerM3);
                reed.dampingRatio = node.value("damping_ratio", reed.dampingRatio);
                reed.stopLiftMm = node.value("stop_lift_mm", reed.stopLiftMm);
                reed.windowAreaMm2 = node.value("window_area_mm2", reed.windowAreaMm2);
                reed.dischargeCoefficient = node.value("discharge_coefficient", reed.dischargeCoefficient);
            }
            if (ports.contains("inlet_tract")) {
                const auto& node = ports.at("inlet_tract");
                config.twoStroke.inletTractLengthMm = node.value("length_mm", config.twoStroke.inletTractLengthMm);
                config.twoStroke.inletTractDiameterMm = node.value("diameter_mm", config.twoStroke.inletTractDiameterMm);
                config.twoStroke.inletTractSlideFromReedMm = node.value("slide_from_reed_mm", config.twoStroke.inletTractSlideFromReedMm);
            }
            if (ports.contains("scavenge_curve")) {
                const auto& node = ports.at("scavenge_curve");
                auto& curve = config.twoStroke.scavengeCurve;
                curve.enabled = true;
                curve.k0 = node.value("k0", curve.k0);
                curve.k1 = node.value("k1", curve.k1);
                curve.k2 = node.value("k2", curve.k2);
            }
            const auto readWindows = [&ports](const char* key, std::vector<TwoStrokePortWindow>& windows) {
                if (!ports.contains(key)) return;
                windows.clear();
                for (const auto& node : ports.at(key)) {
                    TwoStrokePortWindow window;
                    window.openDegrees = node.value("open_deg", window.openDegrees);
                    window.widthMm = node.value("width_mm", window.widthMm);
                    window.topCornerRadiusMm = node.value("top_corner_radius_mm", window.topCornerRadiusMm);
                    window.bottomCornerRadiusMm = node.value("bottom_corner_radius_mm", window.bottomCornerRadiusMm);
                    window.powerValve = node.value("power_valve", window.powerValve);
                    window.dischargeCoefficient = node.value("discharge_coefficient", window.dischargeCoefficient);
                    window.duct = node.value("duct", window.duct);
                    if (node.contains("discharge_map")) {
                        const auto& map = node.at("discharge_map");
                        window.dischargeMap.areaRatios = map.value("area_ratios", std::vector<double> {});
                        window.dischargeMap.pressureRatios = map.value("pressure_ratios", std::vector<double> {});
                        window.dischargeMap.forwardCd = map.value("forward_cd", std::vector<double> {});
                        window.dischargeMap.reverseCd = map.value("reverse_cd", std::vector<double> {});
                    }
                    windows.push_back(std::move(window));
                }
            };
            readWindows("exhaust_windows", config.twoStroke.exhaustWindows);
            readWindows("transfer_windows", config.twoStroke.transferWindows);
            if (ports.contains("transfer_ducts")) {
                config.twoStroke.transferDucts.clear();
                for (const auto& node : ports.at("transfer_ducts")) {
                    TwoStrokeTransferDuct duct;
                    duct.lengthMm = node.value("length_mm", duct.lengthMm);
                    duct.crankcaseAreaMm2 = node.value("crankcase_area_mm2", duct.crankcaseAreaMm2);
                    duct.portAreaMm2 = node.value("port_area_mm2", duct.portAreaMm2);
                    config.twoStroke.transferDucts.push_back(duct);
                }
            }
        }
        if (engine.contains("combustion_calibration")) {
            const auto& calibration = engine.at("combustion_calibration");
            config.combustionCalibration.baseIgnitionDelaySeconds = calibration.value("base_ignition_delay_s", config.combustionCalibration.baseIgnitionDelaySeconds);
            config.combustionCalibration.ignitionDelayTemperatureExponent = calibration.value("ignition_delay_temperature_exponent", config.combustionCalibration.ignitionDelayTemperatureExponent);
            config.combustionCalibration.ignitionDelayPressureExponent = calibration.value("ignition_delay_pressure_exponent", config.combustionCalibration.ignitionDelayPressureExponent);
            config.combustionCalibration.wallHeatTransferCoefficientWPerK = calibration.value("wall_heat_transfer_w_per_k", config.combustionCalibration.wallHeatTransferCoefficientWPerK);
            config.combustionCalibration.residualDilutionSensitivity = calibration.value("residual_dilution_sensitivity", config.combustionCalibration.residualDilutionSensitivity);
            config.combustionCalibration.chamberTurbulenceIntensityRatio = calibration.value("chamber_turbulence_intensity_ratio", config.combustionCalibration.chamberTurbulenceIntensityRatio);
            config.combustionCalibration.ignitionSiteCount = calibration.value("ignition_site_count", config.combustionCalibration.ignitionSiteCount);
            config.combustionCalibration.compressionIgnitionDelayScale = calibration.value("compression_ignition_delay_scale", config.combustionCalibration.compressionIgnitionDelayScale);
            config.combustionCalibration.compressionIgnitionMixingTimeSeconds = calibration.value("compression_ignition_mixing_time_s", config.combustionCalibration.compressionIgnitionMixingTimeSeconds);
            config.combustionCalibration.compressionIgnitionPremixedFraction = calibration.value("compression_ignition_premixed_fraction", config.combustionCalibration.compressionIgnitionPremixedFraction);
            config.combustionCalibration.compressionIgnitionMixedPremix = calibration.value("compression_ignition_mixed_premix", config.combustionCalibration.compressionIgnitionMixedPremix);
            config.combustionCalibration.cycleVariationCoefficientOfVariation = calibration.value("cycle_variation_cov", config.combustionCalibration.cycleVariationCoefficientOfVariation);
            config.combustionCalibration.cycleVariationCorrelation = calibration.value("cycle_variation_correlation", config.combustionCalibration.cycleVariationCorrelation);
        }
        if (engine.contains("exhaust_afterfire")) {
            const auto& afterfire = engine.at("exhaust_afterfire");
            config.exhaustAfterfire.enabled = afterfire.value("enabled", config.exhaustAfterfire.enabled);
            if (afterfire.contains("strategy"))
                config.exhaustAfterfire.strategy = decodeAfterfireStrategy(
                    afterfire.at("strategy").get<std::string>());
            config.exhaustAfterfire.ignitionTemperatureK = afterfire.value("ignition_temperature_k", config.exhaustAfterfire.ignitionTemperatureK);
            config.exhaustAfterfire.reactionTimeConstantSeconds = afterfire.value("reaction_time_constant_s", config.exhaustAfterfire.reactionTimeConstantSeconds);
            config.exhaustAfterfire.reactionEfficiency = afterfire.value("reaction_efficiency", config.exhaustAfterfire.reactionEfficiency);
            config.exhaustAfterfire.overrunMinimumRpm = afterfire.value("overrun_minimum_rpm", config.exhaustAfterfire.overrunMinimumRpm);
            config.exhaustAfterfire.overrunMaximumThrottle = afterfire.value("overrun_maximum_throttle", config.exhaustAfterfire.overrunMaximumThrottle);
            config.exhaustAfterfire.overrunSparkAdvanceDegrees = afterfire.value("overrun_spark_advance_deg", config.exhaustAfterfire.overrunSparkAdvanceDegrees);
            config.exhaustAfterfire.inductionTimeSeconds = afterfire.value("induction_time_s", config.exhaustAfterfire.inductionTimeSeconds);
            config.exhaustAfterfire.inductionReferencePressureKpa = afterfire.value("induction_reference_pressure_kpa", config.exhaustAfterfire.inductionReferencePressureKpa);
            config.exhaustAfterfire.inductionActivationTemperatureK = afterfire.value("induction_activation_temperature_k", config.exhaustAfterfire.inductionActivationTemperatureK);
            config.exhaustAfterfire.inductionPressureExponent = afterfire.value("induction_pressure_exponent", config.exhaustAfterfire.inductionPressureExponent);
            config.exhaustAfterfire.inductionEquivalenceRatioExponent = afterfire.value("induction_equivalence_ratio_exponent", config.exhaustAfterfire.inductionEquivalenceRatioExponent);
            config.exhaustAfterfire.inductionDecayTimeSeconds = afterfire.value("induction_decay_time_s", config.exhaustAfterfire.inductionDecayTimeSeconds);
            config.exhaustAfterfire.minimumEquivalenceRatio = afterfire.value("minimum_equivalence_ratio", config.exhaustAfterfire.minimumEquivalenceRatio);
            config.exhaustAfterfire.maximumEquivalenceRatio = afterfire.value("maximum_equivalence_ratio", config.exhaustAfterfire.maximumEquivalenceRatio);
            config.exhaustAfterfire.quenchTemperatureK = afterfire.value("quench_temperature_k", config.exhaustAfterfire.quenchTemperatureK);
            config.exhaustAfterfire.pocketMixingTimeSeconds = afterfire.value("pocket_mixing_time_s", config.exhaustAfterfire.pocketMixingTimeSeconds);
            config.exhaustAfterfire.overrunSparkCutFraction = afterfire.value("overrun_spark_cut_fraction", config.exhaustAfterfire.overrunSparkCutFraction);
            config.exhaustAfterfire.overrunAirCharge = afterfire.value("overrun_air_charge", config.exhaustAfterfire.overrunAirCharge);
            config.exhaustAfterfire.burnDurationSeconds = afterfire.value("burn_duration_s", config.exhaustAfterfire.burnDurationSeconds);
            config.exhaustAfterfire.overrunFiringRateHz = afterfire.value("overrun_firing_rate_hz", config.exhaustAfterfire.overrunFiringRateHz);
        }
        if (engine.contains("runner_acoustics")) {
            const auto& acoustics = engine.at("runner_acoustics");
            config.runnerAcoustics.enabled = acoustics.value("enabled", config.runnerAcoustics.enabled);
            config.runnerAcoustics.dampingRatio = acoustics.value("damping_ratio", config.runnerAcoustics.dampingRatio);
            config.runnerAcoustics.couplingGain = acoustics.value("coupling_gain", config.runnerAcoustics.couplingGain);
            config.runnerAcoustics.maximumPressureAmplitudeKpa = acoustics.value("maximum_pressure_amplitude_kpa", config.runnerAcoustics.maximumPressureAmplitudeKpa);
        }
        if (engine.contains("structural_nvh"))
            config.structuralNvh =
                decodeStructuralNvh(engine.at("structural_nvh"));
        if (engine.contains("camshafts")) {
            const auto& cams = engine.at("camshafts");
            config.camshafts = decodeCamshaft(cams);
        }
        config.intake.plenumVolumeLitres = config.plenumVolumeLitres;
        config.intake.throttleDiameterMm = config.throttleDiameterMm;
        if (engine.contains("intake")) {
            const auto& intake = engine.at("intake");
            config.intake.plenumVolumeLitres = intake.value("plenum_volume_l", config.intake.plenumVolumeLitres);
            config.intake.throttleDiameterMm = intake.value("throttle_diameter_mm", config.intake.throttleDiameterMm);
            config.intake.throttleCount = intake.value("throttle_count", config.intake.throttleCount);
            config.intake.throttleDischargeCoefficient = intake.value("throttle_discharge_coefficient", config.intake.throttleDischargeCoefficient);
            readCarburettor(intake, config.intake.carburettor);
            config.intake.runnerLengthMm = intake.value("runner_length_mm", config.intake.runnerLengthMm);
            config.intake.runnerDiameterMm = intake.value("runner_diameter_mm", config.intake.runnerDiameterMm);
            config.intake.runnerPlenumDiameterMm = intake.value("runner_plenum_diameter_mm", config.intake.runnerPlenumDiameterMm);
            config.intake.airboxVolumeLitres = intake.value("airbox_volume_l", config.intake.airboxVolumeLitres);
            config.intake.podFilter = intake.value("pod_filter", config.intake.podFilter);
            config.intake.individualThrottles = intake.value("individual_throttles", config.intake.individualThrottles);
            config.intake.throttleDistanceFromValveMm = intake.value("throttle_distance_from_valve_mm", config.intake.throttleDistanceFromValveMm);
            config.intake.inletDuctLengthMm = intake.value("inlet_duct_length_mm", config.intake.inletDuctLengthMm);
            config.intake.inletDuctDiameterMm = intake.value("inlet_duct_diameter_mm", config.intake.inletDuctDiameterMm);
            config.intake.bellmouthDiameterMm = intake.value("bellmouth_diameter_mm", config.intake.bellmouthDiameterMm);
            config.intake.idleBypassAreaMm2 = intake.value("idle_bypass_area_mm2", config.intake.idleBypassAreaMm2);
            config.intake.closedThrottleLeakageAreaMm2 = intake.value("closed_throttle_leak_mm2", config.intake.closedThrottleLeakageAreaMm2);
            config.intake.throttleGamma = intake.value("throttle_gamma", config.intake.throttleGamma);
            if (intake.contains("throttle_closing_time_constant_s"))
                config.throttleClosingTimeConstantS = intake.at("throttle_closing_time_constant_s").get<double>();
            if (intake.contains("throttle_opening_time_constant_s"))
                config.throttleOpeningTimeConstantS = intake.at("throttle_opening_time_constant_s").get<double>();
        }
        if (engine.contains("crankshafts")) {
            for (const auto& item : engine.at("crankshafts")) {
                CrankshaftConfig crankshaft;
                crankshaft.id = item.at("id");
                crankshaft.positionXMm = item.value("position_x_mm", 0.0);
                crankshaft.positionYMm = item.value("position_y_mm", 0.0);
                crankshaft.phaseOffsetDegrees = item.value("phase_offset_deg", 0.0);
                crankshaft.rotationRatio = item.value("rotation_ratio", 1.0);
                crankshaft.massKg = item.value("mass_kg", crankshaft.massKg);
                crankshaft.flywheelMassKg = item.value("flywheel_mass_kg", crankshaft.flywheelMassKg);
                crankshaft.momentOfInertiaKgM2 = item.value("moment_of_inertia_kg_m2", config.rotatingInertiaKgM2);
                crankshaft.frictionTorqueNm = item.value("friction_torque_nm", 0.0);
                config.crankshafts.push_back(crankshaft);
            }
        }
        if (engine.contains("crank_journals")) {
            for (const auto& journal : engine.at("crank_journals"))
                config.crankJournals.push_back({ journal.at("id").get<std::uint32_t>(),
                    journal.at("angle_deg").get<double>(), journal.at("throw_mm").get<double>(),
                    journal.value("crankshaft_id", std::uint32_t { 1 }) });
        }
        if (engine.contains("exhaust")) {
            const auto& exhaust = engine.at("exhaust");
            config.exhaust = { exhaust.value("primary_length_mm", 480.0), exhaust.value("primary_diameter_mm", 42.0),
                exhaust.value("collector_diameter_mm", 58.0), exhaust.value("muffler_restriction", 0.28),
                exhaust.value("outlet_diameter_mm", 65.0), exhaust.value("collector_volume_l", 2.0),
                exhaust.value("outlet_discharge_coefficient", 0.72),
                exhaust.value("muffler_chamber_diameter_mm", 0.0),
                exhaust.value("muffler_chamber_length_mm", 0.0),
                exhaust.value("muffler_packing_flow_resistivity_pa_s_m2", 0.0),
                exhaust.value("muffler_packing_thickness_mm", 0.0),
                exhaust.value("muffler_perforated_open_area_ratio", 0.0),
                exhaust.value("midpipe_length_mm", 0.0),
                exhaust.value("midpipe_diameter_mm", 0.0) };
        }
        if (engine.contains("transmission")) {
            const auto& transmission = engine.at("transmission");
            config.transmission.gearRatios = transmission.value("gear_ratios", config.transmission.gearRatios);
            config.transmission.finalDriveRatio = transmission.value("final_drive_ratio", config.transmission.finalDriveRatio);
            config.transmission.maxClutchTorqueNm = transmission.value("max_clutch_torque_nm", config.transmission.maxClutchTorqueNm);
            config.transmission.drivelineEfficiency = transmission.value("driveline_efficiency", config.transmission.drivelineEfficiency);
            config.transmission.drivenWheelInertiaKgM2 = transmission.value("driven_wheel_inertia_kg_m2", config.transmission.drivenWheelInertiaKgM2);
            config.transmission.clutchLockSpeedRpm = transmission.value("clutch_lock_speed_rpm", config.transmission.clutchLockSpeedRpm);
            config.transmission.shiftDurationSeconds = transmission.value("shift_duration_s", config.transmission.shiftDurationSeconds);
            config.transmission.automaticShifting = transmission.value("automatic_shifting", config.transmission.automaticShifting);
            config.transmission.automaticUpshiftRpm = transmission.value("automatic_upshift_rpm", config.transmission.automaticUpshiftRpm);
            config.transmission.automaticDownshiftRpm = transmission.value("automatic_downshift_rpm", config.transmission.automaticDownshiftRpm);
            config.transmission.reverseRatio = transmission.value("reverse_ratio", config.transmission.reverseRatio);
            config.transmission.gearboxInputInertiaKgM2 = transmission.value("gearbox_input_inertia_kg_m2", config.transmission.gearboxInputInertiaKgM2);
            config.transmission.differentialInertiaKgM2 = transmission.value("differential_inertia_kg_m2", config.transmission.differentialInertiaKgM2);
            config.transmission.clutchThermalCapacityJPerC = transmission.value("clutch_thermal_capacity_j_per_c", config.transmission.clutchThermalCapacityJPerC);
            config.transmission.clutchCoolingWPerC = transmission.value("clutch_cooling_w_per_c", config.transmission.clutchCoolingWPerC);
            config.transmission.clutchFadeStartTemperatureC = transmission.value("clutch_fade_start_temperature_c", config.transmission.clutchFadeStartTemperatureC);
            config.transmission.clutchFailureTemperatureC = transmission.value("clutch_failure_temperature_c", config.transmission.clutchFailureTemperatureC);
            config.transmission.shiftTorqueCutFraction = transmission.value("shift_torque_cut_fraction", config.transmission.shiftTorqueCutFraction);
            if (transmission.contains("shift_style")) {
                const auto styleName = transmission.at("shift_style").get<std::string>();
                const auto style = parseShiftStyle(styleName);
                if (!style) throw std::invalid_argument("Unknown shift style: " + styleName);
                config.transmission.shiftStyle = *style;
            }
            config.transmission.quickshifter = transmission.value("quickshifter", config.transmission.quickshifter);
            config.transmission.quickshifterCutSeconds = transmission.value("quickshifter_cut_s", config.transmission.quickshifterCutSeconds);
            config.transmission.autoBlipper = transmission.value("auto_blipper", config.transmission.autoBlipper);
            config.transmission.dualClutchUpshiftRetardDegrees = transmission.value(
                "dual_clutch_upshift_retard_deg", config.transmission.dualClutchUpshiftRetardDegrees);
            config.transmission.dualClutchUpshiftCylinderCutFraction = transmission.value(
                "dual_clutch_upshift_cylinder_cut", config.transmission.dualClutchUpshiftCylinderCutFraction);
            config.transmission.centrifugalClutch = transmission.value(
                "centrifugal_clutch", config.transmission.centrifugalClutch);
            config.transmission.centrifugalClutchEngageRpm = transmission.value(
                "centrifugal_clutch_engage_rpm", config.transmission.centrifugalClutchEngageRpm);
            config.transmission.variatorCruiseRpm = transmission.value(
                "variator_cruise_rpm", config.transmission.variatorCruiseRpm);
            config.transmission.variatorFullThrottleRpm = transmission.value(
                "variator_full_throttle_rpm", config.transmission.variatorFullThrottleRpm);
            config.transmission.variatorRollerMassGrams = transmission.value(
                "variator_roller_mass_g", config.transmission.variatorRollerMassGrams);
            config.transmission.variatorSpringForceRatio = transmission.value(
                "variator_spring_force_ratio", config.transmission.variatorSpringForceRatio);
        }
        if (engine.contains("vehicle")) {
            const auto& vehicle = engine.at("vehicle");
            config.vehicle.massKg = vehicle.value("mass_kg", config.vehicle.massKg);
            config.vehicle.dragCoefficient = vehicle.value("drag_coefficient", config.vehicle.dragCoefficient);
            config.vehicle.frontalAreaM2 = vehicle.value("frontal_area_m2", config.vehicle.frontalAreaM2);
            config.vehicle.tireRadiusM = vehicle.value("tire_radius_m", config.vehicle.tireRadiusM);
            config.vehicle.rollingResistanceCoefficient = vehicle.value("rolling_resistance_coefficient",
                                                                        config.vehicle.rollingResistanceCoefficient);
            config.vehicle.tireFrictionCoefficient = vehicle.value("tire_friction_coefficient", config.vehicle.tireFrictionCoefficient);
            config.vehicle.tyreGripLimitEnabled = vehicle.value("tyre_grip_limit_enabled", config.vehicle.tyreGripLimitEnabled);
            config.vehicle.drivenAxleLayout = decodeDrivenAxleLayout(
                vehicle.value("driven_axle_layout",
                    std::string { drivenAxleLayoutName(
                        config.vehicle.drivenAxleLayout) }));
            config.vehicle.drivenAxleBrakeFraction = vehicle.value("driven_axle_brake_fraction", config.vehicle.drivenAxleBrakeFraction);
            config.vehicle.drivenAxleWeightFraction = vehicle.value("driven_axle_weight_fraction", config.vehicle.drivenAxleWeightFraction);
            config.vehicle.wheelbaseM =
                vehicle.value("wheelbase_m", config.vehicle.wheelbaseM);
            config.vehicle.centerOfGravityHeightM =
                vehicle.value("center_of_gravity_height_m",
                    config.vehicle.centerOfGravityHeightM);
            config.vehicle.maximumBrakeForceN = vehicle.value("maximum_brake_force_n", config.vehicle.maximumBrakeForceN);
        }
        if (engine.contains("ignition")) {
            const auto& ignition = engine.at("ignition");
            config.ignition.revLimitRpm = ignition.value("rev_limit_rpm", config.redlineRpm);
            config.ignition.limiterDurationSeconds = ignition.value("limiter_duration_s", config.ignition.limiterDurationSeconds);
            config.ignition.limiterKeepsFuel = ignition.value("limiter_keeps_fuel", config.ignition.limiterKeepsFuel);
            if (ignition.contains("timing_curve")) {
                config.ignition.timingCurve.clear();
                for (const auto& sample : ignition.at("timing_curve"))
                    config.ignition.timingCurve.push_back({ sample.at("rpm"), sample.at("advance_deg") });
            }
            if (ignition.contains("knock_limit_curve")) {
                config.ignition.knockLimitCurve.clear();
                for (const auto& sample : ignition.at("knock_limit_curve"))
                    config.ignition.knockLimitCurve.push_back({ sample.at("rpm"), sample.at("advance_deg"),
                                                                sample.at("map_kpa") });
            }
        } else config.ignition.revLimitRpm = config.redlineRpm;
        if (engine.contains("injection")) {
            const auto& injection = engine.at("injection");
            const auto mode = injection.value("mode", std::string { "direct" });
            if (mode == "port") {
                config.injection.mode = InjectionMode::port;
                config.injection.startAngleDegrees = 250.0;
                config.injection.endAngleDegrees = 620.0;
                config.injection.injectorFlowMgPerSecond = 5'000.0;
                config.injection.railPressureBar = 4.0;
                config.injection.referencePressureBar = 4.0;
                config.injection.wallFilmFraction = 0.22;
                config.injection.vaporisationTimeConstantSeconds = 0.26;
            }
            else if (mode == "direct") config.injection.mode = InjectionMode::direct;
            else return { std::nullopt, "Unknown injection mode: " + mode };
            config.injection.startAngleDegrees = injection.value("start_angle_deg", config.injection.startAngleDegrees);
            config.injection.endAngleDegrees = injection.value("end_angle_deg", config.injection.endAngleDegrees);
            config.injection.injectorFlowMgPerSecond = injection.value("injector_flow_mg_s", config.injection.injectorFlowMgPerSecond);
            config.injection.fuelTemperatureC = injection.value("fuel_temperature_c", config.injection.fuelTemperatureC);
            config.injection.railPressureBar = injection.value("rail_pressure_bar", config.injection.railPressureBar);
            config.injection.referencePressureBar = injection.value("reference_pressure_bar", config.injection.referencePressureBar);
            config.injection.wallFilmFraction = injection.value("wall_film_fraction", config.injection.wallFilmFraction);
            config.injection.vaporisationTimeConstantSeconds = injection.value("vaporisation_time_constant_s", config.injection.vaporisationTimeConstantSeconds);
            config.injection.latentHeatKjPerKg = injection.value("latent_heat_kj_per_kg", config.injection.latentHeatKjPerKg);
            config.injection.directChargeCoolingEfficiency = injection.value("direct_charge_cooling_efficiency", config.injection.directChargeCoolingEfficiency);
            config.injection.portChargeCoolingEfficiency = injection.value("port_charge_cooling_efficiency", config.injection.portChargeCoolingEfficiency);
            config.injection.directSprayVaporisationTimeConstantSeconds = injection.value("direct_spray_vaporisation_time_constant_s", config.injection.directSprayVaporisationTimeConstantSeconds);
            config.injection.directSprayEntrainmentTimeConstantSeconds = injection.value("direct_spray_entrainment_time_constant_s", config.injection.directSprayEntrainmentTimeConstantSeconds);
            if (injection.contains("full_load_fuel_limit")) {
                config.injection.fullLoadFuelLimit.clear();
                for (const auto& sample : injection.at("full_load_fuel_limit"))
                    config.injection.fullLoadFuelLimit.push_back({
                        sample.at("rpm").get<double>(),
                        sample.at("mg_per_cycle").get<double>() });
            }
        }
        if (engine.contains("solver")) {
            const auto& solver = engine.at("solver");
            config.solver.mechanicalFrequencyHz = solver.value("mechanical_frequency_hz", config.solver.mechanicalFrequencyHz);
            config.solver.maximumMechanicalFrequencyHz = solver.value("maximum_frequency_hz", config.solver.maximumMechanicalFrequencyHz);
            config.solver.maximumCrankDegreesPerStep = solver.value("maximum_crank_deg_per_step", config.solver.maximumCrankDegreesPerStep);
            config.solver.gasSubsteps = solver.value("gas_substeps", config.solver.gasSubsteps);
            config.solver.exhaustOutletRefinementMm = solver.value("exhaust_outlet_refinement_mm", config.solver.exhaustOutletRefinementMm);
        }
        if (engine.contains("banks")) {
            for (const auto& item : engine.at("banks")) {
                CylinderBankConfig bank;
                bank.id = item.at("id");
                bank.angleDegrees = item.value("angle_deg", 0.0);
                bank.cylinderIds = item.value("cylinder_ids", std::vector<std::uint32_t> {});
                bank.intakeId = item.value("intake_id", std::uint32_t { 0 });
                bank.exhaustPathId = item.value("exhaust_path_id", std::uint32_t { 0 });
                bank.camshafts = item.contains("camshafts") ? decodeCamshaft(item.at("camshafts")) : config.camshafts;
                config.banks.push_back(std::move(bank));
            }
        }
        if (engine.contains("intake_paths")) {
            for (const auto& item : engine.at("intake_paths")) {
                IntakePathConfig path;
                path.id = item.at("id");
                path.cylinderIds = item.value("cylinder_ids", std::vector<std::uint32_t> {});
                if (item.contains("geometry")) {
                    const auto& geometry = item.at("geometry");
                    path.geometry.plenumVolumeLitres = geometry.value("plenum_volume_l", path.geometry.plenumVolumeLitres);
                    path.geometry.throttleDiameterMm = geometry.value("throttle_diameter_mm", path.geometry.throttleDiameterMm);
                    path.geometry.throttleCount = geometry.value("throttle_count", path.geometry.throttleCount);
                    path.geometry.throttleDischargeCoefficient = geometry.value("throttle_discharge_coefficient", path.geometry.throttleDischargeCoefficient);
                    readCarburettor(geometry, path.geometry.carburettor);
                    path.geometry.runnerLengthMm = geometry.value("runner_length_mm", path.geometry.runnerLengthMm);
                    path.geometry.runnerDiameterMm = geometry.value("runner_diameter_mm", path.geometry.runnerDiameterMm);
                    path.geometry.runnerPlenumDiameterMm = geometry.value("runner_plenum_diameter_mm", path.geometry.runnerPlenumDiameterMm);
                    path.geometry.airboxVolumeLitres = geometry.value("airbox_volume_l", path.geometry.airboxVolumeLitres);
                    path.geometry.podFilter = geometry.value("pod_filter", path.geometry.podFilter);
                    path.geometry.individualThrottles = geometry.value("individual_throttles", path.geometry.individualThrottles);
                    path.geometry.throttleDistanceFromValveMm = geometry.value("throttle_distance_from_valve_mm", path.geometry.throttleDistanceFromValveMm);
                    path.geometry.inletDuctLengthMm = geometry.value("inlet_duct_length_mm", path.geometry.inletDuctLengthMm);
                    path.geometry.inletDuctDiameterMm = geometry.value("inlet_duct_diameter_mm", path.geometry.inletDuctDiameterMm);
                    path.geometry.bellmouthDiameterMm = geometry.value("bellmouth_diameter_mm", path.geometry.bellmouthDiameterMm);
                    path.geometry.idleBypassAreaMm2 = geometry.value("idle_bypass_area_mm2", path.geometry.idleBypassAreaMm2);
                    path.geometry.closedThrottleLeakageAreaMm2 = geometry.value("closed_throttle_leak_mm2", path.geometry.closedThrottleLeakageAreaMm2);
                    path.geometry.throttleGamma = geometry.value("throttle_gamma", path.geometry.throttleGamma);
                }
                config.intakePaths.push_back(std::move(path));
            }
        }
        if (engine.contains("acoustic_observer")) {
            const auto& observer = engine.at("acoustic_observer");
            if (observer.contains("left_microphone_m"))
                config.acousticObserver.leftMicrophoneM = decodePoint(
                    observer.at("left_microphone_m"),
                    config.acousticObserver.leftMicrophoneM);
            if (observer.contains("right_microphone_m"))
                config.acousticObserver.rightMicrophoneM = decodePoint(
                    observer.at("right_microphone_m"),
                    config.acousticObserver.rightMicrophoneM);
            config.acousticObserver.soundSpeedMps = observer.value(
                "sound_speed_mps", config.acousticObserver.soundSpeedMps);
            config.acousticObserver.listeningDistanceM = observer.value(
                "listening_distance_m",
                config.acousticObserver.listeningDistanceM);
        }
        if (engine.contains("exhaust_paths")) {
            for (const auto& item : engine.at("exhaust_paths")) {
                ExhaustPathConfig path;
                path.id = item.at("id");
                path.cylinderIds = item.value("cylinder_ids", std::vector<std::uint32_t> {});
                path.impulseResponsePath = item.value("impulse_response", std::string {});
                path.audioVolume = item.value("audio_volume", 1.0);
                path.turbocharger = item.value("turbocharger", std::int32_t { -1 });
                if (item.contains("acoustic_position_m"))
                    path.acousticPositionM = decodePoint(item.at("acoustic_position_m"));
                if (item.contains("acoustic_axis"))
                    path.acousticAxis = decodePoint(
                        item.at("acoustic_axis"), path.acousticAxis);
                path.acousticTermination = decodeTermination(item.value(
                    "acoustic_termination", std::string("unflanged")));
                if (item.contains("geometry")) {
                    const auto& geometry = item.at("geometry");
                    path.geometry.primaryLengthMm = geometry.value("primary_length_mm", path.geometry.primaryLengthMm);
                    path.geometry.primaryDiameterMm = geometry.value("primary_diameter_mm", path.geometry.primaryDiameterMm);
                    path.geometry.collectorDiameterMm = geometry.value("collector_diameter_mm", path.geometry.collectorDiameterMm);
                    path.geometry.mufflerRestriction = geometry.value("muffler_restriction", path.geometry.mufflerRestriction);
                    path.geometry.outletDiameterMm = geometry.value("outlet_diameter_mm", path.geometry.outletDiameterMm);
                    path.geometry.collectorVolumeLitres = geometry.value("collector_volume_l", path.geometry.collectorVolumeLitres);
                    path.geometry.outletDischargeCoefficient = geometry.value("outlet_discharge_coefficient", path.geometry.outletDischargeCoefficient);
                    path.geometry.mufflerChamberDiameterMm = geometry.value("muffler_chamber_diameter_mm", path.geometry.mufflerChamberDiameterMm);
                    path.geometry.mufflerChamberLengthMm = geometry.value("muffler_chamber_length_mm", path.geometry.mufflerChamberLengthMm);
                    path.geometry.mufflerPackingFlowResistivityPaSPerM2 = geometry.value(
                        "muffler_packing_flow_resistivity_pa_s_m2", path.geometry.mufflerPackingFlowResistivityPaSPerM2);
                    path.geometry.mufflerPackingThicknessMm = geometry.value(
                        "muffler_packing_thickness_mm", path.geometry.mufflerPackingThicknessMm);
                    path.geometry.mufflerPerforatedOpenAreaRatio = geometry.value(
                        "muffler_perforated_open_area_ratio", path.geometry.mufflerPerforatedOpenAreaRatio);
                    path.geometry.midpipeLengthMm = geometry.value(
                        "midpipe_length_mm", path.geometry.midpipeLengthMm);
                    path.geometry.midpipeDiameterMm = geometry.value(
                        "midpipe_diameter_mm", path.geometry.midpipeDiameterMm);
                }
                if (item.contains("graph") && !item.at("graph").is_null()) {
                    const auto& encodedGraph = item.at("graph");
                    ExhaustNetworkConfig network;
                    for (const auto& encodedComponent : encodedGraph.at("components")) {
                        const auto typeName = encodedComponent.at("type").get<std::string>();
                        const auto type = decodeExhaustComponentType(typeName);
                        if (!type) return { std::nullopt, "Unknown exhaust component type: " + typeName };
                        ExhaustComponentConfig component;
                        component.id = encodedComponent.at("id");
                        component.type = *type;
                        component.lengthMm = encodedComponent.value("length_mm", component.lengthMm);
                        component.diameterMm = encodedComponent.value("diameter_mm", component.diameterMm);
                        component.outletDiameterMm = encodedComponent.value(
                            "outlet_diameter_mm", component.outletDiameterMm);
                        component.volumeLitres = encodedComponent.value("volume_l", component.volumeLitres);
                        component.restriction = encodedComponent.value("restriction", component.restriction);
                        component.resonanceHz = encodedComponent.value("resonance_hz", component.resonanceHz);
                        component.acousticGain = encodedComponent.value("acoustic_gain", component.acousticGain);
                        component.dischargeCoefficient = encodedComponent.value(
                            "discharge_coefficient", component.dischargeCoefficient);
                        component.packingFlowResistivityPaSPerM2 = encodedComponent.value(
                            "packing_flow_resistivity_pa_s_m2",
                            component.packingFlowResistivityPaSPerM2);
                        component.packingThicknessMm = encodedComponent.value(
                            "packing_thickness_mm", component.packingThicknessMm);
                        component.perforatedOpenAreaRatio = encodedComponent.value(
                            "perforated_open_area_ratio",
                            component.perforatedOpenAreaRatio);
                        component.catalystCellDensityCpsi = encodedComponent.value(
                            "catalyst_cell_density_cpsi",
                            component.catalystCellDensityCpsi);
                        component.catalystOpenAreaRatio = encodedComponent.value(
                            "catalyst_open_area_ratio",
                            component.catalystOpenAreaRatio);
                        component.catalystSubstrateVolumetricHeatCapacityJPerM3K =
                            encodedComponent.value(
                                "catalyst_substrate_volumetric_heat_capacity_j_m3_k",
                                component.catalystSubstrateVolumetricHeatCapacityJPerM3K);
                        component.crossoverCoupling = encodedComponent.value(
                            "crossover_coupling", component.crossoverCoupling);
                        component.inletValve = encodedComponent.value(
                            "inlet_valve", component.inletValve);
                        if (encodedComponent.contains("acoustic_position_m"))
                            component.acousticPositionM = decodePoint(
                                encodedComponent.at("acoustic_position_m"));
                        if (encodedComponent.contains("acoustic_axis"))
                            component.acousticAxis = decodePoint(
                                encodedComponent.at("acoustic_axis"),
                                component.acousticAxis);
                        component.acousticTermination = decodeTermination(
                            encodedComponent.value("acoustic_termination",
                                std::string("unflanged")));
                        network.components.push_back(component);
                    }
                    for (const auto& encodedConnection : encodedGraph.at("cylinder_connections"))
                        network.cylinderConnections.push_back({ encodedConnection.at("cylinder_id"),
                            encodedConnection.at("to_component_id") });
                    for (const auto& encodedConnection : encodedGraph.at("connections"))
                        network.connections.push_back({
                            encodedConnection.at("from_component_id"),
                            encodedConnection.at("to_component_id"),
                            decodeOptionalCrossoverPort(
                                encodedConnection, "from_port"),
                            decodeOptionalCrossoverPort(
                                encodedConnection, "to_port") });
                    path.network = std::move(network);
                }
                config.exhaustPaths.push_back(std::move(path));
            }
        }
        for (const auto& item : engine.at("cylinders")) {
            const std::uint32_t cylinderId = item.at("id");
            double crankOffset = 0.0;
            if (item.contains("crank_offset_deg")) {
                crankOffset = item.at("crank_offset_deg").get<double>();
            } else {
                const auto it = std::find(config.firingOrder.begin(), config.firingOrder.end(), cylinderId);
                if (it != config.firingOrder.end()) {
                    const auto orderIndex = static_cast<double>(std::distance(config.firingOrder.begin(), it));
                    crankOffset = orderIndex * (cycleDegreesOf(config.cycle) / static_cast<double>(config.firingOrder.size()));
                }
            }
            CylinderConfig cylinder {
                cylinderId, item.at("bore_mm"), item.at("stroke_mm"), item.at("connecting_rod_mm"),
                item.at("piston_mass_g"), item.at("compression_ratio"), item.at("ignition_offset_deg"),
                item.at("efficiency_offset"), crankOffset };
            cylinder.crankJournalId = item.value("crank_journal_id", std::uint32_t { 0 });
            cylinder.connectingRodMassGrams = item.value("connecting_rod_mass_g", cylinder.connectingRodMassGrams);
            cylinder.bankOffsetDegrees = item.value("bank_offset_deg", 0.0);
            cylinder.bankId = item.value("bank_id", std::uint32_t { 0 });
            cylinder.intakeRunnerLengthMm = item.value("intake_runner_length_mm", cylinder.intakeRunnerLengthMm);
            cylinder.intakeRunnerDiameterMm = item.value("intake_runner_diameter_mm", cylinder.intakeRunnerDiameterMm);
            cylinder.exhaustPrimaryLengthMm = item.value("exhaust_primary_length_mm", cylinder.exhaustPrimaryLengthMm);
            cylinder.soundAttenuation = item.value("sound_attenuation", cylinder.soundAttenuation);
            cylinder.blowByCoefficient = item.value("blow_by_coefficient", cylinder.blowByCoefficient);
            cylinder.pistonFrictionCoefficient = item.value("piston_friction_coefficient", cylinder.pistonFrictionCoefficient);
            cylinder.pistonBreakawayForceN = item.value("piston_breakaway_force_n", cylinder.pistonBreakawayForceN);
            cylinder.pistonBreakawayVelocityMps = item.value("piston_breakaway_velocity_mps", cylinder.pistonBreakawayVelocityMps);
            cylinder.pistonViscousFrictionNsPerM = item.value("piston_viscous_friction_ns_per_m", cylinder.pistonViscousFrictionNsPerM);
            const auto rodType = item.value("connecting_rod_type", std::string { "conventional" });
            if (rodType == "conventional") cylinder.connectingRodType = ConnectingRodType::conventional;
            else if (rodType == "master") cylinder.connectingRodType = ConnectingRodType::master;
            else if (rodType == "articulated") cylinder.connectingRodType = ConnectingRodType::articulated;
            else return { std::nullopt, "Unknown connecting-rod type: " + rodType };
            cylinder.masterCylinderId = item.value("master_cylinder_id", std::uint32_t { 0 });
            cylinder.articulatedJournalRadiusMm = item.value("articulated_journal_radius_mm", 0.0);
            cylinder.articulatedJournalAngleDegrees = item.value("articulated_journal_angle_deg", 0.0);
            cylinder.deckHeightMm = item.value("deck_height_mm", 0.0);
            cylinder.compressionHeightMm = item.value("compression_height_mm", 0.0);
            cylinder.wristPinOffsetMm = item.value("wrist_pin_offset_mm", 0.0);
            cylinder.pistonCrownVolumeCc = item.value("piston_crown_volume_cc", 0.0);
            cylinder.headChamberVolumeCc = item.value("head_chamber_volume_cc", 0.0);
            cylinder.headGasketThicknessMm = item.value("head_gasket_thickness_mm", 0.0);
            cylinder.connectingRodMomentOfInertiaKgM2 = item.value("connecting_rod_inertia_kg_m2", 0.0);
            cylinder.intakeValveCount = item.value("intake_valve_count", cylinder.intakeValveCount);
            cylinder.exhaustValveCount = item.value("exhaust_valve_count", cylinder.exhaustValveCount);
            cylinder.intakeValveDiameterMm = item.value("intake_valve_diameter_mm", 0.0);
            cylinder.exhaustValveDiameterMm = item.value("exhaust_valve_diameter_mm", 0.0);
            config.cylinders.push_back(cylinder);
        }
        if (const auto voicing = engine.find("audio_voicing"); voicing != engine.end()) {
            config.audioVoicingFamily = voicing->value("family", std::string {});
            config.audioVoicingKey = voicing->value("key", std::string {});
        }
        normaliseEngineConfig(config);
        if (repairs != nullptr) *repairs = repairEngineConfigRanges(config);
        if (const auto error = validateEngineConfig(config)) return { std::nullopt, *error };
        EngineDecodeResult decoded(std::move(config));
        decoded.writtenBy = std::move(writtenBy);
        return decoded;
    } catch (const std::exception& error) { return { std::nullopt, error.what() }; }
}
} // namespace

EngineDecodeResult JsonEngineSerializer::decode(std::string_view text) const noexcept {
    return decode(text, nullptr);
}

EngineDecodeResult JsonEngineSerializer::decode(std::string_view text,
                                                std::vector<std::string>* repairs) const noexcept {
    try {
        const auto document = Json::parse(text);
        auto decoded = decodeEngineDocument(document, repairs);
        if (decoded) {
            std::set<std::string> unread;
            std::vector<UnreadEngineSetting::Step> steps;
            collectUnreadKeys(document, {}, unread, steps, decoded.config->unreadSettings);
            decoded.unknownKeys.assign(unread.begin(), unread.end());
        }
        return decoded;
    } catch (const std::exception& error) { return { std::nullopt, error.what() }; }
}

detail::KeyVocabulary detail::engineKeyVocabulary(const EngineConfig& config) {
    KeyVocabulary vocabulary;
    try {
        const auto document = Json::parse(JsonEngineSerializer {}.encode(config));
        if (decodeEngineDocument(document, nullptr)) collectVocabulary(document, {}, vocabulary);
    } catch (const std::exception&) {
        vocabulary.clear();
    }
    return vocabulary;
}
} // namespace enginelab
