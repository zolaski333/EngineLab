// An exhaust of two unconnected pipes (PartitionedExhaustNetwork), each fed by
// its own held tank: pipe A is two ducts in line, pipe B a duct, a junction and
// a duct, and the compiled order interleaves them (ducts A0 B0 A1 B1, the
// ports and outlets B before A). Partitioned, each pipe must evolve exactly as
// a network built of that pipe alone, whatever order an executor runs them
// in, and every transfer must come back at its compiled index. Unpartitioned,
// it must be exactly the whole network. A cylinder ported into both pipes
// joins them, and a finite ambient reservoir, which the parts cannot share,
// is refused. A fired cylinder lights the slug waiting in its own pipe only.
#include <enginelab/gasdynamics/PartitionedExhaustNetwork.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <numeric>
#include <string_view>
#include <vector>

namespace {
using namespace enginelab::gasdynamics;
constexpr double ambientPressurePa = 100'000.0;
constexpr double stepSeconds = 100.0e-6;
constexpr std::size_t steps = 300;

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "FAILED: " << message << '\n';
    std::exit(EXIT_FAILURE);
}

[[nodiscard]] CompiledExhaustDuct duct(std::uint32_t id, double lengthM, double boreM,
                                       std::size_t cells) {
    const auto areaM2 = std::numbers::pi * boreM * boreM * 0.25;
    CompiledExhaustDuct result;
    result.nodeId = id;
    result.lengthM = lengthM;
    result.flowAreaM2 = areaM2;
    result.connectionAreaM2 = areaM2;
    result.hydraulicDiameterM = boreM;
    result.volumeM3 = lengthM * areaM2;
    result.cellCount = cells;
    return result;
}

[[nodiscard]] CompiledCylinderPort port(std::uint32_t cylinderId, std::size_t ductIndex,
                                        std::uint32_t nodeId, double boreM) {
    CompiledCylinderPort result;
    result.cylinderId = cylinderId;
    result.networkEndpoint = { ExhaustEndpointType::ductInlet, ductIndex, nodeId };
    result.runnerConnectionAreaM2 = std::numbers::pi * boreM * boreM * 0.25;
    return result;
}

[[nodiscard]] CompiledExhaustOutlet outlet(std::uint32_t id, std::size_t ductIndex,
                                           std::uint32_t nodeId, double boreM) {
    CompiledExhaustOutlet result;
    result.outletNodeId = id;
    result.networkEndpoint = { ExhaustEndpointType::ductOutlet, ductIndex, nodeId };
    result.openingAreaM2 = std::numbers::pi * boreM * boreM * 0.25;
    return result;
}

[[nodiscard]] CompiledExhaustJunction junction() {
    CompiledExhaustJunction result;
    result.nodeId = 15;
    result.volumeM3 = 0.3e-3;
    result.characteristicDiameterM = 0.050;
    return result;
}

[[nodiscard]] CompiledExhaustInterface face(ExhaustEndpoint upstream, ExhaustEndpoint downstream) {
    CompiledExhaustInterface result;
    result.upstream = upstream;
    result.downstream = downstream;
    return result;
}

// Pipe A: ducts 1 and 2 from cylinder 1 to outlet 3. Pipe B: duct 11, the
// junction, duct 12, from cylinder 2 to outlet 13.
[[nodiscard]] CompiledExhaustDuct a0() { return duct(1, 0.20, 0.040, 4); }
[[nodiscard]] CompiledExhaustDuct a1() { return duct(2, 0.45, 0.040, 6); }
[[nodiscard]] CompiledExhaustDuct b0() { return duct(11, 0.30, 0.032, 3); }
[[nodiscard]] CompiledExhaustDuct b1() { return duct(12, 0.50, 0.045, 5); }

