// Offline wide-open-throttle dyno sweep.
//
// PhysicsPerfHarness measures three load points chosen for the *perf* budget;
// this tool sweeps the whole rev range so a torque/power curve can be compared
// against a manufacturer number. It holds each rpm with the same absorber the
// perf harness uses (a PI controller on state.load at throttle = 1.0) and
// reports work/angle/time from each completed brake-cycle event exactly once.
// EngineState's cycle averages are intentionally not sampled here: they are
// latched for display and would repeat a cycle at the 240 Hz outer-frame rate.
//
// It warm-starts each point from the previous one (ascending rpm), so the
// settle time can be shorter than a cold measurePoint. Absolutes still come
// from here, not from the --trace instrument, which changes substep structure.
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/calibration/CalibrationEditing.hpp>
#include <enginelab/calibration/CalibrationStore.hpp>
#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/calibration/EcuCalibrationKeys.hpp>
#include <enginelab/catalog/SavedEngines.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/foundation/EngineTypes.hpp>
#include <enginelab/foundation/TurboSizing.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/simulation/DynoAbsorberController.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>
#include <enginelab/simulation/SimulationAccuracy.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// The outer frame the absorber and the controls step at, 240 Hz as in the
// application. A feature locked to a crank speed whose firing frequency sits
// near this rate or its half can be its alias: `--frame-hz` moves it.
double frameSeconds = 1.0 / 240.0;
// --exhaust-whole: a two-stroke's pipes as one network, one CFL step for all.
std::optional<bool> partitionExhaustNetworkOverride;
// --saved-ecu: a saved engine runs on the ECU tables saved with it, as the
// application runs it, instead of the calibration its configuration implies.
std::optional<enginelab::calibration::CalibrationDraft> savedCalibration;
// --pipe-temperature: the first exhaust path's mean gas temperature, element by
// element (port to outlet), on stderr after each point. A pipe's resonance
// moves with the speed of sound in it, so this says how hot the gas is where a
// tuned length is read.
bool pipeTemperatureReport = false;
// --scavenging: a two-stroke's gas exchange after each point, on stderr: the
// trapped scavenging efficiency (Blair's SE), the trapping efficiency (fresh
// air trapped over fresh air delivered, per cylinder and cycle) and the
// delivery ratio (delivered_ve), cylinder and frame means over the sample, so
// a sweep reads as an SE-DR curve against a measured one.
bool scavengingReport = false;
// --accuracy: the numerical resolution of every point (SimulationAccuracy.hpp),
// applied before --exhaust-cell-mm, --crank-degrees and --coupling-us, which
// then override one knob each. What each engine ran is said on stderr.
enginelab::AccuracyProfile accuracyProfile = enginelab::AccuracyProfile::realtime;
// --mass-ledger: keep the exhaust network's mass ledger and say, after each
// point, its conservation error and the mass of the exchanges a cylinder
// refused, both over the mass that crossed the network during the point.
bool massLedgerReport = false;
// --taper-refine k, --min-duct-cells n: a non-uniform exhaust mesh, the
// cones k times finer than the rest, no duct under n cells (convergence
// experiments only; absent leaves the uniform mesh).
std::optional<double> taperedDuctRefinement;
std::optional<std::size_t> minimumCellsPerDuct;
// --intake-cell-mm: the intake ducts' target cell (transfer ducts, runners and a
// two-stroke's inlet tract), applied after --accuracy (one factor alone).
std::optional<double> intakeCellMillimetres;
// --exhaust-port-plateau: the exhaust port's effective area as a fraction of
// the valve head area (production 0.51), to read a measured flow bench against.
std::optional<double> exhaustPortPlateauOverride;
// --intake-port-plateau: the same for the intake port (production 0.58).
std::optional<double> intakePortPlateauOverride;
// --ambient-kpa, --ambient-c: the ambient (dry air) pressure and temperature
// the engine breathes, instead of its file's (default 101.325 kPa, 22 C).
// Makers rate at 99 kPa dry and 25 C (SAE J1349, ISO 1585), ~3 % thinner air.
std::optional<double> ambientPressureOverrideKpa;
std::optional<double> ambientTemperatureOverrideC;
void applyAmbientOverride(enginelab::EngineConfig& config) {
    if (ambientPressureOverrideKpa) config.ambientPressureKpa = *ambientPressureOverrideKpa;
    if (ambientTemperatureOverrideC) config.ambientTemperatureC = *ambientTemperatureOverrideC;
}
// --energy-balance file.csv: where the fuel's energy went at each point (the
// cylinders' ledger in EngineState, differenced over the sample window), one
// row a point in that file. The main CSV is not touched.
std::ofstream energyBalanceOutput;
// Part-load modes, one at a time, for comparison with measured BSFC maps:
// --throttle t holds the pedal at t (0-1) instead of 1; --map-kpa p moves the
// pedal, an integral controller on the manifold's pressure, to hold p; --idle
// measures one free idle (no absorber, pedal shut, the ECU's idle control).
std::optional<double> fixedThrottle;
std::optional<double> targetManifoldPressureKpa;
bool idleMode = false;
// --lambda l: the ECU's target AFR table set to l x stoichiometric in every
// cell (its spark map unchanged), so the mixture is the one factor moved.
std::optional<double> fixedLambda;
// --map-kpa: the pedal its integral controller moves, carried from point to
// point as the sweep's warm start is; each engine starts a third open.
double heldThrottle = 0.35;
constexpr std::array<std::string_view, 51> energyColumnNames {
    "engine", "mode", "target_rpm", "actual_rpm", "throttle", "map_kpa", "lambda",
    "compression_ratio", "power_kw", "bsfc_g_kwh", "fuel_kw", "completeness",
    "flame_efficiency", "eta_gross_metered", "eta_gross_burnt", "eta_net_metered",
    "eta_brake", "fuel_air_ceiling", "fuel_air_ceiling_burnt", "share_brake", "share_friction", "share_pumping",
    "share_wall", "share_wall_sealed", "share_exhaust", "share_unburnt", "share_sum",
    "exhaust_fuel_share", "diluent_at_spark", "advance_deg",
    "spark_to_ignition_deg", "spark_to_ca10_deg", "ca10_to_ca90_deg", "ca50_atdc_deg",
    // Shares of the fuel's power, gas networks included. `_gap` is what a
    // box gained that its named flows do not explain.
    "exh_from_cylinders", "exh_to_outlets", "exh_turbine", "exh_wall_to_air", "exh_reaction", "exh_stored", "exh_gap",
    "int_to_cylinders", "int_from_plenum", "int_wall_to_air", "int_stored", "int_gap",
    "tract_gap", "cyl_stored", "cyl_gap", "leak_injected", "network_gap",
};
constexpr std::array<std::string_view, 40> dynoColumnNames {
    "engine", "cylinders", "target_rpm", "actual_rpm", "torque_nm",
    "power_kw", "power_ps", "ve", "lambda", "imep_bar", "peak_cyl_bar",
    "egt_c", "map_kpa", "air_mg", "fuel_g_s", "pmep_bar",
    "gross_imep_bar", "exh_kpa", "delivered_ve",
    "exhaust_stroke_mep_bar", "intake_stroke_mep_bar",
    "rpm_min", "rpm_max", "rpm_stddev", "rpm_drift",
    "held_rpm_min", "held_rpm_max", "held_rpm_stddev", "held_rpm_drift",
    "brake_nm_mean", "brake_nm_min", "brake_nm_max",
    "knock_mean", "knock_peak", "heavy_knock_share", "advance_deg",
    "end_gas_k", "boost_ratio", "turbo_speed_ratio", "turbo_speed_ratio_max",
};

struct Sample final {
    double actualRpm {};
    double torqueNm {};
    double powerKw {};
    double ve {};
    /** Heywood's delivery definition, beside the trapping one above. */
    double deliveredVe {};
    double lambda {};
    double imepBar {};
    double pmepBar {};
    /** The exhaust-stroke half of pmep; the intake half is pmep minus this. */
    double exhaustStrokeMepBar {};
    double grossImepBar {};
    double peakCylBar {};
    double egtC {};
    double mapKpa {};
    double exhaustKpa {};
    /** Compressor pressure ratio, window mean. */
    double boostPressureRatio {};
    double airMgPerCycle {};
    double fuelGramsPerSecond {};
    double minimumRpm {};
    double maximumRpm {};
    double rpmStandardDeviation {};
    /** Second-half mean minus first-half mean over the sample window. */
    double rpmDrift {};
    double minimumHeldRpm {};
    double maximumHeldRpm {};
    double heldRpmStandardDeviation {};
    /** Filtered second-half mean minus first-half mean. */
    double heldRpmDrift {};
    double meanBrakeTorqueNm {};
    double minimumBrakeTorqueNm {};
    double maximumBrakeTorqueNm {};
    /** `knockLevel`, the intensity the ECU retards on: window mean and peak,
     * and the share of frames above the 0.45 the diagnostics call severe. */
    double meanKnock {};
    double peakKnock {};
    double heavyKnockShare {};
    /** The spark the ECU commanded, knock retard included; window mean. */
    double advanceDegrees {};
    /** The end gas's peak temperature per cycle, over cylinders and window. */
    double endGasPeakTemperatureK {};
    /** The turbocharger shaft's speed over its design speed: window mean and
     *  peak (0 without a turbocharger). */
    double turboSpeedRatio {};
    double peakTurboSpeedRatio {};
    /** Seconds the ECU's overboost cut held, settling included. */
    double overboostCutSeconds {};
};

