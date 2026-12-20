#include <enginelab/diagnostics/SoundExplanation.hpp>

#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/foundation/ExhaustGasAcoustics.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <numbers>
#include <set>
#include <unordered_map>

namespace enginelab {
namespace {

[[nodiscard]] double wrapped(double degrees, double period) noexcept {
    const auto value = std::fmod(std::fmod(degrees, period) + period, period);
    return value < period - 1.0e-9 ? value : 0.0;
}

[[nodiscard]] std::string number(double value, int decimals) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", decimals, std::isfinite(value) ? value : 0.0);
    return text;
}

/** A frequency the way a reader takes it: whole hertz above 100 Hz. */
[[nodiscard]] std::string hertz(double value) {
    return number(value, value < 100.0 ? 1 : 0) + " Hz";
}

[[nodiscard]] std::string joined(const std::vector<std::uint32_t>& values, const char* separator) {
    std::string text;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index > 0) text += separator;
        text += std::to_string(values[index]);
    }
    return text;
}

[[nodiscard]] std::string degreesList(const std::vector<double>& values) {
    std::string text;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index > 0) text += "-";
        const auto whole = std::abs(values[index] - std::round(values[index])) < 0.05;
        text += number(values[index], whole ? 0 : 1);
    }
    return text + " deg";
}

[[nodiscard]] const char* unitWord(EngineCycle cycle, std::size_t count) {
    if (cycle == EngineCycle::rotary) return count == 1 ? "rotor face" : "rotor faces";
    return count == 1 ? "cylinder" : "cylinders";
}

/** The smallest rotation of the interval pattern onto itself. */
[[nodiscard]] std::uint32_t repeatsOf(const std::vector<double>& intervals) noexcept {
    const auto count = intervals.size();
    for (std::size_t shift = 1; shift <= count; ++shift) {
        if (count % shift != 0) continue;
        auto matches = true;
        for (std::size_t index = 0; index < count && matches; ++index)
            matches = std::abs(intervals[index] - intervals[(index + shift) % count]) < 0.5;
        if (matches) return static_cast<std::uint32_t>(count / shift);
    }
    return 1;
}

/** The compiled graph, its nodes by id and each node's outputs. */
struct GraphIndex final {
    std::unordered_map<std::uint32_t, std::size_t> nodeOf;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> outputsOf;
};

[[nodiscard]] GraphIndex indexGraph(const ExhaustGraph& graph) {
    GraphIndex index;
    for (std::size_t position = 0; position < graph.nodes().size(); ++position)
        index.nodeOf.emplace(graph.nodes()[position].id, position);
    for (const auto& edge : graph.edges()) {
        // A balance pipe's side port exchanges mass, not the pulse train of
        // the side it leaves: its far side's cylinders do not meet there.
        if (edge.fromPort == exhaustSideBranchPort) continue;
        index.outputsOf[edge.from].push_back(edge.to);
    }
    return index;
}

/** Each route from `root`: calls `visit(nodeIndex, lengthBeforeNodeM)` for
 *  every node on it, until an outlet or until `visit` returns false. */
void walkRoutes(const ExhaustGraph& graph, const GraphIndex& index, std::uint32_t root,
                const std::function<bool(std::size_t, double)>& visit) {
    std::set<std::uint32_t> active;
    std::size_t routes = 0;
    std::function<void(std::uint32_t, double)> step = [&](std::uint32_t nodeId, double before) {
        if (routes >= 256) return;
        const auto found = index.nodeOf.find(nodeId);
        if (found == index.nodeOf.end() || !active.insert(nodeId).second) return;
        const auto& node = graph.nodes()[found->second];
        const auto keepGoing = visit(found->second, before);
        const auto after = before + std::max(0.0, node.lengthMm) * 0.001;
        const auto outputs = index.outputsOf.find(nodeId);
        if (!keepGoing || node.type == ExhaustNodeType::outlet || outputs == index.outputsOf.end()) {
            ++routes;
        } else {
            for (const auto next : outputs->second) step(next, after);
        }
        active.erase(nodeId);
    };
    step(root, 0.0);
}

[[nodiscard]] const CylinderConfig* cylinderById(const EngineConfig& config, std::uint32_t id) {
    const auto found = std::find_if(config.cylinders.begin(), config.cylinders.end(),
        [id](const CylinderConfig& cylinder) { return cylinder.id == id; });
    return found == config.cylinders.end() ? nullptr : &*found;
}