[[nodiscard]] ExhaustNetworkLayout wholeLayout(bool sharedCylinder) {
    std::vector<CompiledCylinderPort> ports { port(2, 1, 11, 0.032), port(1, 0, 1, 0.040) };
    // Cylinder 1 also exhausts into pipe B, through a third duct of its own
    // that joins B's junction.
    std::vector<CompiledExhaustDuct> ducts { a0(), b0(), a1(), b1() };
    std::vector<CompiledExhaustInterface> faces {
        face({ ExhaustEndpointType::ductOutlet, 0, 1 }, { ExhaustEndpointType::ductInlet, 2, 2 }),
        face({ ExhaustEndpointType::ductOutlet, 1, 11 }, { ExhaustEndpointType::junction, 0, 15 }),
        face({ ExhaustEndpointType::junction, 0, 15 }, { ExhaustEndpointType::ductInlet, 3, 12 }),
    };
    if (sharedCylinder) {
        ducts.push_back(duct(21, 0.25, 0.030, 3));
        ports.push_back(port(1, 4, 21, 0.030));
        faces.push_back(face({ ExhaustEndpointType::ductOutlet, 4, 21 },
                             { ExhaustEndpointType::junction, 0, 15 }));
    }
    return ExhaustNetworkLayout::assemble(std::move(ducts), { junction() }, std::move(faces),
        std::move(ports), { outlet(13, 3, 12, 0.045), outlet(3, 2, 2, 0.040) });
}

[[nodiscard]] ExhaustNetworkLayout pipeA() {
    return ExhaustNetworkLayout::assemble({ a0(), a1() }, {},
        { face({ ExhaustEndpointType::ductOutlet, 0, 1 }, { ExhaustEndpointType::ductInlet, 1, 2 }) },
        { port(1, 0, 1, 0.040) }, { outlet(3, 1, 2, 0.040) });
}

[[nodiscard]] ExhaustNetworkLayout pipeB() {
    return ExhaustNetworkLayout::assemble({ b0(), b1() }, { junction() },
        { face({ ExhaustEndpointType::ductOutlet, 0, 11 }, { ExhaustEndpointType::junction, 0, 15 }),
          face({ ExhaustEndpointType::junction, 0, 15 }, { ExhaustEndpointType::ductInlet, 1, 12 }) },
        { port(2, 0, 11, 0.032) }, { outlet(13, 1, 12, 0.045) });
}

[[nodiscard]] ExhaustGasNetworkConfig rigConfig() {
    ExhaustGasNetworkConfig config;
    config.initialPressurePa = ambientPressurePa;
    config.initialTemperatureK = 300.0;
    config.dynamicWallHeatTransferEnabled = true;
    config.wallTemperatureK = 300.0;
    config.externalWallHeatTransferWPerM2K = 10.0;
    config.reconstructAcrossInterfaces = true;
    return config;
}

struct Tanks final {
    CylinderValveBoundary one {};
    CylinderValveBoundary two {};
    ConservativeState air {};
};