/** The cylinders' energy ledger over one sample window (--energy-balance). */
struct EnergyWindow final {
    double seconds {};
    double fuelGrams {};
    double heatReleaseJoules {};
    double wallHeatJoules {};
    double sealedWallHeatJoules {};
    double indicatedWorkJoules {};
    double pumpingWorkJoules {};
    /** From the completed brake cycles: torque x angle, per second. */
    double brakePowerW {};
    double torqueIndicatedPowerW {};
    /** Frame means. */
    double flameEfficiency {};
    double diluentAtSpark {};
    double exhaustFuelMgPerSecond {};
    double throttle {};
    /** The flame's angles from the commanded spark, last completed cycle,
     *  over the cylinders and frames that had one (Heywood 9.2.3: spark to
     *  10 % is the flame-development angle, 10 to 90 % the rapid burn). */
    double sparkToIgnitionDeg {};
    double sparkToBurn10Deg {};
    double sparkToBurn50Deg {};
    double burn10To90Deg {};
    double burnAngleSamples {};
    /** The gas networks and the cylinders' gas over the window. */
    enginelab::EngineSimulator::EnergyAudit audit {};
};

/** --energy-leak s: the share of the exhaust's outflow left out of the books,
 *  to see that the ledger finds it. */
double energyLeakShare = 0.0;

void captureAudit(EnergyWindow& window, const enginelab::EngineSimulator::EnergyAudit& audit, double sign) noexcept {
    window.audit.exhaust.add(audit.exhaust, sign);
    window.audit.intake.add(audit.intake, sign);
    window.audit.inletTract.add(audit.inletTract, sign);
    window.audit.cylinderGasJ += sign * audit.cylinderGasJ;
}

/** Forward crank angle from `from` to `to` within one cycle; NaN if either
 *  phase is missing (-1). */
[[nodiscard]] double forwardCycleDegrees(double from, double to, double cycleDegrees) noexcept {
    if (from < 0.0 || to < 0.0) return std::numeric_limits<double>::quiet_NaN();
    return std::fmod(to - from + 2.0 * cycleDegrees, cycleDegrees);
}

void captureLedger(EnergyWindow& window, const enginelab::EngineState& state, double sign) noexcept {
    window.seconds += sign * state.simulationTimeSeconds;
    window.fuelGrams += sign * state.fuelConsumedGrams;
    window.heatReleaseJoules += sign * state.cylinderHeatReleaseJoules;
    window.wallHeatJoules += sign * state.cylinderWallHeatJoules;
    window.sealedWallHeatJoules += sign * state.cylinderSealedWallHeatJoules;
    window.indicatedWorkJoules += sign * state.cylinderIndicatedWorkJoules;
    window.pumpingWorkJoules += sign * state.cylinderPumpingWorkJoules;
}

EnergyWindow lastEnergyWindow;

[[nodiscard]] std::array<double, dynoColumnNames.size() - 1U> numericColumns(
    const Sample& sample, std::size_t cylinderCount, double targetRpm) noexcept {
    const auto powerPs = sample.powerKw / 0.735499;
    return {
        static_cast<double>(cylinderCount), targetRpm, sample.actualRpm,
        sample.torqueNm, sample.powerKw, powerPs, sample.ve, sample.lambda,
        sample.imepBar, sample.peakCylBar, sample.egtC, sample.mapKpa,
        sample.airMgPerCycle, sample.fuelGramsPerSecond, sample.pmepBar,
        sample.grossImepBar, sample.exhaustKpa, sample.deliveredVe,
        sample.exhaustStrokeMepBar,
        sample.pmepBar - sample.exhaustStrokeMepBar,
        sample.minimumRpm, sample.maximumRpm,
        sample.rpmStandardDeviation, sample.rpmDrift,
        sample.minimumHeldRpm, sample.maximumHeldRpm,
        sample.heldRpmStandardDeviation, sample.heldRpmDrift,
        sample.meanBrakeTorqueNm, sample.minimumBrakeTorqueNm,
        sample.maximumBrakeTorqueNm,
        sample.meanKnock, sample.peakKnock, sample.heavyKnockShare,
        sample.advanceDegrees, sample.endGasPeakTemperatureK,
        sample.boostPressureRatio, sample.turboSpeedRatio, sample.peakTurboSpeedRatio,
    };
}

void writeHeader(std::ostream& output) {
    for (std::size_t index = 0; index < dynoColumnNames.size(); ++index) {
        if (index != 0U) output << ',';
        output << dynoColumnNames[index];
    }
    output << '\n';
}

void writeRow(std::ostream& output, const enginelab::EngineConfig& config,
              double targetRpm, const Sample& sample) {
    const auto values = numericColumns(sample, config.cylinders.size(), targetRpm);
    static_assert(dynoColumnNames.size() == std::tuple_size_v<decltype(values)> + 1U);
    output << std::quoted(config.name);
    for (const auto value : values) output << ',' << value;
    output << '\n' << std::flush;
}

bool containsCaseInsensitive(const std::string& text, const std::string& filter) {
    const auto lower = [](unsigned char value) { return static_cast<char>(std::tolower(value)); };
    std::string a(text.size(), '\0');
    std::string b(filter.size(), '\0');
    std::transform(text.begin(), text.end(), a.begin(), lower);
    std::transform(filter.begin(), filter.end(), b.begin(), lower);
    return a.find(b) != std::string::npos;
}

enum class ReferenceMetric {
    torqueNm,
    powerKw,
};

struct ReferencePoint final {
    std::string engineFilter;
    ReferenceMetric metric { ReferenceMetric::torqueNm };
    double targetRpm {};
    double expected {};
    double relativeTolerance {};
    std::string source;
    bool matched {};
};

std::vector<ReferencePoint> readReferencePoints(
    const std::filesystem::path& path, bool& valid) {
    std::ifstream input(path);
    valid = input.good();
    std::vector<ReferencePoint> result;
    std::string line;
    if (!std::getline(input, line)) return result;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::array<std::string, 6> fields;
        std::istringstream row(line);
        for (auto& field : fields)
            if (!std::getline(row, field, ',')) {
                valid = false;
                break;
            }
        if (!valid) break;
        ReferencePoint point;
        point.engineFilter = fields[0];
        if (fields[1] == "torque_nm") point.metric = ReferenceMetric::torqueNm;
        else if (fields[1] == "power_kw") point.metric = ReferenceMetric::powerKw;
        else {
            valid = false;
            break;
        }
        try {
            point.targetRpm = std::stod(fields[2]);
            point.expected = std::stod(fields[3]);
            point.relativeTolerance = std::stod(fields[4]);
        } catch (const std::exception&) {
            valid = false;
            break;
        }
        point.source = fields[5];
        if (point.engineFilter.empty() || !(point.targetRpm > 0.0)
            || !(point.expected > 0.0) || !(point.relativeTolerance > 0.0)
            || point.relativeTolerance > 0.25 || point.source.empty()) {
            valid = false;
            break;
        }
        result.push_back(std::move(point));
    }
    return result;
}