/** What fires as one source: a cylinder, or a rotary's rotor (its three
 *  faces share one port passage). */
[[nodiscard]] std::size_t sourceOf(const EngineConfig& config, std::uint32_t cylinderId) {
    const auto found = std::find_if(config.cylinders.begin(), config.cylinders.end(),
        [cylinderId](const CylinderConfig& cylinder) { return cylinder.id == cylinderId; });
    const auto position = static_cast<std::size_t>(found - config.cylinders.begin());
    return config.cycle == EngineCycle::rotary ? position / 3 : position;
}

void addDistinct(std::vector<double>& values, double value) {
    for (const auto existing : values)
        if (std::abs(existing - value) < 0.0005) return;
    values.push_back(value);
}

void analyseExhaust(const EngineConfig& config, SoundGeometry& geometry) {
    const auto graph = ExhaustGraph::makeForEngine(config);
    const auto index = indexGraph(graph);
    std::uint32_t pathCount = 0;
    for (const auto& node : graph.nodes()) pathCount = std::max(pathCount, node.pathIndex + 1);
    geometry.exhaustPaths.resize(pathCount);
    for (std::uint32_t path = 0; path < pathCount; ++path) geometry.exhaustPaths[path].pathIndex = path;

    // The cylinders whose routes reach each merge.
    std::map<std::size_t, std::set<std::uint32_t>> cylindersAt;
    for (const auto& cylinder : config.cylinders) {
        if (index.nodeOf.find(cylinder.id) == index.nodeOf.end()) continue;
        const auto rootPath = graph.nodes()[index.nodeOf.at(cylinder.id)].pathIndex;
        geometry.exhaustPaths[rootPath].cylinderIds.push_back(cylinder.id);
        walkRoutes(graph, index, cylinder.id, [&](std::size_t node, double) {
            if (graph.nodes()[node].type == ExhaustNodeType::merge) cylindersAt[node].insert(cylinder.id);
            return true;
        });
    }
    std::set<std::size_t> collectors;
    for (const auto& [node, cylinders] : cylindersAt) {
        std::set<std::size_t> sources;
        for (const auto id : cylinders) sources.insert(sourceOf(config, id));
        if (sources.size() < 2) continue;
        collectors.insert(node);
        SoundCollector collector;
        collector.componentId = graph.nodes()[node].sourceComponentId;
        collector.pulses = pulseTrain(config, std::vector<std::uint32_t>(cylinders.begin(), cylinders.end()));
        geometry.exhaustPaths[graph.nodes()[node].pathIndex].collectors.push_back(std::move(collector));
    }
    // A port's length to its first collector.
    for (const auto& cylinder : config.cylinders) {
        if (index.nodeOf.find(cylinder.id) == index.nodeOf.end()) continue;
        auto& path = geometry.exhaustPaths[graph.nodes()[index.nodeOf.at(cylinder.id)].pathIndex];
        walkRoutes(graph, index, cylinder.id, [&](std::size_t node, double before) {
            if (!collectors.contains(node)) return true;
            addDistinct(path.primaryLengthsM, before);
            return false;
        });
    }
    for (auto& path : geometry.exhaustPaths) std::sort(path.primaryLengthsM.begin(), path.primaryLengthsM.end());
    for (const auto& route : graph.routes()) {
        if (route.pathIndex >= pathCount) continue;
        auto& path = geometry.exhaustPaths[route.pathIndex];
        const auto length = route.lengthMm * 0.001;
        path.shortestRouteM = path.shortestRouteM > 0.0 ? std::min(path.shortestRouteM, length) : length;
        path.longestRouteM = std::max(path.longestRouteM, length);
    }
    for (const auto& node : graph.nodes()) {
        auto& path = geometry.exhaustPaths[node.pathIndex];
        switch (node.type) {
        case ExhaustNodeType::muffler: {
            SoundMuffler muffler;
            muffler.componentId = node.sourceComponentId;
            muffler.lengthM = node.lengthMm * 0.001;
            const auto pipeAreaM2 = std::numbers::pi * std::pow(node.diameterMm * 0.0005, 2.0);
            const auto chamberAreaM2 = node.lengthMm > 0.0 ? node.volumeLitres * 0.001 / muffler.lengthM : 0.0;
            muffler.expansionRatio = pipeAreaM2 > 0.0 ? std::max(1.0, chamberAreaM2 / pipeAreaM2) : 1.0;
            muffler.packed = node.packingThicknessMm > 0.0 && node.packingFlowResistivityPaSPerM2 > 0.0;
            muffler.packingThicknessMm = node.packingThicknessMm;
            path.mufflers.push_back(muffler);
            break;
        }
        case ExhaustNodeType::outlet: ++path.outletCount; break;
        case ExhaustNodeType::catalyst: ++path.catalystCount; break;
        case ExhaustNodeType::crossover: path.crossoverCouplings.push_back(node.crossoverCoupling); break;
        default: break;
        }
        if (node.inletValve) ++path.activeValveCount;
    }
    for (const auto& edge : graph.edges())
        if (edge.fromPort == exhaustSideBranchPort) {
            const auto found = index.nodeOf.find(edge.from);
            if (found != index.nodeOf.end()) ++geometry.exhaustPaths[graph.nodes()[found->second].pathIndex].balancePipeCount;
        }
    for (const auto& branch : graph.acousticSideBranches()) {
        if (branch.pathIndex >= pathCount) continue;
        geometry.exhaustPaths[branch.pathIndex].sideBranches.push_back(
            { branch.sourceComponentId, branch.lengthM, branch.referenceTuningHz });
    }
    if (config.forcedInduction.enabled && config.forcedInduction.type == ForcedInductionType::turbocharger) {
        const auto units = std::max<std::uint32_t>(1, config.forcedInduction.turbochargerCount);
        for (auto& path : geometry.exhaustPaths) {
            const auto authored = path.pathIndex < config.exhaustPaths.size()
                ? config.exhaustPaths[path.pathIndex].turbocharger : -1;
            path.turbocharger = authored >= 0 ? authored : static_cast<std::int32_t>(path.pathIndex % units);
        }
    }
}