[[nodiscard]] Tanks tanks(const EulerMixtureModel& model) {
    const auto hot = model.conservativeFromPressureTemperature(160'000.0, 900.0);
    const auto warm = model.conservativeFromPressureTemperature(135'000.0, 700.0);
    const auto air = model.conservativeFromPressureTemperature(ambientPressurePa, 300.0);
    require(hot && warm && air, "the reference states must recover");
    const auto areaM2 = std::numbers::pi * 0.030 * 0.030 * 0.25;
    return { { 1, *hot, 0.5, areaM2, 0.8 }, { 2, *warm, 0.5, areaM2, 0.8 }, *air };
}

[[nodiscard]] bool sameCells(const FiniteVolumeDuct& first, const FiniteVolumeDuct& second) {
    const auto a = first.cells();
    const auto b = second.cells();
    if (a.size() != b.size()) return false;
    for (std::size_t cell = 0; cell < a.size(); ++cell) {
        if (a[cell].momentumDensityKgPerM2S != b[cell].momentumDensityKgPerM2S
            || a[cell].totalEnergyDensityJPerM3 != b[cell].totalEnergyDensityJPerM3
            || a[cell].speciesMassDensityKgPerM3 != b[cell].speciesMassDensityKgPerM3)
            return false;
    }
    return true;
}

[[nodiscard]] double massKg(const ExhaustNetworkInventory& inventory) {
    auto total = 0.0;
    for (const auto species : inventory.speciesMassKg) total += species;
    return total;
}

// Runs indices last to first, as a pool's threads might claim them.
void runBackwards(void*, std::size_t count, ExhaustGasNetwork::ParallelFor::Body body,
                  void* context) noexcept {
    for (std::size_t index = count; index-- > 0;) body(context, index);
}

void partsEvolveAsTheirOwnNetworks(bool throughExecutor) {
    PartitionedExhaustNetwork partitioned;
    require(partitioned.configure(wholeLayout(false), rigConfig(), true), "the pipes must configure");
    require(partitioned.partCount() == 2, "two unconnected pipes are two parts");
    if (throughExecutor) {
        ExhaustGasNetwork::ParallelFor parallelFor;
        parallelFor.run = runBackwards;
        parallelFor.threads = 2;
        partitioned.setParallelFor(parallelFor);
    }
    ExhaustGasNetwork alone[2];
    require(alone[0].configure(pipeA(), rigConfig()) && alone[1].configure(pipeB(), rigConfig()),
        "each pipe must configure alone");
    const auto rig = tanks(partitioned.mixtureModel());
    // Compiled port order: cylinder 2, then cylinder 1.
    const CylinderValveBoundary both[] { rig.two, rig.one };
    const ExhaustAmbientBoundary ambient { rig.air, 1.0, 0.0 };
    auto suppliedKg = 0.0;
    auto releasedKg = 0.0;
    const auto initialKg = massKg(partitioned.inventory());
    for (std::size_t step = 0; step < steps; ++step) {
        const auto whole = partitioned.advance(stepSeconds, both, ambient);
        const auto first = alone[0].advance(stepSeconds, std::span(&rig.one, 1), ambient);
        const auto second = alone[1].advance(stepSeconds, std::span(&rig.two, 1), ambient);
        require(whole.completed && first.completed && second.completed, "every advance must complete");
        require(whole.acceptedSubsteps == std::max(first.acceptedSubsteps, second.acceptedSubsteps),
            "the substeps are the busiest part's");
        const auto exchanges = partitioned.cylinderExchanges();
        require(exchanges.size() == 2 && exchanges[0].cylinderId == 2 && exchanges[1].cylinderId == 1,
            "the exchanges come back in compiled port order");
        require(exchanges[1].totalMassKg() == alone[0].cylinderExchanges()[0].totalMassKg()
                && exchanges[0].totalMassKg() == alone[1].cylinderExchanges()[0].totalMassKg(),
            "each exchange is its pipe's");
        const auto outlets = partitioned.outletSamples();
        require(outlets.size() == 2 && outlets[0].outletNodeId == 13 && outlets[1].outletNodeId == 3
                && outlets[1].massFlowKgPerS == alone[0].outletSamples()[0].massFlowKgPerS
                && outlets[0].massFlowKgPerS == alone[1].outletSamples()[0].massFlowKgPerS,
            "the outlets come back in compiled order, each its pipe's");
        for (const auto& exchange : exchanges) suppliedKg += exchange.totalMassKg();
        for (const auto& sample : outlets)
            for (const auto species : sample.speciesMassKg) releasedKg += species;
    }
    require(sameCells(partitioned.duct(0), alone[0].ducts()[0])
            && sameCells(partitioned.duct(2), alone[0].ducts()[1])
            && sameCells(partitioned.duct(1), alone[1].ducts()[0])
            && sameCells(partitioned.duct(3), alone[1].ducts()[1]),
        "each pipe evolves exactly as a network of its own");
    require(partitioned.junctionState(0).totalEnergyDensityJPerM3
            == alone[1].junctionStates()[0].totalEnergyDensityJPerM3,
        "the junction is pipe B's");
    const auto errorKg = massKg(partitioned.inventory()) - initialKg - suppliedKg + releasedKg;
    require(std::abs(errorKg) < 1.0e-9 * initialKg, "the parts together conserve mass");
    require(suppliedKg > 0.0 && releasedKg > 0.0, "the tanks blow down through the pipes");

    CylinderBoundaryFlowSample samples[2] {};
    CylinderBoundaryFlowSample sampleA {};
    CylinderBoundaryFlowSample sampleB {};
    require(partitioned.sampleCylinderBoundaries(both, samples)
            && alone[0].sampleCylinderBoundaries(std::span(&rig.one, 1), std::span(&sampleA, 1))
            && alone[1].sampleCylinderBoundaries(std::span(&rig.two, 1), std::span(&sampleB, 1)),
        "the valve planes must sample");
    require(samples[1].massFlowKgPerSecond == sampleA.massFlowKgPerSecond
            && samples[0].massFlowKgPerSecond == sampleB.massFlowKgPerSecond,
        "each valve-plane sample is its pipe's, at its compiled index");

    const ExhaustAmbientBoundary finite { rig.air, 1.0, 0.01 };
    require(!partitioned.advance(stepSeconds, both, finite).completed,
        "the parts cannot share a finite reservoir");
}

void unpartitionedIsTheWholeNetwork() {
    PartitionedExhaustNetwork single;
    require(single.configure(wholeLayout(false), rigConfig(), false), "the pipes must configure");
    require(single.partCount() == 1, "unpartitioned is one network");
    ExhaustGasNetwork whole;
    require(whole.configure(wholeLayout(false), rigConfig()), "the whole network must configure");
    const auto rig = tanks(whole.mixtureModel());
    const CylinderValveBoundary both[] { rig.two, rig.one };
    const ExhaustAmbientBoundary ambient { rig.air, 1.0, 0.0 };
    for (std::size_t step = 0; step < steps; ++step) {
        require(single.advance(stepSeconds, both, ambient).completed
                && whole.advance(stepSeconds, both, ambient).completed,
            "every advance must complete");
    }
    for (std::size_t index = 0; index < whole.ducts().size(); ++index)
        require(sameCells(single.duct(index), whole.ducts()[index]),
            "unpartitioned is bit-identical to the whole network");
}

void aSharedCylinderJoinsThePipes() {
    PartitionedExhaustNetwork joined;
    require(joined.configure(wholeLayout(true), rigConfig(), true), "the joined pipes must configure");
    require(joined.partCount() == 1, "a cylinder ported into both pipes makes them one part");
}

// A misfire's slug waits in its primary at 450 K, under the 800 K ignition:
// it does not light by itself, and the fired cycle's exhaust of its own
// cylinder lights it, not another cylinder's (journal 2026-10-25).
void aFiredExhaustLightsTheSlugInItsOwnPipe() {
    auto config = rigConfig();
    config.initialTemperatureK = 450.0;
    // Lean air and fuel vapour for the pockets to burn (phi ~0.5).
    config.initialComposition.massFractions = { 0.216, 0.724, 0.030, 0.030 };
    PartitionedExhaustNetwork network;
    require(network.configure(wholeLayout(false), config, true) && network.partCount() == 2,
        "the pipes must configure as two parts");
    ExhaustFuelReactionConfig reaction;
    reaction.ignitionTemperatureK = 800.0;
    reaction.reactionTimeConstantSeconds = 0.0005;
    reaction.pocketMixingTimeSeconds = 0.040;
    // 1 mg of fuel at phi 0.88 for each cylinder.
    require(network.emitUnburnedPocket(1, 1.0e-6, 4.0e-6, 450.0, reaction)
            && network.emitUnburnedPocket(2, 1.0e-6, 4.0e-6, 450.0, reaction),
        "each cylinder's slug must enter its primary");
    const auto burnFor = [&network, &reaction](std::size_t count) {
        auto releasedJ = 0.0;
        for (std::size_t step = 0; step < count; ++step)
            releasedJ += network.reactUnburnedFuel(stepSeconds, reaction).releasedEnergyJoules;
        return releasedJ;
    };
    require(burnFor(10) < 0.1, "a slug under its ignition temperature must not burn by itself");
    network.igniteUnburnedPockets(1);
    const auto litJ = burnFor(10);
    // One slug: 44 J of fuel, 0.95 of it burning with a 0.5 ms time constant.
    require(litJ > 25.0 && litJ < 44.0,
        "the fired cylinder's exhaust must light and burn its own slug in about a millisecond");
    network.igniteUnburnedPockets(2);
    require(burnFor(10) > 25.0, "the other cylinder's slug waits for its own fired exhaust");
}

// A dual clutch's upshift cuts every other firing: on four cylinders the same
// two, whose charges only their neighbours' exhaust can light. It does so
// through the collector they share, not in another pipe.
void aNeighboursExhaustLightsThroughTheCollector() {
    auto config = rigConfig();
    config.initialTemperatureK = 450.0;
    config.initialComposition.massFractions = { 0.216, 0.724, 0.030, 0.030 };
    ExhaustFuelReactionConfig reaction;
    reaction.ignitionTemperatureK = 800.0;
    reaction.reactionTimeConstantSeconds = 0.0005;
    reaction.pocketMixingTimeSeconds = 0.040;
    const auto joined = ExhaustNetworkLayout::assemble({ b0(), duct(21, 0.25, 0.030, 3), b1() }, { junction() },
        { face({ ExhaustEndpointType::ductOutlet, 0, 11 }, { ExhaustEndpointType::junction, 0, 15 }),
          face({ ExhaustEndpointType::ductOutlet, 1, 21 }, { ExhaustEndpointType::junction, 0, 15 }),
          face({ ExhaustEndpointType::junction, 0, 15 }, { ExhaustEndpointType::ductInlet, 2, 12 }) },
        { port(2, 0, 11, 0.032), port(1, 1, 21, 0.030) }, { outlet(13, 2, 12, 0.045) });
    const auto releasedJ = [&](const ExhaustNetworkLayout& layout, std::size_t parts, bool everywhere) {
        PartitionedExhaustNetwork network;
        require(network.configure(layout, config, true) && network.partCount() == parts,
            "the pipes must configure");
        require(network.emitUnburnedPocket(2, 1.0e-6, 4.0e-6, 450.0, reaction), "the slug must enter its primary");
        network.igniteUnburnedPockets(1, everywhere);
        auto totalJ = 0.0;
        for (std::size_t step = 0; step < 10; ++step)
            totalJ += network.reactUnburnedFuel(stepSeconds, reaction).releasedEnergyJoules;
        return totalJ;
    };
    require(releasedJ(joined, 1, false) < 0.1, "alone, a cylinder's exhaust lights its own primary (control)");
    require(releasedJ(joined, 1, true) > 25.0, "everywhere, it lights its neighbour's slug");
    require(releasedJ(wholeLayout(false), 2, true) < 0.1, "but not one in a pipe it does not join");
}

// The pocket counters say what happened to every pocket the cylinders hand
// over: taken, or refused and why. Cylinder 1 exhausts straight into a
// junction that splits into two tailpipes, so every pocket taken leaves it by
// one of the two on the next reaction call.
void thePocketCountersSayWhatHappened() {
    const ExhaustNetworkLayout layout = ExhaustNetworkLayout::assemble(
        { duct(31, 0.40, 0.040, 4), duct(32, 0.40, 0.040, 4) }, { junction() },
        { face({ ExhaustEndpointType::junction, 0, 15 }, { ExhaustEndpointType::ductInlet, 0, 31 }),
          face({ ExhaustEndpointType::junction, 0, 15 }, { ExhaustEndpointType::ductInlet, 1, 32 }) },
        { [] {
              CompiledCylinderPort result;
              result.cylinderId = 1;
              result.networkEndpoint = { ExhaustEndpointType::junction, 0, 15 };
              result.runnerConnectionAreaM2 = std::numbers::pi * 0.040 * 0.040 * 0.25;
              return result;
          }() },
        { outlet(33, 0, 31, 0.040), outlet(34, 1, 32, 0.040) });
    PartitionedExhaustNetwork network;
    require(network.configure(layout, rigConfig(), true), "the Y must configure");
    require(network.unburnedPocketCounters().splittingJunctions == 1,
        "the Y's junction has two outgoing ducts");
    ExhaustFuelReactionConfig reaction;
    reaction.ignitionTemperatureK = 800.0;
    reaction.pocketMixingTimeSeconds = 0.040;
    // 1 mg of fuel: 4 mg of oxygen is phi 0.88, 0.1 mg is phi 35, 100 mg is
    // phi 0.035.
    require(!network.emitUnburnedPocket(1, 1.0e-6, 1.0e-7, 450.0, reaction)
            && !network.emitUnburnedPocket(1, 1.0e-6, 0.0, 450.0, reaction)
            && !network.emitUnburnedPocket(1, 1.0e-6, 1.0e-4, 450.0, reaction)
            && !network.emitUnburnedPocket(9, 1.0e-6, 4.0e-6, 450.0, reaction)
            && !network.emitUnburnedPocket(1, -1.0e-6, 4.0e-6, 450.0, reaction),
        "a rich, an oxygen-free, a lean, a portless and an invalid pocket are refused");
    auto counters = network.unburnedPocketCounters();
    require(counters.emitted == 0 && counters.rejectedEquivalenceRatio == 3
            && counters.rejectedRich == 2 && counters.rejectedOxygenFree == 1
            && std::abs(counters.rejectedRichEquivalenceRatioSum - 35.1) < 0.5
            && counters.rejectedNoPort == 1 && counters.rejectedInvalid == 1
            && counters.rejectedSlotsFull == 0,
        "each refusal is counted under its own reason");

    const auto slots = ExhaustGasNetwork::unburnedPocketSlots();
    for (std::size_t index = 0; index < slots; ++index)
        require(network.emitUnburnedPocket(1, 1.0e-6, 4.0e-6, 450.0, reaction),
            "a flammable pocket takes a free slot");
    require(!network.emitUnburnedPocket(1, 1.0e-6, 4.0e-6, 450.0, reaction),
        "the pocket after the last slot is refused");
    counters = network.unburnedPocketCounters();
    require(counters.emitted == slots && counters.rejectedSlotsFull == 1
            && network.activeUnburnedPocketCount() == slots,
        "the full slots are counted, and the refused pocket is not carried");

    (void)network.reactUnburnedFuel(stepSeconds, reaction);
    counters = network.unburnedPocketCounters();
    const auto& exits = counters.splitJunctionExitsByBranch;
    require(exits[0] + exits[1] + exits[2] + exits[3] == slots
            && exits[2] == 0 && exits[3] == 0,
        "every pocket leaves the Y by one of its two branches, and is counted");
}

// A pop is a front crossing its pocket (`burnDurationSeconds`): the heat
// grows from nothing, peaks inside the burn and falls, where the first-order
// law starts at its highest power, a pressure step that clicked; and the
// flammable gas around the pocket, hot enough to react, holds no flame of
// its own beside it (journal 2026-12-24).
void aPocketBurnsAsAFrontAndTheCellsDoNot() {
    auto config = rigConfig();
    config.initialTemperatureK = 1'000.0;
    config.initialComposition.massFractions = { 0.216, 0.724, 0.030, 0.030 };
    ExhaustFuelReactionConfig reaction;
    reaction.ignitionTemperatureK = 800.0;
    reaction.reactionTimeConstantSeconds = 0.0005;
    reaction.pocketMixingTimeSeconds = 0.040;
    const auto powers = [&config](const ExhaustFuelReactionConfig& law, bool withPocket) {
        PartitionedExhaustNetwork network;
        require(network.configure(wholeLayout(false), config, true), "the pipes must configure");
        if (withPocket) {
            require(network.emitUnburnedPocket(1, 2.0e-7, 8.0e-7, 450.0, law),
                "the slug must enter its primary");
            network.igniteUnburnedPockets(1);
        }
        std::vector<double> joules;
        for (std::size_t step = 0; step < 60; ++step) {
            const auto burnt = network.reactUnburnedFuel(stepSeconds, law);
            joules.push_back(burnt.releasedEnergyJoules);
            for (std::size_t source = 0; source < burnt.sourceCount; ++source)
                require((burnt.sources[source].lengthM > 0.0) == (law.burnDurationSeconds > 0.0),
                    "a front's source carries the length its gas fills, the cells' none");
        }
        return joules;
    };
    const auto sum = [](const std::vector<double>& values) {
        return std::accumulate(values.begin(), values.end(), 0.0);
    };
    require(sum(powers(reaction, false)) > 10.0,
        "under the first-order law the hot cells burn their own mixture (the check is not vacuous)");
    auto front = reaction;
    front.burnDurationSeconds = 0.003;
    require(sum(powers(front, false)) == 0.0, "under the front law the cells hold no flame");
    const auto pop = powers(front, true);
    const auto peak = static_cast<std::size_t>(
        std::max_element(pop.begin(), pop.end()) - pop.begin());
    // Phi 0.88 stretches the 3 ms by 8 %: 32 steps of 0.1 ms.
    require(sum(pop) > 7.9 && sum(pop) < 8.8, "the pocket burns its 8.8 J at 0.95 efficiency");
    require(pop.front() < 0.01 * pop[peak], "the heat grows from nothing");
    require(peak >= 10 && peak <= 20, "it peaks inside the burn, near 0.45 of it");
    require(pop[40] == 0.0, "and ends with it");
}

} // namespace

int main() {
    partsEvolveAsTheirOwnNetworks(false);
    partsEvolveAsTheirOwnNetworks(true);
    unpartitionedIsTheWholeNetwork();
    aSharedCylinderJoinsThePipes();
    aFiredExhaustLightsTheSlugInItsOwnPipe();
    aPocketBurnsAsAFrontAndTheCellsDoNot();
    aNeighboursExhaustLightsThroughTheCollector();
    thePocketCountersSayWhatHappened();
    std::cout << "PartitionedExhaustNetwork: all checks passed\n";
    return EXIT_SUCCESS;
}