// Hold `targetRpm` under a wide-open-throttle absorber and average the steady
// state. Identical controller to PhysicsPerfHarness::measurePoint.
Sample holdPoint(enginelab::EngineSimulator& simulator,
                 const enginelab::EngineConfig& config,
                 double targetRpm, double settleSeconds,
                 double sampleSeconds) {
    const double dt = frameSeconds;
    const auto settleSteps = static_cast<int>(settleSeconds / dt);
    const auto sampleSteps = static_cast<int>(sampleSeconds / dt);
    enginelab::DynoAbsorberController absorber(config);
    absorber.reset(
        simulator.state().rpm, simulator.state().torqueNm);
    auto n = 0.0;
    Sample acc {};
    auto peak = 0.0;
    auto veAcc = 0.0, lambdaAcc = 0.0, imepAcc = 0.0, egtAcc = 0.0, mapAcc = 0.0;
    auto boostAcc = 0.0, turboSpeedAcc = 0.0, peakTurboSpeed = 0.0;
    auto airAcc = 0.0, fuelAcc = 0.0, rpmAcc = 0.0;
    auto brakeWorkJoules = 0.0;
    auto brakeCrankRadians = 0.0;
    auto brakeCycleDurationSeconds = 0.0;
    std::size_t brakeCycleCount = 0;
    std::size_t droppedBrakeCycleCount = 0;
    auto pmepAcc = 0.0, grossImepAcc = 0.0, exhaustAcc = 0.0, deliveredVeAcc = 0.0;
    auto exhStrokeMepAcc = 0.0;
    auto rpmSquareAcc = 0.0;
    auto minimumRpm = std::numeric_limits<double>::infinity();
    auto maximumRpm = 0.0;
    auto brakeTorqueAcc = 0.0;
    auto minimumBrakeTorque = std::numeric_limits<double>::infinity();
    auto maximumBrakeTorque = 0.0;
    auto firstHalfRpmAcc = 0.0;
    auto secondHalfRpmAcc = 0.0;
    auto heldRpmAcc = 0.0;
    auto heldRpmSquareAcc = 0.0;
    auto minimumHeldRpm = std::numeric_limits<double>::infinity();
    auto maximumHeldRpm = 0.0;
    auto firstHalfHeldRpmAcc = 0.0;
    auto secondHalfHeldRpmAcc = 0.0;
    auto firstHalfCount = 0.0;
    auto secondHalfCount = 0.0;
    auto knockAcc = 0.0, peakKnock = 0.0, heavyKnockAcc = 0.0, advanceAcc = 0.0;
    auto endGasAcc = 0.0;
    auto sampleStartTimeSeconds = std::numeric_limits<double>::infinity();
    std::vector<double> pipeTemperatureSumK;
    std::vector<std::uint32_t> pipeComponentIds;
    auto pipeTemperatureFrames = 0.0;
    auto scavengingSeAcc = 0.0;
    auto scavengingTeAcc = 0.0;
    auto scavengingTeFrames = 0.0;
    // A sequential pair: its stage, cut-off valve and shaft speeds over the
    // window, and the switches it made in it (stderr only).
    const auto sequentialPair = enginelab::sequentialTurbochargers(config.forcedInduction);
    auto sequentialStageAcc = 0.0, sequentialValveAcc = 0.0, sequentialChargeAcc = 0.0;
    auto sequentialShaftAcc = std::array<double, 2> {};
    auto sequentialSwitchesAtStart = -1.0;
    // A four-stroke's carburettor meters nothing at full throttle and
    // cranking speed: the venturi's depression is under the jet's lift and the
    // manifold sits at ambient, so it is started shut, as one is in the world.
    // A two-stroke's crankcase draws its pilot even at full throttle.
    const auto startsShut = config.cycle == enginelab::EngineCycle::fourStroke
        && (config.intakePaths.empty() ? config.intake : config.intakePaths.front().geometry).carburettor.enabled;
    const auto energyBalance = energyBalanceOutput.is_open();
    EnergyWindow energy;
    auto brakeDurationForEnergy = 0.0;
    auto torqueIndicatedWorkJoules = 0.0;
    for (int step = 0; step < settleSteps + sampleSteps; ++step) {
        const auto absorberOutput = absorber.advance(
            dt, targetRpm, simulator.state());
        enginelab::EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = simulator.state().rpm < enginelab::dynoStarterCutoutRpm(config);
        auto pedal = 1.0;
        if (idleMode) pedal = 0.0;
        else if (fixedThrottle) pedal = *fixedThrottle;
        else if (targetManifoldPressureKpa) {
            // 1.5 /s of pedal per unit of relative pressure error: slow beside
            // the manifold's filling, so it settles without hunting.
            const auto error = (*targetManifoldPressureKpa - simulator.state().manifoldPressureKpa)
                / *targetManifoldPressureKpa;
            heldThrottle = std::clamp(heldThrottle + 1.5 * error * dt, 0.0, 1.0);
            pedal = heldThrottle;
        }
        controls.throttle = startsShut && controls.starterEngaged ? 0.0 : pedal;
        controls.dynamometerTorqueNm = idleMode ? 0.0 :
            absorberOutput.brakeTorqueNm;
        if (step == settleSteps) {
            sampleStartTimeSeconds = simulator.state().simulationTimeSeconds;
            if (energyBalance) {
                captureLedger(energy, simulator.state(), -1.0);
                captureAudit(energy, simulator.energyAudit(), -1.0);
            }
        }
        const auto frame = simulator.step(dt, controls);
        if (energyBalance && step >= settleSteps) {
            auto efficiency = 0.0, diluent = 0.0;
            for (std::size_t c = 0; c < frame.state.cylinderStateCount; ++c) {
                efficiency += frame.state.cylinderStates[c].combustionEfficiency;
                diluent += frame.state.cylinderStates[c].diluentFractionAtSpark;
            }
            const auto count = std::max<double>(1.0, static_cast<double>(frame.state.cylinderStateCount));
            energy.flameEfficiency += efficiency / count;
            energy.diluentAtSpark += diluent / count;
            const auto cycleDegrees = config.cycle == enginelab::EngineCycle::twoStroke ? 360.0
                : config.cycle == enginelab::EngineCycle::rotary ? 1'080.0 : 720.0;
            for (std::size_t c = 0; c < frame.state.cylinderStateCount; ++c) {
                const auto& cylinder = frame.state.cylinderStates[c];
                const auto spark = cylinder.commandedSparkPhaseLastCycle;
                const auto toIgnition = forwardCycleDegrees(spark, cylinder.completedIgnitionPhaseLastCycle, cycleDegrees);
                const auto to10 = forwardCycleDegrees(spark, cylinder.burn10PhaseLastCycle, cycleDegrees);
                const auto to50 = forwardCycleDegrees(spark, cylinder.burn50PhaseLastCycle, cycleDegrees);
                const auto to90 = forwardCycleDegrees(spark, cylinder.burn90PhaseLastCycle, cycleDegrees);
                if (!std::isfinite(toIgnition) || !std::isfinite(to10) || !std::isfinite(to50)
                        || !std::isfinite(to90) || !(toIgnition <= to10 && to10 <= to50 && to50 <= to90))
                    continue;
                energy.sparkToIgnitionDeg += toIgnition;
                energy.sparkToBurn10Deg += to10;
                energy.sparkToBurn50Deg += to50;
                energy.burn10To90Deg += to90 - to10;
                energy.burnAngleSamples += 1.0;
            }
            energy.exhaustFuelMgPerSecond += frame.state.exhaustFuelInMgPerSecond;
            energy.throttle += frame.state.throttle;
            for (std::size_t cycleIndex = 0; cycleIndex < frame.completedBrakeCycleSampleCount; ++cycleIndex) {
                const auto& cycle = frame.completedBrakeCycleSamples[cycleIndex];
                if (!cycle.numericallyValid || cycle.startTimeSeconds + 1.0e-12 < sampleStartTimeSeconds)
                    continue;
                torqueIndicatedWorkJoules += cycle.indicatedWorkJoules;
                brakeDurationForEnergy += cycle.durationSeconds;
            }
        }
        if (enginelab::hasActiveLimit(frame.state.activeLimits, enginelab::ActiveLimit::overboostCut))
            acc.overboostCutSeconds += dt;
        if (step >= settleSteps) {
            const auto sampleIndex = step - settleSteps;
            n += 1.0;
            rpmAcc += frame.state.rpm;
            rpmSquareAcc += frame.state.rpm * frame.state.rpm;
            minimumRpm = std::min(minimumRpm, frame.state.rpm);
            maximumRpm = std::max(maximumRpm, frame.state.rpm);
            heldRpmAcc += absorberOutput.filteredRpm;
            heldRpmSquareAcc += absorberOutput.filteredRpm
                * absorberOutput.filteredRpm;
            minimumHeldRpm = std::min(
                minimumHeldRpm, absorberOutput.filteredRpm);
            maximumHeldRpm = std::max(
                maximumHeldRpm, absorberOutput.filteredRpm);
            brakeTorqueAcc += controls.dynamometerTorqueNm;
            minimumBrakeTorque = std::min(
                minimumBrakeTorque, controls.dynamometerTorqueNm);
            maximumBrakeTorque = std::max(
                maximumBrakeTorque, controls.dynamometerTorqueNm);
            if (sampleIndex < sampleSteps / 2) {
                firstHalfRpmAcc += frame.state.rpm;
                firstHalfHeldRpmAcc += absorberOutput.filteredRpm;
                firstHalfCount += 1.0;
            } else {
                secondHalfRpmAcc += frame.state.rpm;
                secondHalfHeldRpmAcc += absorberOutput.filteredRpm;
                secondHalfCount += 1.0;
            }
            droppedBrakeCycleCount +=
                frame.droppedCompletedBrakeCycleSampleCount;
            for (std::size_t cycleIndex = 0;
                 cycleIndex < frame.completedBrakeCycleSampleCount;
                 ++cycleIndex) {
                const auto& cycle =
                    frame.completedBrakeCycleSamples[cycleIndex];
                // A cycle which began in the settling interval is not a full
                // member of the acquisition window, even if it ends in its
                // first frame. The unfinished final cycle is naturally absent.
                if (!cycle.numericallyValid
                    || cycle.startTimeSeconds + 1.0e-12
                        < sampleStartTimeSeconds)
                    continue;
                brakeWorkJoules += cycle.brakeWorkJoules;
                brakeCrankRadians += cycle.integratedCrankRadians;
                brakeCycleDurationSeconds += cycle.durationSeconds;
                ++brakeCycleCount;
            }
            veAcc += frame.state.volumetricEfficiency;
            deliveredVeAcc += frame.state.deliveredVolumetricEfficiency;
            lambdaAcc += frame.state.lambda;
            imepAcc += frame.state.indicatedMeanEffectivePressureBar;
            pmepAcc += frame.state.pumpingMeanEffectivePressureBar;
            exhStrokeMepAcc += frame.state.exhaustStrokeMeanEffectivePressureBar;
            grossImepAcc += frame.state.grossIndicatedMeanEffectivePressureBar;
            egtAcc += frame.state.exhaustTemperatureC;
            mapAcc += frame.state.manifoldPressureKpa;
            boostAcc += frame.state.boostPressureRatio;
            turboSpeedAcc += frame.state.forcedInductionShaftSpeedRatio;
            peakTurboSpeed = std::max(peakTurboSpeed, frame.state.forcedInductionShaftSpeedRatio);
            exhaustAcc += frame.state.exhaustPressureKpa;
            airAcc += frame.state.airMassMgPerCycle;
            fuelAcc += frame.state.fuelFlowGramsPerSecond;
            knockAcc += frame.state.knockLevel;
            peakKnock = std::max(peakKnock, frame.state.knockLevel);
            if (frame.state.knockLevel > 0.45) heavyKnockAcc += 1.0;
            advanceAcc += frame.state.ignitionAdvanceDegrees;
            auto endGasPeak = 0.0;
            for (std::size_t c = 0; c < frame.state.cylinderStateCount; ++c)
                endGasPeak += frame.state.cylinderStates[c].endGasPeakTemperatureK;
            endGasAcc += endGasPeak / std::max<double>(1.0,
                static_cast<double>(frame.state.cylinderStateCount));
            // The simulator's per-sub-step cycle peak: a per-frame sample of
            // the chamber pressure misses the firing peak.
            peak = std::max(peak, frame.state.peakCylinderPressureBar);
            if (sequentialPair) {
                if (sequentialSwitchesAtStart < 0.0)
                    sequentialSwitchesAtStart = static_cast<double>(frame.state.sequentialSwitchCount);
                sequentialStageAcc += static_cast<double>(frame.state.sequentialStage);
                sequentialValveAcc += frame.state.sequentialExhaustValve;
                sequentialChargeAcc += frame.state.sequentialChargeValveOpen ? 1.0 : 0.0;
                sequentialShaftAcc[0] += frame.state.turbochargers[0].shaftSpeedRpm;
                sequentialShaftAcc[1] += frame.state.turbochargers[1].shaftSpeedRpm;
            }
            if (scavengingReport && frame.state.cylinderStateCount > 0) {
                auto se = 0.0;
                auto te = 0.0;
                auto teCount = 0.0;
                for (std::size_t c = 0; c < frame.state.cylinderStateCount; ++c) {
                    const auto& cylinder = frame.state.cylinderStates[c];
                    se += cylinder.trappedScavengingEfficiency;
                    if (cylinder.deliveredFreshAirMassMgPerCycle > 0.0) {
                        te += cylinder.trappedFreshAirMassMg / cylinder.deliveredFreshAirMassMgPerCycle;
                        teCount += 1.0;
                    }
                }
                scavengingSeAcc += se / static_cast<double>(frame.state.cylinderStateCount);
                if (teCount > 0.0) {
                    scavengingTeAcc += te / teCount;
                    scavengingTeFrames += 1.0;
                }
            }
            if (pipeTemperatureReport) {
                simulator.captureGasFieldNow();
                std::size_t index = 0;
                for (const auto& element : simulator.gasField().elements) {
                    if (element.kind != enginelab::GasFieldElementKind::exhaustDuct
                        || element.pathIndex != 0 || element.sampleCount == 0)
                        continue;
                    auto sum = 0.0;
                    for (std::size_t s = 0; s < element.sampleCount; ++s) sum += element.gasTemperatureK[s];
                    if (index == pipeTemperatureSumK.size()) {
                        pipeTemperatureSumK.push_back(0.0);
                        pipeComponentIds.push_back(element.componentId);
                    }
                    pipeTemperatureSumK[index++] += sum / element.sampleCount;
                }
                pipeTemperatureFrames += 1.0;
            }
        }
    }
    if (sequentialPair && n > 0.0)
        std::cerr << "sequential " << targetRpm << " stage=" << sequentialStageAcc / n
                  << " exhaust_valve=" << sequentialValveAcc / n << " charge_valve=" << sequentialChargeAcc / n
                  << " shaft1_rpm=" << sequentialShaftAcc[0] / n << " shaft2_rpm=" << sequentialShaftAcc[1] / n
                  << " switches=" << static_cast<double>(simulator.state().sequentialSwitchCount)
                      - std::max(0.0, sequentialSwitchesAtStart)
                  << " boost=" << boostAcc / n << '\n';
    if (scavengingReport && n > 0.0)
        std::cerr << "scavenging " << targetRpm << " se=" << scavengingSeAcc / n
                  << " te=" << (scavengingTeFrames > 0.0 ? scavengingTeAcc / scavengingTeFrames : 0.0)
                  << " dr=" << deliveredVeAcc / n << '\n';
    if (pipeTemperatureReport && pipeTemperatureFrames > 0.0) {
        std::cerr << "pipe_temperature_c " << targetRpm;
        for (std::size_t index = 0; index < pipeTemperatureSumK.size(); ++index)
            std::cerr << ' ' << pipeComponentIds[index] << ':'
                      << std::lround(pipeTemperatureSumK[index] / pipeTemperatureFrames - 273.15);
        std::cerr << '\n';
    }
    const auto d = std::max(1.0, n);
    const auto validBrakeCycles = droppedBrakeCycleCount == 0
        && brakeCycleCount > 0
        && brakeCrankRadians > 0.0
        && brakeCycleDurationSeconds > 0.0;
    if (validBrakeCycles) {
        acc.actualRpm = brakeCrankRadians / brakeCycleDurationSeconds
            * 60.0 / (2.0 * std::numbers::pi);
        acc.torqueNm = brakeWorkJoules / brakeCrankRadians;
        acc.powerKw = brakeWorkJoules
            / brakeCycleDurationSeconds / 1'000.0;
    } else {
        acc.actualRpm = rpmAcc / d;
        acc.torqueNm = std::numeric_limits<double>::quiet_NaN();
        acc.powerKw = std::numeric_limits<double>::quiet_NaN();
    }
    acc.ve = veAcc / d;
    acc.deliveredVe = deliveredVeAcc / d;
    acc.lambda = lambdaAcc / d;
    acc.imepBar = imepAcc / d;
    acc.pmepBar = pmepAcc / d;
    acc.exhaustStrokeMepBar = exhStrokeMepAcc / d;
    acc.grossImepBar = grossImepAcc / d;
    acc.peakCylBar = peak;
    acc.egtC = egtAcc / d;
    acc.mapKpa = mapAcc / d;
    acc.boostPressureRatio = boostAcc / d;
    acc.turboSpeedRatio = turboSpeedAcc / d;
    acc.peakTurboSpeedRatio = peakTurboSpeed;
    acc.exhaustKpa = exhaustAcc / d;
    acc.airMgPerCycle = airAcc / d;
    acc.fuelGramsPerSecond = fuelAcc / d;
    acc.minimumRpm = std::isfinite(minimumRpm)
        ? minimumRpm : acc.actualRpm;
    acc.maximumRpm = maximumRpm;
    const auto meanFrameRpm = rpmAcc / d;
    acc.rpmStandardDeviation = std::sqrt(std::max(
        0.0, rpmSquareAcc / d - meanFrameRpm * meanFrameRpm));
    acc.rpmDrift = secondHalfRpmAcc / std::max(1.0, secondHalfCount)
        - firstHalfRpmAcc / std::max(1.0, firstHalfCount);
    const auto meanHeldRpm = heldRpmAcc / d;
    acc.minimumHeldRpm = std::isfinite(minimumHeldRpm)
        ? minimumHeldRpm : meanHeldRpm;
    acc.maximumHeldRpm = maximumHeldRpm;
    acc.heldRpmStandardDeviation = std::sqrt(std::max(
        0.0, heldRpmSquareAcc / d - meanHeldRpm * meanHeldRpm));
    acc.heldRpmDrift =
        secondHalfHeldRpmAcc / std::max(1.0, secondHalfCount)
        - firstHalfHeldRpmAcc / std::max(1.0, firstHalfCount);
    acc.meanBrakeTorqueNm = brakeTorqueAcc / d;
    acc.minimumBrakeTorqueNm = std::isfinite(minimumBrakeTorque)
        ? minimumBrakeTorque : acc.meanBrakeTorqueNm;
    acc.maximumBrakeTorqueNm = maximumBrakeTorque;
    acc.meanKnock = knockAcc / d;
    acc.peakKnock = peakKnock;
    acc.heavyKnockShare = heavyKnockAcc / d;
    acc.advanceDegrees = advanceAcc / d;
    acc.endGasPeakTemperatureK = endGasAcc / d;
    if (energyBalance) {
        captureLedger(energy, simulator.state(), 1.0);
        captureAudit(energy, simulator.energyAudit(), 1.0);
        energy.flameEfficiency /= d;
        energy.diluentAtSpark /= d;
        const auto burnSamples = energy.burnAngleSamples > 0.0
            ? energy.burnAngleSamples : std::numeric_limits<double>::quiet_NaN();
        energy.sparkToIgnitionDeg /= burnSamples;
        energy.sparkToBurn10Deg /= burnSamples;
        energy.sparkToBurn50Deg /= burnSamples;
        energy.burn10To90Deg /= burnSamples;
        energy.exhaustFuelMgPerSecond /= d;
        energy.throttle /= d;
        energy.brakePowerW = brakeDurationForEnergy > 0.0 ? brakeWorkJoules / brakeDurationForEnergy : 0.0;
        energy.torqueIndicatedPowerW = brakeDurationForEnergy > 0.0
            ? torqueIndicatedWorkJoules / brakeDurationForEnergy : 0.0;
        lastEnergyWindow = energy;
    }
    return acc;
}