void analyseIntake(const EngineConfig& config, SoundGeometry& geometry) {
    auto paths = config.intakePaths;
    if (paths.empty()) {
        IntakePathConfig whole;
        whole.geometry = config.intake;
        for (const auto& cylinder : config.cylinders) whole.cylinderIds.push_back(cylinder.id);
        paths.push_back(whole);
    }
    for (const auto& path : paths) {
        SoundIntakePath intake;
        intake.id = path.id;
        intake.cylinderIds = path.cylinderIds;
        const auto& shape = path.geometry;
        // A runner every cylinder of the path overrides alike is that length.
        auto runnerMm = shape.runnerLengthMm;
        auto runnerDiameterMm = shape.runnerDiameterMm;
        if (!path.cylinderIds.empty()) {
            const auto* first = cylinderById(config, path.cylinderIds.front());
            const auto same = first != nullptr && first->intakeRunnerLengthMm > 0.0
                && std::all_of(path.cylinderIds.begin(), path.cylinderIds.end(), [&](std::uint32_t id) {
                       const auto* cylinder = cylinderById(config, id);
                       return cylinder != nullptr
                           && std::abs(cylinder->intakeRunnerLengthMm - first->intakeRunnerLengthMm) < 0.5;
                   });
            if (same) {
                runnerMm = first->intakeRunnerLengthMm;
                if (first->intakeRunnerDiameterMm > 0.0) runnerDiameterMm = first->intakeRunnerDiameterMm;
            }
        }
        intake.runnerLengthM = runnerMm * 0.001;
        intake.runnerDiameterMm = runnerDiameterMm;
        intake.plenumVolumeLitres = shape.plenumVolumeLitres;
        intake.throttleCount = shape.throttleCount;
        intake.individualThrottles = shape.individualThrottles;
        intake.airboxVolumeLitres = shape.airboxVolumeLitres;
        intake.podFilter = shape.podFilter;
        intake.inletDuctLengthM = shape.inletDuctLengthMm * 0.001;
        intake.carburettor = shape.carburettor.enabled;
        geometry.intakePaths.push_back(std::move(intake));
    }
}