// The fuel-air cycle (Heywood, Internal Combustion Engine Fundamentals, 5.5):
// frozen isentropic compression, constant-volume combustion to equilibrium,
// isentropic expansion in equilibrium; isooctane vapour, no residual, no heat
// loss. tools/fuel_air_cycle.py --t1 350 --p1 1 (Cantera 3.2.0, nasa_gas.yaml:
// NASA Glenn coefficients) computed both tables: the cycle's indicated
// efficiency on the fuel supplied, and the share of the fuel's heating value
// (44.65 MJ/kg, the same data) its products still hold as CO and H2 after
// expansion. Rows compression ratio 8-14, columns lambda.
constexpr std::array<double, 7> fuelAirRatios { 8.0, 9.0, 10.0, 11.0, 12.0, 13.0, 14.0 };
constexpr std::array<double, 9> fuelAirLambdas { 0.80, 0.85, 0.90, 0.95, 1.00, 1.05, 1.10, 1.20, 1.30 };
constexpr std::array<std::array<double, 9>, 7> fuelAirEfficiency {{
    { 0.3392, 0.3634, 0.3867, 0.4082, 0.4250, 0.4327, 0.4381, 0.4464, 0.4530 },
    { 0.3534, 0.3787, 0.4031, 0.4258, 0.4437, 0.4514, 0.4568, 0.4651, 0.4718 },
    { 0.3657, 0.3920, 0.4173, 0.4410, 0.4599, 0.4677, 0.4730, 0.4814, 0.4880 },
    { 0.3765, 0.4036, 0.4299, 0.4544, 0.4742, 0.4820, 0.4873, 0.4956, 0.5023 },
    { 0.3862, 0.4141, 0.4410, 0.4664, 0.4870, 0.4947, 0.5000, 0.5084, 0.5151 },
    { 0.3949, 0.4234, 0.4511, 0.4771, 0.4984, 0.5061, 0.5114, 0.5198, 0.5265 },
    { 0.4028, 0.4319, 0.4602, 0.4869, 0.5088, 0.5165, 0.5218, 0.5301, 0.5368 },
}};
constexpr std::array<std::array<double, 9>, 7> fuelAirChemicalEnergyLeft {{
    { 0.2647, 0.1994, 0.1336, 0.0672, 0.0065, 0.0011, 0.0004, 0.0001, 0.0000 },
    { 0.2644, 0.1992, 0.1334, 0.0670, 0.0051, 0.0007, 0.0003, 0.0001, 0.0000 },
    { 0.2641, 0.1990, 0.1333, 0.0669, 0.0041, 0.0005, 0.0002, 0.0000, 0.0000 },
    { 0.2638, 0.1988, 0.1331, 0.0669, 0.0033, 0.0004, 0.0001, 0.0000, 0.0000 },
    { 0.2635, 0.1986, 0.1330, 0.0668, 0.0027, 0.0003, 0.0001, 0.0000, 0.0000 },
    { 0.2633, 0.1984, 0.1329, 0.0667, 0.0023, 0.0002, 0.0001, 0.0000, 0.0000 },
    { 0.2630, 0.1982, 0.1327, 0.0667, 0.0019, 0.0001, 0.0001, 0.0000, 0.0000 },
}};

// Bilinear in compression ratio and lambda; NaN outside the tables (no
// extrapolation: a two-stroke's trapped ratio or a diesel's falls out).
template <std::size_t Rows, std::size_t Columns>
[[nodiscard]] double fuelAirLookup(const std::array<std::array<double, Columns>, Rows>& table,
                                   double compressionRatio, double lambda) noexcept {
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    if (!(compressionRatio >= fuelAirRatios.front() && compressionRatio <= fuelAirRatios.back())
        || !(lambda >= fuelAirLambdas.front() && lambda <= fuelAirLambdas.back()))
        return nan;
    auto bracket = [](const auto& axis, double value) {
        std::size_t index = 0;
        while (index + 2 < axis.size() && value > axis[index + 1]) ++index;
        return std::pair { index, (value - axis[index]) / (axis[index + 1] - axis[index]) };
    };
    const auto [row, rowWeight] = bracket(fuelAirRatios, compressionRatio);
    const auto [column, columnWeight] = bracket(fuelAirLambdas, lambda);
    const auto low = table[row][column] + (table[row][column + 1] - table[row][column]) * columnWeight;
    const auto high = table[row + 1][column]
        + (table[row + 1][column + 1] - table[row + 1][column]) * columnWeight;
    return low + (high - low) * rowWeight;
}

[[nodiscard]] double fuelAirCycleCeiling(double compressionRatio, double lambda) noexcept {
    return fuelAirLookup(fuelAirEfficiency, compressionRatio, lambda);
}

// The same ceiling on the fuel the cycle could burn: over 1 - the chemical
// energy its products keep, so it reads against eta_gross_burnt.
[[nodiscard]] double fuelAirCycleCeilingBurnt(double compressionRatio, double lambda) noexcept {
    return fuelAirCycleCeiling(compressionRatio, lambda)
        / (1.0 - fuelAirLookup(fuelAirChemicalEnergyLeft, compressionRatio, lambda));
}

void writeEnergyRow(std::ostream& output, const enginelab::EngineConfig& config,
                    std::string_view mode, double targetRpm, const Sample& sample,
                    const EnergyWindow& window) {
    const auto lhvJPerKg = config.fuelProperties.lowerHeatingValueMjPerKg * 1.0e6;
    const auto seconds = std::max(1.0e-12, window.seconds);
    const auto fuelPowerW = window.fuelGrams * 1.0e-3 * lhvJPerKg / seconds;
    const auto perFuel = [fuelPowerW](double watts) {
        return fuelPowerW > 0.0 ? watts / fuelPowerW : std::numeric_limits<double>::quiet_NaN();
    };
    const auto heatReleaseW = window.heatReleaseJoules / seconds;
    const auto indicatedW = window.indicatedWorkJoules / seconds;
    const auto pumpingW = window.pumpingWorkJoules / seconds;
    const auto grossW = indicatedW - pumpingW;
    const auto wallW = window.wallHeatJoules / seconds;
    const auto completeness = perFuel(heatReleaseW);
    const auto shareBrake = perFuel(window.brakePowerW);
    const auto shareFriction = perFuel(window.torqueIndicatedPowerW - window.brakePowerW);
    const auto sharePumping = perFuel(-pumpingW);
    const auto shareWall = perFuel(wallW);
    // What the closed cycle left in its gas: released heat less gross work
    // and wall heat. Leaves through the exhaust valve with the pumping work.
    const auto shareExhaust = perFuel(heatReleaseW - grossW - wallW);
    const auto shareUnburnt = 1.0 - completeness;
    double compressionRatio = 0.0;
    for (const auto& cylinder : config.cylinders) compressionRatio += cylinder.compressionRatio;
    compressionRatio /= std::max<double>(1.0, static_cast<double>(config.cylinders.size()));
    const auto powerKw = window.brakePowerW / 1'000.0;
    const auto& exhaust = window.audit.exhaust;
    const auto& intake = window.audit.intake;
    const auto share = [&](double joules) { return perFuel(joules / seconds); };
    const auto leakJ = energyLeakShare * exhaust.toOutletsJ;
    // The cylinders' own box: heat released, less the work and the wall's
    // heat, less what went out through the valves, against what they hold.
    const auto cylinderGapJ = window.audit.cylinderGasJ - (window.heatReleaseJoules
        - window.indicatedWorkJoules - window.wallHeatJoules
        - exhaust.fromCylindersJ - intake.fromCylindersJ);
    const auto exhaustGapJ = exhaust.unexplainedJ - leakJ;
    output << std::quoted(config.name) << ',' << mode << ',' << targetRpm << ',' << sample.actualRpm
           << ',' << window.throttle << ',' << sample.mapKpa << ',' << sample.lambda
           << ',' << compressionRatio << ',' << powerKw
           << ',' << (powerKw > 0.1 ? window.fuelGrams / seconds * 3'600.0 / powerKw
                                    : std::numeric_limits<double>::quiet_NaN())
           << ',' << fuelPowerW / 1'000.0 << ',' << completeness << ',' << window.flameEfficiency
           << ',' << perFuel(grossW) << ','
           << (heatReleaseW > 0.0 ? grossW / heatReleaseW : std::numeric_limits<double>::quiet_NaN())
           << ',' << perFuel(indicatedW) << ',' << shareBrake
           << ',' << fuelAirCycleCeiling(compressionRatio, sample.lambda)
           << ',' << fuelAirCycleCeilingBurnt(compressionRatio, sample.lambda)
           << ',' << shareBrake << ',' << shareFriction << ',' << sharePumping << ',' << shareWall
           << ',' << perFuel(window.sealedWallHeatJoules / seconds) << ',' << shareExhaust
           << ',' << shareUnburnt
           << ',' << shareBrake + shareFriction + sharePumping + shareWall + shareExhaust + shareUnburnt
           << ',' << perFuel(window.exhaustFuelMgPerSecond * 1.0e-6 * lhvJPerKg)
           << ',' << window.diluentAtSpark << ',' << sample.advanceDegrees
           << ',' << window.sparkToIgnitionDeg << ',' << window.sparkToBurn10Deg
           << ',' << window.burn10To90Deg << ',' << window.sparkToBurn50Deg - sample.advanceDegrees
           << ',' << share(exhaust.fromCylindersJ) << ',' << share(exhaust.toOutletsJ - leakJ)
           << ',' << share(exhaust.turbineWorkJ) << ',' << share(exhaust.wallToAmbientJ)
           << ',' << share(exhaust.reactionJ) << ',' << share(exhaust.storedChangeJ)
           << ',' << share(exhaustGapJ)
           << ',' << share(-intake.fromCylindersJ) << ',' << share(-intake.toOutletsJ)
           << ',' << share(intake.wallToAmbientJ) << ',' << share(intake.storedChangeJ)
           << ',' << share(intake.unexplainedJ) << ',' << share(window.audit.inletTract.unexplainedJ)
           << ',' << share(window.audit.cylinderGasJ) << ',' << share(cylinderGapJ) << ',' << share(leakJ)
           << ',' << share(exhaustGapJ + intake.unexplainedJ + window.audit.inletTract.unexplainedJ)
           << '\n' << std::flush;
}

struct SweepSummary final {
    /** The highest held compressor pressure ratio. */
    double highestBoostPressureRatio {};
    /** The highest turbocharger shaft speed over its design speed. */
    double highestTurboSpeedRatio {};
    /** Seconds the ECU's overboost cut held over the sweep. */
    double overboostCutSeconds {};
    /** The widest held brake torque swing, (max - min) / mean. */
    double widestBrakeSwing {};
};