void describePulses(std::vector<SoundExplanationLine>& lines, const SoundPulseTrain& train,
                    const SoundGeometry& geometry, double rpm, const std::string& subject) {
    const auto count = train.intervalsDegrees.size();
    if (count < 2) return;
    auto text = subject + " pulses arrive " + degreesList(train.intervalsDegrees) + " apart: ";
    if (train.even()) {
        text += "even, so the pattern repeats with every pulse";
    } else {
        text += "uneven (" + number(train.unevennessDegrees, 0) + " deg between the longest and shortest gap), "
            "so the pattern repeats only " + (train.repeatsPerCycle == 1 ? std::string("once")
                : std::to_string(train.repeatsPerCycle) + " times") + " a cycle and its sound has components "
            "below the pulse rate";
    }
    if (rpm > 1.0) {
        const auto pulses = pulseFrequencyHz(count, geometry.cycleDegrees, rpm);
        const auto pattern = patternFrequencyHz(train, geometry.cycleDegrees, rpm);
        text += "; at this speed " + hertz(pulses) + " (order " + number(engineOrder(pulses, rpm), 1) + ")";
        if (!train.even())
            text += ", pattern " + hertz(pattern) + " (order " + number(engineOrder(pattern, rpm), 2) + ")";
    }
    lines.push_back({ text + ".", false });
}

[[nodiscard]] std::string resonancePair(double lengthM, double speedOfSoundMps) {
    return "quarter-wave " + hertz(quarterWaveHz(lengthM, speedOfSoundMps)) + ", half-wave "
        + hertz(halfWaveHz(lengthM, speedOfSoundMps));
}

[[nodiscard]] std::string ordersAt(double lengthM, double speedOfSoundMps, double rpm) {
    if (!(rpm > 1.0)) return {};
    return " (orders " + number(engineOrder(quarterWaveHz(lengthM, speedOfSoundMps), rpm), 1) + " and "
        + number(engineOrder(halfWaveHz(lengthM, speedOfSoundMps), rpm), 1) + " at this speed)";
}

[[nodiscard]] std::string metres(double value) { return number(value, 2) + " m"; }

[[nodiscard]] bool running(const EngineState& state) noexcept {
    return state.runningState != RunningState::stopped && state.rpm > 1.0;
}

} // namespace

SoundPulseTrain pulseTrain(const EngineConfig& config, const std::vector<std::uint32_t>& cylinderIds) {
    const auto cycle = cycleDegreesOf(config.cycle);
    std::vector<std::pair<double, std::uint32_t>> phases;
    for (const auto id : cylinderIds)
        if (const auto* cylinder = cylinderById(config, id))
            phases.emplace_back(wrapped(cylinder->crankOffsetDegrees + cylinder->ignitionOffsetDegrees, cycle), id);
    std::stable_sort(phases.begin(), phases.end(),
        [](const auto& a, const auto& b) { return a.first < b.first; });
    SoundPulseTrain train;
    for (std::size_t index = 0; index < phases.size(); ++index) {
        train.cylinderIds.push_back(phases[index].second);
        const auto next = index + 1 < phases.size() ? phases[index + 1].first : phases.front().first + cycle;
        train.intervalsDegrees.push_back(next - phases[index].first);
    }
    if (!train.intervalsDegrees.empty()) {
        const auto [shortest, longest] = std::minmax_element(train.intervalsDegrees.begin(),
                                                             train.intervalsDegrees.end());
        train.unevennessDegrees = *longest - *shortest;
        train.repeatsPerCycle = train.even() ? static_cast<std::uint32_t>(train.intervalsDegrees.size())
                                             : repeatsOf(train.intervalsDegrees);
    }
    return train;
}

double cycleFrequencyHz(double cycleDegrees, double rpm) noexcept {
    return cycleDegrees > 0.0 ? rpm / 60.0 * 360.0 / cycleDegrees : 0.0;
}

double pulseFrequencyHz(std::size_t pulses, double cycleDegrees, double rpm) noexcept {
    return static_cast<double>(pulses) * cycleFrequencyHz(cycleDegrees, rpm);
}

double patternFrequencyHz(const SoundPulseTrain& train, double cycleDegrees, double rpm) noexcept {
    return static_cast<double>(train.repeatsPerCycle) * cycleFrequencyHz(cycleDegrees, rpm);
}

double engineOrder(double frequencyHz, double rpm) noexcept {
    return rpm > 0.0 ? frequencyHz / (rpm / 60.0) : 0.0;
}

double quarterWaveHz(double lengthM, double speedOfSoundMps) noexcept {
    return lengthM > 0.0 ? speedOfSoundMps / (4.0 * lengthM) : 0.0;
}