SweepSummary sweepEngine(const enginelab::EngineConfig& baseConfig, double stepRpm,
                         bool useWellMixedExhaustJunctions,
                         double settleSeconds, double sampleSeconds,
                         double exhaustCellLengthM, double crankDegreesPerStep,
                         double couplingMicroseconds) {
    auto config = baseConfig;
    enginelab::normaliseEngineConfig(config);
    applyAmbientOverride(config);
    auto calibrations = std::make_shared<enginelab::calibration::CalibrationStore>();
    if (fixedLambda) {
        namespace calibration = enginelab::calibration;
        auto draft = savedCalibration ? *savedCalibration : calibration::makeDefaultEcuCalibration(config);
        const auto* found = draft.find(calibration::keys::targetAirFuelRatio);
        if (found == nullptr) {
            std::cerr << "--lambda: " << config.name << "'s ECU has no target AFR table\n";
            std::exit(EXIT_FAILURE);
        }
        auto entry = *found;
        const auto* table = std::get_if<calibration::CalibrationTable2D>(&entry);
        std::vector<std::size_t> cells(table != nullptr ? table->values.size() : 1);
        std::iota(cells.begin(), cells.end(), std::size_t { 0 });
        // The table is in petrol AFR (lambda x 14.7) whatever the fuel.
        (void)calibration::applyCellOperation(entry, cells,
            calibration::CellOperation::set, *fixedLambda * 14.7);
        draft.set(std::move(entry));
        (void)calibrations->publish(draft);
    } else if (savedCalibration) (void)calibrations->publish(*savedCalibration);
    heldThrottle = 0.35;
    enginelab::SimpleEcuModel ecu(calibrations);
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    enginelab::EngineSimulatorOptions simulatorOptions;
    simulatorOptions.evolveExhaustJunctionAxialMomentum =
        !useWellMixedExhaustJunctions;
    simulatorOptions.partitionExhaustNetwork = partitionExhaustNetworkOverride;
    simulatorOptions.exhaustMaximumHeadAreaFraction = exhaustPortPlateauOverride;
    simulatorOptions.intakeMaximumHeadAreaFraction = intakePortPlateauOverride;
    const auto resolution =
        enginelab::applyAccuracyProfile(accuracyProfile, config, simulatorOptions);
    if (massLedgerReport) simulatorOptions.exhaustMassLedger = true;
    if (energyBalanceOutput.is_open()) simulatorOptions.networkEnergyLedger = true;
    if (taperedDuctRefinement) simulatorOptions.exhaustTaperedDuctRefinement = taperedDuctRefinement;
    if (minimumCellsPerDuct) simulatorOptions.exhaustMinimumCellsPerDuct = minimumCellsPerDuct;
    if (intakeCellMillimetres) simulatorOptions.intakeTargetCellLengthM = *intakeCellMillimetres * 0.001;
    // A convergence knob, not a setting: an expansion chamber's cones are two
    // or three cells at the production two-stroke mesh, and the shortest
    // element sets the whole network's time step, so a finer mesh costs both
    // cells and steps. Absent leaves `productionExhaustCellLengthM`.
    if (exhaustCellLengthM > 0.0)
        simulatorOptions.exhaustTargetCellLengthM = exhaustCellLengthM;
    // Two knobs that separate a gas-dynamic feature from a sampling artefact.
    // The mechanical substep is sized so the crank advances no more than
    // `maximumCrankDegreesPerStep`, while the exhaust network is flushed on a
    // clock (`maximumLowSpeedExhaustCouplingSeconds`, 125 us in production)
    // outside the fine-coupling window. Their ratio in crank degrees is
    // irrational at most speeds and the flush phase drifts harmlessly, but
    // where it locks the network sees the same part of every blowdown. A real
    // resonance moves with pipe length and engine speed; an alias moves when
    // either of these changes and the gas dynamics do not.
    // A finer step needs the solver's frequency ceiling raised with it: at
    // 1 deg a 10,000 rpm limiter asks 60 kHz, and the refused config aborted
    // the harness.
    // Past the solver's 100 kHz ceiling the config is refused, and the throw
    // ended the harness with no word (exit 127, an empty stderr).
    if (crankDegreesPerStep > 0.0) {
        const auto limitRpm = std::max(config.redlineRpm, config.ignition.revLimitRpm);
        const auto finestDegrees = limitRpm * 6.0 / enginelab::solverFrequencyCeilingHz;
        if (crankDegreesPerStep < finestDegrees) {
            std::cerr << "--crank-degrees " << crankDegreesPerStep << ": " << config.name
                      << " limits at " << limitRpm << " rpm, where the solver's 100 kHz"
                         " ceiling allows " << finestDegrees << " deg at the finest\n";
            std::exit(EXIT_FAILURE);
        }
        config.solver.maximumCrankDegreesPerStep = crankDegreesPerStep;
        config.solver.maximumMechanicalFrequencyHz = std::clamp(
            limitRpm * 6.0 / crankDegreesPerStep * 1.01,
            config.solver.maximumMechanicalFrequencyHz, enginelab::solverFrequencyCeilingHz);
    }
    if (couplingMicroseconds > 0.0) {
        simulatorOptions.maximumLowSpeedExhaustCouplingSeconds =
            couplingMicroseconds * 1.0e-6;
        simulatorOptions.exhaustCouplingEverySubstep = false;
    }
    enginelab::EngineSimulator simulator(
        config, ecu, physics, events, exhaust, simulatorOptions);
    std::cerr << config.name << ": "
              << enginelab::accuracyReport(resolution, simulatorOptions, config,
                                           simulator.exhaustLayout()) << '\n';

    const double dt = frameSeconds;
    // Cold start and idle briefly before the first hold point.
    for (int step = 0; step < static_cast<int>(2.0 / dt); ++step) {
        const auto time = static_cast<double>(step) * dt;
        (void)simulator.step(dt, { true, time < 1.5, 0.55, 0.0 });
    }

    // 0.95 of the limiter, not the limiter itself: the ECU's rev limiter is
    // latched with hysteresis, so a target placed ON it is measured with spark
    // being cut, and the last point of every curve this tool ever printed was
    // that point. Measured on the default inline four: the top point read
    // combustion efficiency 0.167 and net IMEP 4.8 bar against 0.911 and 13.0
    // bar for the same speed with the limiter moved out of the way. A
    // manufacturer quotes rated power below the limiter. See
    // tests/GasExchangeTests.cpp and physics-audit.md (archive/docs-2026-09 tag).
    const auto maxRpm = std::min(0.95 * std::min(config.redlineRpm, config.ignition.revLimitRpm),
        config.ignition.revLimitRpm - std::min(300.0, 0.1 * config.ignition.revLimitRpm));
    // From 2,000 rpm, or 40 % of the top on an engine topping out under
    // 3,000 (a tank's diesel, a ship's).
    const auto startRpm = std::max(maxRpm < 3000.0 ? std::round(0.4 * maxRpm / stepRpm) * stepRpm : 2000.0,
        std::round(config.idleRpm * 1.5 / stepRpm) * stepRpm);
    auto first = true;
    SweepSummary summary;
    const std::string mode = idleMode ? "idle"
        : fixedThrottle ? "throttle"
        : targetManifoldPressureKpa ? "map" : "wot";
    if (idleMode) {
        // One point: the engine left to its idle control, nothing on the shaft.
        const auto sample = holdPoint(simulator, config, config.idleRpm,
            settleSeconds + 3.0, sampleSeconds);
        writeRow(std::cout, config, config.idleRpm, sample);
        if (energyBalanceOutput.is_open())
            writeEnergyRow(energyBalanceOutput, config, mode, config.idleRpm, sample, lastEnergyWindow);
        return summary;
    }
    for (double target = startRpm; target <= maxRpm + 1.0; target += stepRpm) {
        // Longer settle for the first point (cold ramp), shorter warm-started.
        // The sweep is warm-started, so every point inherits its predecessor's
        // state: `--settle` is the only knob that separates a curve's real
        // shape from the memory each point carries. `--step` cannot do it,
        // because it moves the grid, the first point and the path at once.
        const auto ledgerBefore = simulator.state();
        const auto sample = holdPoint(simulator, config, target,
            first ? settleSeconds + 3.0 : settleSeconds, sampleSeconds);
        first = false;
        writeRow(std::cout, config, target, sample);
        if (energyBalanceOutput.is_open())
            writeEnergyRow(energyBalanceOutput, config, mode, target, sample, lastEnergyWindow);
        if (massLedgerReport) {
            const auto& after = simulator.state();
            const auto throughputKg =
                after.exhaustLedgerThroughputKg - ledgerBefore.exhaustLedgerThroughputKg;
            std::cerr << "mass ledger at " << target << " rpm: exhaust network error "
                      << std::setprecision(3) << std::scientific
                      << (throughputKg > 0.0 ? (after.exhaustLedgerErrorKg
                              - ledgerBefore.exhaustLedgerErrorKg) / throughputKg : 0.0)
                      << " of the mass crossing it, refused exchanges "
                      << (throughputKg > 0.0 ? (after.exhaustRejectedExchangeKg
                              - ledgerBefore.exhaustRejectedExchangeKg) / throughputKg : 0.0)
                      << std::fixed << '\n';
        }
        summary.highestBoostPressureRatio = std::max(
            summary.highestBoostPressureRatio, sample.boostPressureRatio);
        summary.highestTurboSpeedRatio = std::max(
            summary.highestTurboSpeedRatio, sample.peakTurboSpeedRatio);
        summary.overboostCutSeconds += sample.overboostCutSeconds;
        if (sample.meanBrakeTorqueNm > 1.0)
            summary.widestBrakeSwing = std::max(summary.widestBrakeSwing,
                (sample.maximumBrakeTorqueNm - sample.minimumBrakeTorqueNm)
                    / sample.meanBrakeTorqueNm);
    }
    return summary;
}

bool validateReferencePoints(const std::filesystem::path& catalogRoot,
                             const std::filesystem::path& referencePath,
                             const std::string& engineFilter,
                             bool useWellMixedExhaustJunctions) {
    bool referenceValid = false;
    auto points = readReferencePoints(referencePath, referenceValid);
    if (!referenceValid || points.empty()) {
        std::cerr << "invalid or empty manufacturer reference file: "
                  << referencePath.string() << '\n';
        return false;
    }
    const auto catalog = enginelab::loadEngineCatalog(catalogRoot);
    if (!catalog.errors.empty() || catalog.entries.empty()) {
        for (const auto& error : catalog.errors)
            std::cerr << "catalog error: " << error << '\n';
        return false;
    }

    auto passed = true;
    std::size_t measuredPoints = 0;
    std::cout << "engine,metric,target_rpm,actual_rpm,raw_rpm_span_percent,"
                 "held_rpm_span_percent,held_rpm_drift_percent,"
                 "held_rpm_stddev,measured,reference,"
                 "error_percent,tolerance_percent,hold_result,source,result\n";
    for (const auto& entry : catalog.entries) {
        if (!engineFilter.empty()
            && !containsCaseInsensitive(entry.config.name, engineFilter))
            continue;
        std::vector<std::size_t> selected;
        for (std::size_t index = 0; index < points.size(); ++index) {
            if (containsCaseInsensitive(entry.config.name, points[index].engineFilter))
                selected.push_back(index);
        }
        if (selected.empty()) continue;
        std::sort(selected.begin(), selected.end(),
            [&points](std::size_t left, std::size_t right) {
                return points[left].targetRpm < points[right].targetRpm;
            });

        auto config = entry.config;
        enginelab::normaliseEngineConfig(config);
        applyAmbientOverride(config);
        enginelab::SimpleEcuModel ecu;
        enginelab::SimplifiedGasolinePhysics physics;
        enginelab::FourStrokeEventGenerator events;
        auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
        enginelab::EngineSimulatorOptions simulatorOptions;
        simulatorOptions.evolveExhaustJunctionAxialMomentum =
            !useWellMixedExhaustJunctions;
        simulatorOptions.exhaustMaximumHeadAreaFraction = exhaustPortPlateauOverride;
        simulatorOptions.intakeMaximumHeadAreaFraction = intakePortPlateauOverride;
        enginelab::EngineSimulator simulator(
            config, ecu, physics, events, exhaust, simulatorOptions);
        const double dt = frameSeconds;
        for (int step = 0; step < static_cast<int>(2.0 / dt); ++step) {
            const auto time = static_cast<double>(step) * dt;
            (void)simulator.step(dt, { true, time < 1.5, 0.55, 0.0 });
        }

        auto first = true;
        for (const auto index : selected) {
            auto& reference = points[index];
            reference.matched = true;
            const auto maximumRatedRpm =
                std::min(config.redlineRpm, config.ignition.revLimitRpm);
            if (reference.targetRpm >= maximumRatedRpm) {
                std::cerr << "reference point lies on/above the limiter: "
                          << config.name << " at " << reference.targetRpm << " rpm\n";
                passed = false;
                continue;
            }
            const auto sample = holdPoint(
                simulator, config, reference.targetRpm,
                first ? 5.0 : 2.0, 1.0);
            first = false;
            const auto measured = reference.metric == ReferenceMetric::torqueNm
                ? sample.torqueNm : sample.powerKw;
            const auto relativeError =
                (measured - reference.expected) / reference.expected;
            const auto speedHeld = std::abs(
                sample.actualRpm - reference.targetRpm)
                <= reference.targetRpm * 0.02;
            // A mean near target is not a held point. The old normalized-load
            // PI produced means within 2% while CP3 swept 29.3% of target and
            // CP4 swept 16.6%. Gate the filtered dyno shaft speed across the
            // complete window; raw crank-speed ripple remains reported.
            const auto holdStable = speedHeld
                && sample.maximumHeldRpm - sample.minimumHeldRpm
                    <= reference.targetRpm * 0.04
                && std::abs(sample.heldRpmDrift)
                    <= reference.targetRpm * 0.01
                && sample.heldRpmStandardDeviation
                    <= reference.targetRpm * 0.015;
            const auto pointPassed = holdStable && std::isfinite(measured)
                && std::abs(relativeError) <= reference.relativeTolerance;
            passed = passed && pointPassed;
            std::cout << std::quoted(config.name) << ','
                      << (reference.metric == ReferenceMetric::torqueNm
                            ? "torque_nm" : "power_kw")
                      << ',' << reference.targetRpm << ',' << sample.actualRpm
                      << ',' << (sample.maximumRpm - sample.minimumRpm)
                            / reference.targetRpm * 100.0
                      << ',' << (sample.maximumHeldRpm - sample.minimumHeldRpm)
                            / reference.targetRpm * 100.0
                      << ',' << sample.heldRpmDrift
                            / reference.targetRpm * 100.0
                      << ',' << sample.heldRpmStandardDeviation
                      << ',' << measured << ',' << reference.expected
                      << ',' << relativeError * 100.0
                      << ',' << reference.relativeTolerance * 100.0
                      << ',' << (holdStable ? "PASS" : "UNSETTLED")
                      << ',' << std::quoted(reference.source)
                      << ',' << (pointPassed ? "PASS" : "FAIL") << '\n';
            ++measuredPoints;
        }
    }
    for (const auto& point : points) {
        if (!engineFilter.empty()
            && !containsCaseInsensitive(point.engineFilter, engineFilter)
            && !containsCaseInsensitive(engineFilter, point.engineFilter))
            continue;
        if (point.matched) continue;
        std::cerr << "no catalogue engine matched manufacturer reference: "
                  << point.engineFilter << '\n';
        passed = false;
    }
    // A filter that selects nothing is a mistyped check, not a passed one
    // (audit TL2-03).
    if (measuredPoints == 0) {
        std::cerr << "no manufacturer reference point was measured"
                  << (engineFilter.empty() ? std::string {} : " for --filter " + engineFilter) << '\n';
        passed = false;
    }
    return passed;
}
}  // namespace