double halfWaveHz(double lengthM, double speedOfSoundMps) noexcept {
    return lengthM > 0.0 ? speedOfSoundMps / (2.0 * lengthM) : 0.0;
}

double airSpeedOfSoundMps(double temperatureC) noexcept {
    const auto kelvin = std::isfinite(temperatureC) ? std::clamp(temperatureC + 273.15, 200.0, 600.0) : 295.15;
    return std::sqrt(1.4 * 287.05 * kelvin);
}

double expansionChamberPeakLossDb(double expansionRatio) noexcept {
    if (!(expansionRatio > 1.0)) return 0.0;
    const auto spread = expansionRatio - 1.0 / expansionRatio;
    return 10.0 * std::log10(1.0 + 0.25 * spread * spread);
}

SoundGeometry analyseSoundGeometry(const EngineConfig& config) {
    SoundGeometry geometry;
    geometry.engineName = config.name;
    geometry.cycle = config.cycle;
    geometry.fuel = config.fuel;
    geometry.cycleDegrees = cycleDegreesOf(config.cycle);
    geometry.ambientTemperatureC = config.ambientTemperatureC;
    geometry.cylinderCount = config.cylinders.size();
    geometry.twoStrokeIntake = config.twoStroke.intake;
    geometry.firingOrder = config.firingOrder;
    std::vector<std::uint32_t> all;
    for (const auto& cylinder : config.cylinders) all.push_back(cylinder.id);
    geometry.crank = pulseTrain(config, all);
    if (!config.cylinders.empty()) analyseExhaust(config, geometry);
    analyseIntake(config, geometry);
    const auto& boost = config.forcedInduction;
    geometry.forcedInduction = boost.enabled;
    geometry.forcedInductionType = boost.type;
    geometry.turbochargerCount = boost.enabled && boost.type == ForcedInductionType::turbocharger
        ? std::max<std::uint32_t>(1, boost.turbochargerCount) : 0;
    geometry.compressorBladeCount = boost.compressorBladeCount;
    geometry.superchargerLobeCount = boost.superchargerLobeCount;
    geometry.superchargerDriveRatio = boost.superchargerDriveRatio;
    return geometry;
}