int main(int argc, char** argv) {
    std::filesystem::path catalogRoot = std::filesystem::current_path();
    std::filesystem::path referenceFile;
    // Prints the reference comparison and succeeds whatever it finds: a gate
    // the physics does not meet yet still reports its score.
    auto referenceReportOnly = false;
    // An engine the user saved (`<name>.json`), swept instead of the
    // catalogue; its saved ECU tables are read only with `--saved-ecu`
    // (otherwise the sweep's ECU follows the configuration, as for a
    // catalogue engine).
    std::filesystem::path savedEngineFile;
    auto useSavedEcu = false;
    std::string filter;
    auto stepRpm = 500.0;
    auto schemaOnly = false;
    auto useWellMixedExhaustJunctions = false;
    // Wide-open-throttle boost must stay under the wastegate's control: at
    // most this far above the ratio where the gate is fully open. Turbocharged
    // engines only.
    auto boostHoldMargin = -1.0;
    // Fits sizedTurbocharger() to every engine without forced induction.
    auto addTurbo = false;
    // Refits every engine as the app's fuel-system choice does
    // (withFuelSystem): port, direct or carburettor.
    std::optional<enginelab::FuelSystem> fuelSystem;
    // Degrees added to the whole ignition curve: how far it is from the best
    // torque (journal 2026-10-19).
    auto advanceOffset = 0.0;
    // Replaces every engine's fuel octane (RON); 0 keeps the catalogue's.
    auto octaneRating = 0.0;
    // Seconds held at each point before sampling, and the length of the sample
    // window. The defaults are what every figure this tool has ever printed
    // used, so leaving them alone keeps old CSVs comparable. Raise the settle
    // to ask whether a jagged curve is the engine or the measurement; widen
    // the sample to ask whether a mean is being taken over a drifting signal.
    auto settleSeconds = 2.0;
    auto sampleSeconds = 1.0;
    // Exhaust mesh in millimetres; 0 keeps the production scale.
    auto exhaustCellMm = 0.0;
    auto crankDegreesPerStep = 0.0;
    auto couplingMicroseconds = 0.0;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--catalog-root" && index + 1 < argc) catalogRoot = argv[++index];
        else if (argument == "--filter" && index + 1 < argc) filter = argv[++index];
        else if (argument == "--saved-engine" && index + 1 < argc) savedEngineFile = argv[++index];
        else if (argument == "--saved-ecu") useSavedEcu = true;
        else if (argument == "--step" && index + 1 < argc) stepRpm = std::stod(argv[++index]);
        else if (argument == "--reference-file" && index + 1 < argc)
            referenceFile = argv[++index];
        else if (argument == "--report-only") referenceReportOnly = true;
        else if (argument == "--schema-only") schemaOnly = true;
        else if (argument == "--well-mixed-junctions")
            useWellMixedExhaustJunctions = true;
        else if (argument == "--boost-hold-margin" && index + 1 < argc)
            boostHoldMargin = std::stod(argv[++index]);
        else if (argument == "--add-turbo") addTurbo = true;
        else if (argument == "--fuel-system" && index + 1 < argc) {
            fuelSystem = enginelab::parseFuelSystem(argv[++index]);
            if (!fuelSystem) {
                std::cerr << "--fuel-system is one of the engine designer's fuel systems\n";
                return 2;
            }
        }
        else if (argument == "--advance-offset" && index + 1 < argc)
            advanceOffset = std::stod(argv[++index]);
        else if (argument == "--octane" && index + 1 < argc)
            octaneRating = std::stod(argv[++index]);
        else if (argument == "--settle" && index + 1 < argc)
            settleSeconds = std::stod(argv[++index]);
        else if (argument == "--sample" && index + 1 < argc)
            sampleSeconds = std::stod(argv[++index]);
        else if (argument == "--exhaust-cell-mm" && index + 1 < argc)
            exhaustCellMm = std::stod(argv[++index]);
        else if (argument == "--crank-degrees" && index + 1 < argc)
            crankDegreesPerStep = std::stod(argv[++index]);
        else if (argument == "--coupling-us" && index + 1 < argc)
            couplingMicroseconds = std::stod(argv[++index]);
        else if (argument == "--frame-hz" && index + 1 < argc)
            frameSeconds = 1.0 / std::clamp(std::stod(argv[++index]), 30.0, 4'000.0);
        else if (argument == "--accuracy" && index + 1 < argc) {
            const auto profile = enginelab::accuracyProfileFromName(argv[++index]);
            if (!profile) {
                std::cerr << "--accuracy: realtime, balanced, engineering or high-precision\n";
                return EXIT_FAILURE;
            }
            accuracyProfile = *profile;
        }
        else if (argument == "--mass-ledger") massLedgerReport = true;
        else if (argument == "--taper-refine" && index + 1 < argc)
            taperedDuctRefinement = std::stod(argv[++index]);
        else if (argument == "--min-duct-cells" && index + 1 < argc)
            minimumCellsPerDuct = static_cast<std::size_t>(std::stoul(argv[++index]));
        else if (argument == "--intake-cell-mm" && index + 1 < argc)
            intakeCellMillimetres = std::stod(argv[++index]);
        else if (argument == "--exhaust-whole")
            partitionExhaustNetworkOverride = false;
        else if (argument == "--scavenging")
            scavengingReport = true;
        else if (argument == "--pipe-temperature")
            pipeTemperatureReport = true;
        else if (argument == "--exhaust-port-plateau" && index + 1 < argc)
            exhaustPortPlateauOverride = std::stod(argv[++index]);
        else if (argument == "--intake-port-plateau" && index + 1 < argc)
            intakePortPlateauOverride = std::stod(argv[++index]);
        else if (argument == "--ambient-kpa" && index + 1 < argc)
            ambientPressureOverrideKpa = std::stod(argv[++index]);
        else if (argument == "--ambient-c" && index + 1 < argc)
            ambientTemperatureOverrideC = std::stod(argv[++index]);
        else if (argument == "--energy-balance" && index + 1 < argc) {
            energyBalanceOutput.open(argv[++index]);
            if (!energyBalanceOutput) {
                std::cerr << "--energy-balance: cannot write " << argv[index] << '\n';
                return EXIT_FAILURE;
            }
            energyBalanceOutput << std::fixed << std::setprecision(4);
            for (std::size_t column = 0; column < energyColumnNames.size(); ++column)
                energyBalanceOutput << (column != 0U ? "," : "") << energyColumnNames[column];
            energyBalanceOutput << '\n';
        }
        else if (argument == "--energy-leak" && index + 1 < argc)
            energyLeakShare = std::stod(argv[++index]);
        else if (argument == "--throttle" && index + 1 < argc)
            fixedThrottle = std::clamp(std::stod(argv[++index]), 0.0, 1.0);
        else if (argument == "--map-kpa" && index + 1 < argc)
            targetManifoldPressureKpa = std::stod(argv[++index]);
        else if (argument == "--idle") idleMode = true;
        else if (argument == "--lambda" && index + 1 < argc)
            fixedLambda = std::stod(argv[++index]);
        else {
            std::cerr << "usage: EngineLabDynoSweepHarness [--catalog-root dir]"
                         " [--filter name-fragment] [--saved-engine file.json [--saved-ecu]] [--step rpm]"
                         " [--reference-file csv] [--report-only] [--schema-only]"
                         " [--well-mixed-junctions] [--boost-hold-margin ratio]"
                         " [--add-turbo] [--fuel-system name] [--advance-offset deg] [--octane ron]"
                         " [--settle seconds] [--sample seconds]"
                         " [--exhaust-cell-mm mm] [--accuracy profile] [--mass-ledger]"
                         " [--taper-refine k] [--min-duct-cells n] [--intake-cell-mm mm]"
                         " [--crank-degrees deg] [--coupling-us us] [--frame-hz hz]"
                         " [--exhaust-whole] [--pipe-temperature] [--scavenging]"
                         " [--exhaust-port-plateau fraction] [--intake-port-plateau fraction]"
                         " [--ambient-kpa kPa] [--ambient-c C] [--energy-balance file.csv [--energy-leak share]]"
                         " [--throttle 0-1 | --map-kpa kpa | --idle] [--lambda l]\n";
            return EXIT_FAILURE;
        }
    }
    if (static_cast<int>(fixedThrottle.has_value()) + static_cast<int>(targetManifoldPressureKpa.has_value())
            + static_cast<int>(idleMode) > 1) {
        std::cerr << "--throttle, --map-kpa and --idle are one mode each: pick one\n";
        return EXIT_FAILURE;
    }
    if ((targetManifoldPressureKpa && !(*targetManifoldPressureKpa > 0.0))
            || (fixedLambda && !(*fixedLambda >= 0.5 && *fixedLambda <= 2.0))) {
        std::cerr << "--map-kpa must be positive; --lambda between 0.5 and 2.0\n";
        return EXIT_FAILURE;
    }
    if (!referenceFile.empty() && (fixedThrottle || targetManifoldPressureKpa || idleMode
            || fixedLambda || energyBalanceOutput.is_open())) {
        std::cerr << "--energy-balance and the part-load modes are sweep options\n";
        return EXIT_FAILURE;
    }
    if (!(settleSeconds > 0.0) || !(sampleSeconds > 0.0)) {
        std::cerr << "--settle and --sample must both be positive\n";
        return EXIT_FAILURE;
    }
    // 0 means "leave the production mesh"; anything below that is a typo, and
    // silently ignoring it would report a figure from the mesh not asked for.
    if (exhaustCellMm < 0.0) {
        std::cerr << "--exhaust-cell-mm must be positive, or absent for the"
                     " production mesh\n";
        return EXIT_FAILURE;
    }

    std::cout << std::fixed << std::setprecision(3);
    if (schemaOnly) {
        writeHeader(std::cout);
        return EXIT_SUCCESS;
    }
    if (!referenceFile.empty() && accuracyProfile != enginelab::AccuracyProfile::realtime) {
        std::cerr << "--accuracy is a sweep option: --reference-file runs production\n";
        return EXIT_FAILURE;
    }
    if (!referenceFile.empty())
        return validateReferencePoints(
            catalogRoot, referenceFile, filter, useWellMixedExhaustJunctions)
                || referenceReportOnly
            ? EXIT_SUCCESS : EXIT_FAILURE;
    writeHeader(std::cout);

    std::vector<enginelab::EngineConfig> engines;
    const auto catalog = savedEngineFile.empty()
        ? enginelab::loadEngineCatalog(catalogRoot) : enginelab::EngineCatalogLoadResult {};
    if (!savedEngineFile.empty()) {
        auto saved = enginelab::readSavedEngine(savedEngineFile);
        if (!saved.engine) {
            std::cerr << "saved engine: " << saved.error << '\n';
            return EXIT_FAILURE;
        }
        if (!saved.unknownKeys.empty())
            std::cerr << "saved engine: " << enginelab::unreadKeysLine(savedEngineFile, saved) << '\n';
        if (useSavedEcu) {
            if (!saved.engine->calibration) {
                std::cerr << "--saved-ecu: " << savedEngineFile.string() << " carries no ECU calibration\n";
                return EXIT_FAILURE;
            }
            savedCalibration = saved.engine->calibration;
        }
        engines.push_back(std::move(saved.engine->config));
    } else {
        for (const auto& error : catalog.errors)
            std::cerr << "catalog error: " << error << '\n';
        if (catalog.entries.empty()) {
            std::cerr << "no engines loaded\n";
            return EXIT_FAILURE;
        }
    }
    if (!savedEngineFile.empty()) {
        // The saved engine is the whole selection.
    } else if (filter.empty()) {
        engines.reserve(catalog.entries.size());
        for (const auto& entry : catalog.entries)
            engines.push_back(entry.config);
    } else {
        const auto selected = enginelab::selectSingleEngineCatalogEntry(
            catalog.entries, filter);
        if (!selected) {
            std::cerr << (selected.status
                    == enginelab::EngineCatalogSelectionStatus::ambiguous
                    ? "ambiguous engine selector; use an exact catalogue key:\n"
                    : "no engine matched selector\n");
            for (const auto* match : selected.matches)
                std::cerr << "  " << match->config.audioVoicingKey
                          << "  " << match->config.name << '\n';
            return EXIT_FAILURE;
        }
        engines.push_back(selected.entry->config);
    }
    if (addTurbo)
        for (auto& engine : engines)
            if (!engine.forcedInduction.enabled) engine = enginelab::withTurbocharger(engine);
    if (fuelSystem)
        for (auto& engine : engines) {
            auto refitted = enginelab::withFuelSystem(engine, *fuelSystem, std::filesystem::path(catalogRoot));
            if (!refitted.config) {
                std::cerr << engine.name << ": " << refitted.error << '\n';
                return 2;
            }
            engine = std::move(*refitted.config);
        }
    for (auto& engine : engines)
        for (auto& sample : engine.ignition.timingCurve) sample.advanceDegrees += advanceOffset;
    // A saved engine on its own ECU tables sparks from the tables, not from
    // the configuration's curve, so the offset goes on the spark table too:
    // without it --advance-offset measured the unchanged map (audit
    // 2026-11-24, finding O-1).
    if (savedCalibration && advanceOffset != 0.0) {
        namespace calibration = enginelab::calibration;
        const auto* found = savedCalibration->find(calibration::keys::ignitionAdvance);
        if (found == nullptr) {
            std::cerr << "--advance-offset: the saved ECU has no spark table\n";
            return EXIT_FAILURE;
        }
        auto entry = *found;
        const auto* table = std::get_if<calibration::CalibrationTable2D>(&entry);
        std::vector<std::size_t> cells(table != nullptr ? table->values.size() : 1);
        std::iota(cells.begin(), cells.end(), std::size_t { 0 });
        (void)calibration::applyCellOperation(entry, cells,
            calibration::CellOperation::add, advanceOffset);
        savedCalibration->set(std::move(entry));
        std::cerr << "--advance-offset: " << advanceOffset << " deg on the saved ECU's "
                  << cells.size() << " spark cells\n";
    }
    if (octaneRating > 0.0)
        for (auto& engine : engines) engine.octaneRating = octaneRating;

    auto boostHeld = true;
    for (const auto& engine : engines) {
        const auto& turbo = engine.forcedInduction;
        const auto checkBoost = boostHoldMargin >= 0.0 && turbo.enabled
            && turbo.type == enginelab::ForcedInductionType::turbocharger;
        if (boostHoldMargin >= 0.0 && !checkBoost) continue;
        const auto summary = sweepEngine(
            engine, stepRpm, useWellMixedExhaustJunctions,
            settleSeconds, sampleSeconds, exhaustCellMm * 0.001,
            crankDegreesPerStep, couplingMicroseconds);
        if (!checkBoost) continue;
        // The simulator's controller holds its set ratio while the gate has
        // travel; 0.06 is what it may still overshoot.
        const auto limit = turbo.wastegatePressureRatio + 0.06 + boostHoldMargin;
        const auto held = summary.highestBoostPressureRatio <= limit;
        // A boost controller in a limit cycle shows as brake torque swinging
        // every quarter second: the TDI's swung 32 % at 3,000 rpm (journal
        // 2026-10-13); a settled turbo stays within 9 %.
        const auto steady = summary.widestBrakeSwing <= 0.15;
        boostHeld = boostHeld && held && steady;
        std::cerr << "boost hold: " << engine.name << " highest pressure ratio "
                  << summary.highestBoostPressureRatio << ", limit " << limit
                  << (held ? " PASS" : " FAIL") << "; widest brake swing "
                  << summary.widestBrakeSwing * 100.0 << " %, limit 15 %"
                  << (steady ? " PASS" : " FAIL") << "; highest shaft speed "
                  << summary.highestTurboSpeedRatio << " x design; overboost cut "
                  << summary.overboostCutSeconds << " s\n";
    }
    return boostHeld ? EXIT_SUCCESS : EXIT_FAILURE;
}