std::vector<SoundExplanationSection> explainSound(const SoundGeometry& geometry, const EngineState& state) {
    std::vector<SoundExplanationSection> sections;
    const auto live = running(state);
    const auto rpm = live ? state.rpm : 0.0;
    const auto count = geometry.cylinderCount;

    // Firing.
    {
        SoundExplanationSection section { "Firing", {} };
        const auto cycleName = geometry.cycle == EngineCycle::twoStroke ? "two-stroke"
            : geometry.cycle == EngineCycle::rotary ? "rotary" : "four-stroke";
        const auto turns = geometry.cycleDegrees / 360.0;
        section.lines.push_back({ std::to_string(count) + " " + unitWord(geometry.cycle, count) + ", " + cycleName
            + (geometry.fuel == FuelType::diesel ? " diesel" : "") + ": each fires once every "
            + number(geometry.cycleDegrees, 0)
            + (geometry.cycle == EngineCycle::rotary ? " deg of eccentric shaft (" : " deg of crank (") + number(turns, std::abs(turns - std::round(turns)) < 1.0e-9 ? 0 : 1)
            + (std::abs(turns - 1.0) < 1.0e-9 ? " turn)." : " turns)."), false });
        if (!geometry.firingOrder.empty())
            section.lines.push_back({ "Firing order " + joined(geometry.firingOrder, "-") + ".", false });
        if (count >= 2) {
            describePulses(section.lines, geometry.crank, geometry, rpm, "On the crank, the");
        } else if (count == 1 && rpm > 1.0) {
            const auto pulses = pulseFrequencyHz(1, geometry.cycleDegrees, rpm);
            section.lines.push_back({ "One pulse a cycle: " + hertz(pulses) + " (order "
                + number(engineOrder(pulses, rpm), 1) + ") at this speed.", false });
        }
        sections.push_back(std::move(section));
    }

    // Exhaust.
    {
        SoundExplanationSection section { "Exhaust", {} };
        const auto exhaustC = exhaustSpeedOfSoundMps(live ? state.exhaustTemperatureC : geometry.ambientTemperatureC);
        const auto temperatureNote = std::string(" (estimate: plane waves, sound at ") + number(exhaustC, 0)
            + " m/s, the gas at " + number(live ? state.exhaustTemperatureC : geometry.ambientTemperatureC, 0)
            + " C all along the pipe; a pipe's real gas cools toward its end).";
        for (const auto& path : geometry.exhaustPaths) {
            auto head = "Path " + std::to_string(path.pathIndex + 1) + ": " + unitWord(geometry.cycle,
                path.cylinderIds.size()) + " " + joined(path.cylinderIds, ", ") + "; "
                + std::to_string(path.outletCount) + (path.outletCount == 1 ? " outlet" : " outlets");
            if (path.turbocharger >= 0) head += "; drives turbocharger " + std::to_string(path.turbocharger + 1);
            section.lines.push_back({ head + ".", false });
            for (const auto& collector : path.collectors) {
                const auto name = collector.componentId != 0 ? "Collector " + std::to_string(collector.componentId)
                                                             : std::string("The collector");
                section.lines.push_back({ name + " joins " + unitWord(geometry.cycle, collector.pulses.cylinderIds.size())
                    + " " + joined(collector.pulses.cylinderIds, ", ") + " (in firing sequence).", false });
                describePulses(section.lines, collector.pulses, geometry, rpm, "There the");
            }
            if (path.collectors.empty() && path.cylinderIds.size() == 1)
                section.lines.push_back({ "No collector: this " + std::string(unitWord(geometry.cycle, 1))
                    + "'s pulses reach the outlet alone.", false });
            for (const auto length : path.primaryLengthsM)
                section.lines.push_back({ "Port to collector " + metres(length) + ": "
                    + resonancePair(length, exhaustC) + ordersAt(length, exhaustC, rpm) + temperatureNote, true });
            if (path.longestRouteM > 0.0) {
                const auto range = std::abs(path.longestRouteM - path.shortestRouteM) < 0.0005
                    ? metres(path.longestRouteM)
                    : metres(path.shortestRouteM) + " to " + metres(path.longestRouteM);
                section.lines.push_back({ "Port to outlet end " + range + ": "
                    + resonancePair(path.longestRouteM, exhaustC)
                    + (range.find(" to ") != std::string::npos ? " for the longest" : "")
                    + ordersAt(path.longestRouteM, exhaustC, rpm) + temperatureNote, true });
            }
            for (const auto coupling : path.crossoverCouplings)
                section.lines.push_back({ "An X-pipe couples the two sides (cross-coupling " + number(coupling, 2)
                    + "): part of each side's pulses passes to the other's outlet.", false });
            if (path.balancePipeCount > 0)
                section.lines.push_back({ "An H-pipe's balance pipe joins the sides: gas moves between them, "
                    "each side's pulse train stays its own.", false });
            if (path.catalystCount > 0)
                section.lines.push_back({ path.catalystCount == 1 ? std::string("A catalyst substrate sits in the flow.")
                    : std::to_string(path.catalystCount) + " catalyst substrates sit in the flow.", false });
            for (const auto& muffler : path.mufflers) {
                const auto name = muffler.componentId != 0 ? "Muffler " + std::to_string(muffler.componentId)
                                                           : std::string("The muffler");
                if (muffler.packed) {
                    section.lines.push_back({ name + ": a straight-through core in " + number(muffler.packingThicknessMm, 0)
                        + " mm of absorbent packing, " + metres(muffler.lengthM) + " long.", false });
                } else if (muffler.expansionRatio < 1.05) {
                    section.lines.push_back({ name + ": no chamber, the pipe runs straight through.", false });
                } else {
                    section.lines.push_back({ name + ": a chamber " + metres(muffler.lengthM) + " long, "
                        + number(muffler.expansionRatio, 1) + " times its pipe's section. A simple chamber of that "
                        "ratio stops up to " + number(expansionChamberPeakLossDb(muffler.expansionRatio), 1)
                        + " dB near " + hertz(quarterWaveHz(muffler.lengthM, exhaustC))
                        + " and its odd multiples, and nothing near " + hertz(halfWaveHz(muffler.lengthM, exhaustC))
                        + " and its multiples (estimate: textbook plane-wave chamber, no flow, sound at "
                        + number(exhaustC, 0) + " m/s).", true });
                }
            }
            for (const auto& branch : path.sideBranches) {
                const auto tuned = branch.tunedHz > 0.0 ? branch.tunedHz : quarterWaveHz(branch.lengthM, exhaustC);
                section.lines.push_back({ "A closed side branch (" + metres(branch.lengthM) + "): a quarter-wave "
                    "resonator that cancels sound near " + hertz(tuned)
                    + (branch.tunedHz > 0.0 ? " (its authored tuning)." : " (estimate from its length).") , true });
            }
            if (path.activeValveCount > 0) {
                auto text = std::to_string(path.activeValveCount) + " active exhaust valve"
                    + (path.activeValveCount == 1 ? "" : "s");
                if (live && state.exhaustValveCount > 0)
                    text += ", now " + number(state.exhaustValveOpening * 100.0, 0) + " % open";
                section.lines.push_back({ text + ".", false });
            }
        }
        sections.push_back(std::move(section));
    }

    // Forced induction.
    if (geometry.forcedInduction) {
        SoundExplanationSection section { "Forced induction", {} };
        if (geometry.forcedInductionType == ForcedInductionType::turbocharger) {
            section.lines.push_back({ std::to_string(geometry.turbochargerCount) + " turbocharger"
                + (geometry.turbochargerCount == 1 ? "" : "s") + ": the exhaust's pulses drive a turbine before "
                "the outlet.", false });
            const auto units = std::min<std::size_t>(state.turbochargerCount, state.turbochargers.size());
            for (std::size_t unit = 0; live && unit < units; ++unit) {
                const auto shaft = state.turbochargers[unit].shaftSpeedRpm;
                auto text = "Turbocharger " + std::to_string(unit + 1) + " at " + number(shaft, 0) + " rpm";
                if (geometry.compressorBladeCount > 0)
                    text += "; its " + std::to_string(geometry.compressorBladeCount) + " compressor blades pass at "
                        + hertz(shaft / 60.0 * geometry.compressorBladeCount) + " (the whine)";
                section.lines.push_back({ text + ".", false });
            }
            if (live)
                section.lines.push_back({ "Boost " + number(state.boostPressureRatio, 2) + " x ambient; wastegate "
                    + number(state.wastegateOpening * 100.0, 0) + " % open.", false });
            if (live && state.blowOffMassFlowKgPerSecond > 0.0)
                section.lines.push_back({ "The blow-off valve is venting " + number(
                    state.blowOffMassFlowKgPerSecond * 1'000.0, 0) + " g/s.", false });
        } else {
            section.lines.push_back({ "A supercharger, driven from the crank at " + number(
                geometry.superchargerDriveRatio, 2) + " x its speed.", false });
            if (live) {
                const auto shaft = state.forcedInductionShaftSpeedRpm;
                const auto passing = geometry.superchargerLobeCount > 0 ? geometry.superchargerLobeCount
                                                                        : geometry.compressorBladeCount;
                auto text = "Its shaft at " + number(shaft, 0) + " rpm";
                if (passing > 0)
                    text += "; " + std::to_string(passing) + (geometry.superchargerLobeCount > 0 ? " lobes" : " blades")
                        + " pass at " + hertz(shaft / 60.0 * passing) + " (the whine)";
                section.lines.push_back({ text + "; boost " + number(state.boostPressureRatio, 2) + " x ambient.",
                                          false });
            }
        }
        sections.push_back(std::move(section));
    }

    // Intake.
    {
        SoundExplanationSection section { "Intake", {} };
        auto airTemperatureC = geometry.ambientTemperatureC;
        if (live && state.cylinderStateCount > 0) {
            auto sum = 0.0;
            const auto states = std::min(state.cylinderStateCount, state.cylinderStates.size());
            for (std::size_t index = 0; index < states; ++index) sum += state.cylinderStates[index].intakeRunnerTemperatureC;
            airTemperatureC = sum / static_cast<double>(states);
        }
        const auto airC = airSpeedOfSoundMps(airTemperatureC);
        if (geometry.cycle == EngineCycle::twoStroke)
            section.lines.push_back({ geometry.twoStrokeIntake == TwoStrokeIntake::crankcaseReed
                ? "The charge enters the crankcase through a reed block." :
                  "The charge enters through a port the piston skirt uncovers.", false });
        for (const auto& path : geometry.intakePaths) {
            std::string text = geometry.intakePaths.size() > 1
                ? "Path " + std::to_string(path.id) + " (" + unitWord(geometry.cycle, path.cylinderIds.size()) + " "
                    + joined(path.cylinderIds, ", ") + "): " : std::string();
            const auto first = text.empty();
            if (path.individualThrottles) text += first ? "A throttle in each runner" : "a throttle in each runner";
            else if (path.throttleCount > 1) text += std::to_string(path.throttleCount) + " throttle bores";
            else text += first ? "One throttle" : "one throttle";
            if (path.carburettor) text += " (carburetted)";
            text += path.plenumVolumeLitres > 0.0 ? ", a " + number(path.plenumVolumeLitres, 1) + " L plenum" : "";
            if (path.airboxVolumeLitres > 0.0) text += ", a " + number(path.airboxVolumeLitres, 1) + " L airbox";
            else text += path.podFilter ? ", a pod filter on the mouth" : ", a bare mouth";
            if (path.inletDuctLengthM > 0.0) text += ", a " + metres(path.inletDuctLengthM) + " inlet duct";
            section.lines.push_back({ text + ".", false });
            if (geometry.cycle != EngineCycle::twoStroke && path.runnerLengthM > 0.0)
                section.lines.push_back({ "Runners " + metres(path.runnerLengthM) + " x " + number(path.runnerDiameterMm, 0)
                    + " mm: " + resonancePair(path.runnerLengthM, airC) + ordersAt(path.runnerLengthM, airC, rpm)
                    + " (estimate: plane waves, sound at " + number(airC, 0) + " m/s, air at "
                    + number(airTemperatureC, 0) + " C).", true });
        }
        if (live)
            section.lines.push_back({ "Throttle " + number(state.throttle * 100.0, 0) + " %; manifold "
                + number(state.manifoldPressureKpa, 0) + " kPa.", false });
        sections.push_back(std::move(section));
    }

    // Now.
    {
        SoundExplanationSection section { "Now", {} };
        if (!live) {
            section.lines.push_back({ "The engine is stopped: nothing fires, the figures above are its geometry.",
                                      false });
        } else {
            section.lines.push_back({ number(state.rpm, 0) + " rpm, load " + number(state.load * 100.0, 0)
                + " %, " + number(state.cycleAveragedTorqueNm, 0) + " N.m, " + number(state.cycleAveragedPowerKw, 0)
                + " kW; exhaust gas " + number(state.exhaustTemperatureC, 0) + " C.", false });
            if (state.ecuDecelerationFuelCutActive)
                section.lines.push_back({ "Fuel is cut on the overrun: no cylinder fires, the exhaust carries "
                    "pumped air.", false });
            if (state.ecuHardRevLimiterActive || state.ecuSoftRevLimiterActive)
                section.lines.push_back({ "The rev limiter is cutting: missing pulses break the firing pattern.",
                                          false });
            if (state.misfireRate > 0.005)
                section.lines.push_back({ "Misfires: " + number(state.misfireRate * 100.0, 1)
                    + " % of cycles, each a missing pulse.", false });
            if (state.exhaustAfterfireHeatReleaseKw > 0.01 || state.exhaustAfterfireOverrunActive) {
                auto text = std::string("Afterfire: ") + number(state.exhaustAfterfireHeatReleaseKw, 1)
                    + " kW of fuel burning in the exhaust";
                if (state.exhaustAfterfireOverrunActive) text += ", the overrun strategy active";
                section.lines.push_back({ text + ".", false });
            } else {
                section.lines.push_back({ "No afterfire: no fuel is burning in the exhaust.", false });
            }
            if (state.nitrousSpraying) section.lines.push_back({ "Nitrous is spraying.", false });
            if (state.antiLagActive)
                section.lines.push_back({ "Anti-lag is firing into the turbine.", false });
            if (state.engineBrakeCylinders > 0)
                section.lines.push_back({ "The engine brake opens " + std::to_string(state.engineBrakeCylinders)
                    + " exhaust valve(s) near top dead centre: each blowdown is a pulse.", false });
            if (state.vtecEnabled && state.vtecHighCylinderMask != 0U)
                section.lines.push_back({ "VTEC: the high-lift cams are engaged.", false });
        }
        sections.push_back(std::move(section));
    }
    return sections;
}

} // namespace enginelab
