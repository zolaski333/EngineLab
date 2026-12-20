#include <enginelab/gasdynamics/ExhaustNetworkLayout.hpp>
#include <enginelab/foundation/CatalystMonolithGeometry.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace enginelab::gasdynamics {
namespace {

[[nodiscard]] bool finite(double value) noexcept {
    return std::isfinite(value);
}

[[nodiscard]] double circularArea(double diameterM) noexcept {
    const auto radiusM = 0.5 * diameterM;
    return std::numbers::pi * radiusM * radiusM;
}

[[nodiscard]] bool isJunctionType(ExhaustNodeType type) noexcept {
    return type == ExhaustNodeType::merge
        || type == ExhaustNodeType::splitter
        || type == ExhaustNodeType::crossover;
}

struct ElementReference final {
    bool junction { false };
    std::size_t index { 0 };
};

[[nodiscard]] std::size_t cellsForLength(double lengthM,
                                         double targetCellLengthM,
                                         const ExhaustNetworkDiscretisation& policy) noexcept {
    const auto requested = static_cast<std::size_t>(std::ceil(lengthM / targetCellLengthM));
    return std::clamp(requested, policy.minimumCellsPerDuct,
                      policy.maximumCellsPerDuct);
}

} // namespace

bool ExhaustNetworkDiscretisation::valid() const noexcept {
    return finite(targetCellLengthM) && targetCellLengthM > 0.0
        && finite(minimumResolvedLengthM) && minimumResolvedLengthM > 0.0
        && minimumCellsPerDuct >= 1
        && maximumCellsPerDuct >= minimumCellsPerDuct
        && maximumTotalCells >= minimumCellsPerDuct
        && finite(outletRefinementReachM) && outletRefinementReachM >= 0.0
        && finite(taperedDuctRefinement) && taperedDuctRefinement >= 1.0
        && finite(taperAreaRatio) && taperAreaRatio >= 1.0;
}

ExhaustNetworkLayout ExhaustNetworkLayout::compile(
    const ExhaustGraph& graph,
    ExhaustNetworkDiscretisation discretisation) {
    ExhaustNetworkLayout layout;
    layout.discretisation_ = discretisation;
    if (!discretisation.valid()) {
        layout.diagnostics_.push_back(
            { ExhaustNetworkLayoutIssue::invalidDiscretisation, 0 });
        return layout;
    }

    std::unordered_map<std::uint32_t, const ExhaustNode*> graphNodes;
    graphNodes.reserve(graph.nodes().size());
    for (const auto& node : graph.nodes()) graphNodes.try_emplace(node.id, &node);

    std::unordered_map<std::uint32_t, ElementReference> elements;
    elements.reserve(graph.nodes().size());
    for (const auto& node : graph.nodes()) {
        if (node.type == ExhaustNodeType::port) continue;
        const auto diameterM = std::clamp(node.diameterMm * 0.001, 0.004, 3.0);
        const auto outletDiameterM = node.outletDiameterMm > 0.0
            ? std::clamp(node.outletDiameterMm * 0.001, 0.004, 3.0)
            : diameterM;
        const auto inletConnectionAreaM2 = circularArea(diameterM);
        const auto outletConnectionAreaM2 = circularArea(outletDiameterM);
        const auto connectionAreaM2 = (inletConnectionAreaM2
            + std::sqrt(inletConnectionAreaM2 * outletConnectionAreaM2)
            + outletConnectionAreaM2) / 3.0;
        if (isJunctionType(node.type)) {
            auto volumeM3 = finite(node.volumeLitres) && node.volumeLitres > 0.0
                ? node.volumeLitres * 0.001 : 0.0;
            auto derived = false;
            if (!(volumeM3 > 0.0)) {
                // A branch junction has finite physical extent even when the
                // author did not draw a plenum. One hydraulic diameter is the
                // smallest geometry-based volume that does not invent a tuning
                // frequency or depend on the numerical mesh length. A
                // crossover contains TWO intersecting duct sections, so its
                // compact gas volume is 2*A*d; using the single-duct A*d volume
                // made a four-port X half as large as its own geometry and
                // unnecessarily doubled the global explicit substep rate.
                const auto parallelSections = node.type
                        == ExhaustNodeType::crossover
                    ? 2.0 : 1.0;
                volumeM3 = parallelSections * connectionAreaM2 * diameterM;
                derived = true;
            }
            const auto index = layout.junctions_.size();
            layout.junctions_.push_back({
                node.id,
                node.sourceComponentId,
                node.pathIndex,
                node.type,
                volumeM3,
                diameterM,
                std::max(0.0, node.localLossCoefficient),
                finite(node.lengthMm) && node.lengthMm > 0.0
                    ? node.lengthMm * 0.001 : 0.0,
                derived,
                node.type == ExhaustNodeType::crossover
                    ? std::clamp(node.crossoverCoupling, 0.0, 1.0) : 0.0,
            });
            elements.emplace(node.id, ElementReference { true, index });
            continue;
        }

        auto lengthM = finite(node.lengthMm) ? node.lengthMm * 0.001 : 0.0;
        const auto monolith = node.type == ExhaustNodeType::catalyst
                && finite(node.catalystSubstrateVolumetricHeatCapacityJPerM3K)
                && node.catalystSubstrateVolumetricHeatCapacityJPerM3K
                    >= 100'000.0
            ? catalystMonolithGeometry(node.catalystCellDensityCpsi,
                node.catalystOpenAreaRatio)
            : CatalystMonolithGeometry {};
        const auto requestedVolumeM3 = finite(node.volumeLitres) && node.volumeLitres > 0.0
            ? node.volumeLitres * 0.001 : 0.0;
        const auto perforatedCoreMuffler = node.type == ExhaustNodeType::muffler
            && finite(node.packingFlowResistivityPaSPerM2)
            && node.packingFlowResistivityPaSPerM2 > 0.0
            && finite(node.packingThicknessMm) && node.packingThicknessMm > 0.0
            && finite(node.perforatedOpenAreaRatio)
            && node.perforatedOpenAreaRatio > 0.0;
        auto lengthWasDerived = false;
        if (!(lengthM > 0.0)) {
            // `minimumResolvedLengthM` is a numerical guard against a degenerate
            // zero, NOT a physical scale, and it must not become the length of a
            // real element: the explicit time step is the minimum over cells of
            // dx/(c+|u|), so one 5 mm cell makes EVERY duct in the network
            // substep at its rate.
            //
            // A 1-D element carries resolvable plane-wave physics only down to
            // L ~= 0.853 d, where its half-wave c/(2L) meets its own plane-mode
            // cutoff f_c = 1.8412 c/(2 pi a) -- the same limit, and the same
            // constant, that floors a short silencer body in ExhaustGraph.cpp.
            // Below it the length carries nothing the network can use, so
            // flooring a DERIVED length there is not an approximation.
            //
            // This is the difference between a usable exhaust designer and an
            // unusable one. `defaultComponent` gives an outlet and a splitter no
            // length and no volume, and every network has an outlet, so before
            // this floor EVERY user-authored network fell to 5 mm: measured on
            // the 2JZ and the LS3, 180 mm shipped against 5 mm authored, i.e.
            // x36 solver cost for a geometry the user did not choose.
            constexpr double planeWaveResonantLengthRatio = 0.853;
            lengthM = requestedVolumeM3 > 0.0
                ? requestedVolumeM3 / connectionAreaM2
                : planeWaveResonantLengthRatio * diameterM;
            lengthM = std::max({ lengthM, discretisation.minimumResolvedLengthM,
                                 planeWaveResonantLengthRatio * diameterM });
            lengthWasDerived = true;
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::zeroLengthComponentResolved, node.id });
        }
        auto inletFlowAreaM2 = inletConnectionAreaM2;
        auto outletFlowAreaM2 = outletConnectionAreaM2;
        auto flowAreaM2 = (inletFlowAreaM2
            + std::sqrt(inletFlowAreaM2 * outletFlowAreaM2)
            + outletFlowAreaM2) / 3.0;
        auto areaWasDerivedFromVolume = false;
        if (!perforatedCoreMuffler
            && requestedVolumeM3 > connectionAreaM2 * lengthM * (1.0 + 1.0e-9)) {
            flowAreaM2 = requestedVolumeM3 / lengthM;
            // An explicit chamber volume describes a large internal control
            // section behind its two real connection apertures, not a smooth
            // taper between the apertures.
            inletFlowAreaM2 = flowAreaM2;
            outletFlowAreaM2 = flowAreaM2;
            areaWasDerivedFromVolume = true;
        }
        if (monolith.active) {
            // Homogenise the parallel channels into one duct. Total open area
            // carries volume flow, while one channel's hydraulic diameter sets
            // distributed friction and thermoviscous attenuation. Neither the
            // gas-cell count nor the audio-line count depends on cpsi.
            flowAreaM2 *= monolith.openAreaRatio;
            inletFlowAreaM2 *= monolith.openAreaRatio;
            outletFlowAreaM2 *= monolith.openAreaRatio;
        }
        const auto volumeM3 = flowAreaM2 * lengthM;
        const auto mufflerAnnularVolumeM3 = perforatedCoreMuffler
            ? std::max(0.0, requestedVolumeM3 - volumeM3) : 0.0;
        const auto hydraulicDiameterM = monolith.active
            ? monolith.hydraulicDiameterM
            : 2.0 * std::sqrt(flowAreaM2 / std::numbers::pi);
        const auto index = layout.ducts_.size();
        layout.ducts_.push_back({
            node.id,
            node.sourceComponentId,
            node.pathIndex,
            node.type,
            lengthM,
            flowAreaM2,
            inletFlowAreaM2,
            outletFlowAreaM2,
            connectionAreaM2,
            inletConnectionAreaM2,
            outletConnectionAreaM2,
            hydraulicDiameterM,
            volumeM3,
            std::max(0.0, node.localLossCoefficient),
            std::clamp(node.dischargeCoefficient, 0.02, 1.5),
            0,
            lengthWasDerived,
            areaWasDerivedFromVolume,
            std::max(0.0, node.packingFlowResistivityPaSPerM2),
            std::max(0.0, node.packingThicknessMm) * 0.001,
            std::clamp(node.perforatedOpenAreaRatio, 0.0, 1.0),
            monolith.active,
            monolith.active ? monolith.openAreaRatio : 1.0,
            monolith.active
                ? std::max(0.0,
                    node.catalystSubstrateVolumetricHeatCapacityJPerM3K)
                : 0.0,
            perforatedCoreMuffler,
            mufflerAnnularVolumeM3,
            node.inletValve,
        });
        elements.emplace(node.id, ElementReference { false, index });
    }

    const auto ductTargetM = [&discretisation](const CompiledExhaustDuct& duct,
                                               double targetLengthM) noexcept {
        if (!(discretisation.taperedDuctRefinement > 1.0)) return targetLengthM;
        const auto smaller = std::min(duct.inletFlowAreaM2, duct.outletFlowAreaM2);
        const auto larger = std::max(duct.inletFlowAreaM2, duct.outletFlowAreaM2);
        return smaller > 0.0 && larger > discretisation.taperAreaRatio * smaller
            ? targetLengthM / discretisation.taperedDuctRefinement : targetLengthM;
    };
    const auto assignCellCounts = [&layout, &discretisation, &ductTargetM](double targetLengthM) noexcept {
        auto total = std::size_t { 0 };
        for (auto& duct : layout.ducts_) {
            duct.cellCount = cellsForLength(duct.lengthM, ductTargetM(duct, targetLengthM),
                                            discretisation);
            total += duct.cellCount;
        }
        return total;
    };
    layout.totalCellCount_ = assignCellCounts(discretisation.targetCellLengthM);
    layout.effectiveTargetCellLengthM_ = discretisation.targetCellLengthM;
    if (layout.totalCellCount_ > discretisation.maximumTotalCells) {
        auto coarsenedTarget = discretisation.targetCellLengthM;
        for (std::size_t iteration = 0;
             iteration < 32 && layout.totalCellCount_ > discretisation.maximumTotalCells;
             ++iteration) {
            coarsenedTarget *= 1.35;
            layout.totalCellCount_ = assignCellCounts(coarsenedTarget);
        }
        layout.effectiveTargetCellLengthM_ = coarsenedTarget;
    }
    for (const auto& duct : layout.ducts_)
        if (duct.cellCount == discretisation.maximumCellsPerDuct
            && std::ceil(duct.lengthM / ductTargetM(duct, layout.effectiveTargetCellLengthM_))
                > static_cast<double>(discretisation.maximumCellsPerDuct))
            layout.ductCellCapReached_ = true;
    if (layout.totalCellCount_ > discretisation.maximumTotalCells) {
        layout.diagnostics_.push_back(
            { ExhaustNetworkLayoutIssue::cellBudgetExceeded, 0 });
    }

    const auto endpointFor = [&elements](std::uint32_t nodeId,
                                         bool downstreamEnd) -> std::optional<ExhaustEndpoint> {
        const auto found = elements.find(nodeId);
        if (found == elements.end()) return std::nullopt;
        if (found->second.junction)
            return ExhaustEndpoint {
                ExhaustEndpointType::junction, found->second.index, nodeId };
        return ExhaustEndpoint {
            downstreamEnd ? ExhaustEndpointType::ductOutlet
                          : ExhaustEndpointType::ductInlet,
            found->second.index,
            nodeId,
        };
    };

    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> outgoing;
    outgoing.reserve(graph.nodes().size());
    for (const auto& edge : graph.edges()) outgoing[edge.from].push_back(edge.to);

    for (const auto& edge : graph.edges()) {
        const auto fromNode = graphNodes.find(edge.from);
        const auto toNode = graphNodes.find(edge.to);
        if (fromNode == graphNodes.end() || toNode == graphNodes.end()) {
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::missingGraphNode,
                  fromNode == graphNodes.end() ? edge.from : edge.to });
            continue;
        }
        if (fromNode->second->type == ExhaustNodeType::port) continue;
        const auto upstream = endpointFor(edge.from, true);
        const auto downstream = endpointFor(edge.to, false);
        if (!upstream || !downstream) {
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::unresolvedEndpoint,
                  !upstream ? edge.from : edge.to });
            continue;
        }
        layout.interfaces_.push_back({ *upstream, *downstream,
            edge.fromPort, edge.toPort });
    }

    std::vector<std::uint32_t> cylinderIds;
    std::unordered_set<std::uint32_t> seenCylinderIds;
    for (const auto& route : graph.routes()) {
        if (seenCylinderIds.insert(route.cylinderId).second)
            cylinderIds.push_back(route.cylinderId);
    }
    for (const auto cylinderId : cylinderIds) {
        const auto node = graphNodes.find(cylinderId);
        if (node == graphNodes.end()) {
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::missingCylinderRoute, cylinderId });
            continue;
        }
        auto connectedNodeId = cylinderId;
        if (node->second->type == ExhaustNodeType::port) {
            const auto connections = outgoing.find(cylinderId);
            if (connections == outgoing.end() || connections->second.size() != 1) {
                layout.diagnostics_.push_back(
                    { ExhaustNetworkLayoutIssue::unresolvedEndpoint, cylinderId });
                continue;
            }
            connectedNodeId = connections->second.front();
        }
        const auto endpoint = endpointFor(connectedNodeId, false);
        if (!endpoint) {
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::unresolvedEndpoint, connectedNodeId });
            continue;
        }
        const auto flow = graph.cylinderFlowProperties(cylinderId);
        auto areaM2 = 0.0;
        auto dischargeCoefficient = 1.0;
        auto pathIndex = node->second->pathIndex;
        if (flow.authoredNetwork) {
            areaM2 = flow.inletAreaM2;
            dischargeCoefficient = flow.inletDischargeCoefficient;
            pathIndex = flow.pathIndex;
        } else if (endpoint->type == ExhaustEndpointType::junction) {
            areaM2 = circularArea(
                layout.junctions_[endpoint->elementIndex].characteristicDiameterM);
        } else {
            const auto& duct = layout.ducts_[endpoint->elementIndex];
            areaM2 = endpoint->type == ExhaustEndpointType::ductInlet
                ? duct.inletConnectionAreaM2
                : duct.outletConnectionAreaM2;
        }
        layout.cylinderPorts_.push_back({
            cylinderId,
            pathIndex,
            *endpoint,
            std::max(1.0e-10, areaM2),
            std::clamp(dischargeCoefficient, 0.02, 1.5),
        });
    }

    for (const auto& node : graph.nodes()) {
        if (node.type != ExhaustNodeType::outlet) continue;
        const auto endpoint = endpointFor(node.id, true);
        if (!endpoint) {
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::missingOutlet, node.id });
            continue;
        }
        const auto openingDiameterMm = node.outletDiameterMm > 0.0
            ? node.outletDiameterMm : node.diameterMm;
        auto openingAreaM2 = circularArea(
            std::clamp(openingDiameterMm * 0.001, 0.004, 3.0));
        if (endpoint->type != ExhaustEndpointType::junction) {
            const auto& duct = layout.ducts_[endpoint->elementIndex];
            openingAreaM2 = endpoint->type == ExhaustEndpointType::ductInlet
                ? duct.inletConnectionAreaM2
                : duct.outletConnectionAreaM2;
        }
        layout.outlets_.push_back({
            node.id,
            node.pathIndex,
            *endpoint,
            openingAreaM2,
            std::clamp(node.dischargeCoefficient, 0.02, 1.5),
            node.acousticPositionM,
            node.acousticAxis,
            node.acousticTermination,
            node.sourceComponentId,
        });
    }

    if (discretisation.outletRefinementReachM > 0.0) refineOutletEnds(layout, discretisation);

    const auto fatalDiagnostic = std::any_of(
        layout.diagnostics_.begin(), layout.diagnostics_.end(),
        [](const ExhaustNetworkLayoutDiagnostic& diagnostic) {
            return diagnostic.issue != ExhaustNetworkLayoutIssue::zeroLengthComponentResolved;
        });
    layout.valid_ = !fatalDiagnostic && !layout.ducts_.empty()
        && !layout.cylinderPorts_.empty() && !layout.outlets_.empty()
        && layout.totalCellCount_ <= discretisation.maximumTotalCells;
    return layout;
}

void ExhaustNetworkLayout::refineOutletEnds(ExhaustNetworkLayout& layout,
                                            const ExhaustNetworkDiscretisation& discretisation) {
    // The network's time step is set by its CFL length: a duct cut to it
    // adds cells, never a shorter step. Measured before any duct changes.
    const auto refinedCellM = layout.minimumCflLengthM();
    if (!(refinedCellM > 0.0) || !std::isfinite(refinedCellM)) return;
    for (const auto& outlet : layout.outlets_) {
        auto endpoint = outlet.networkEndpoint;
        auto reachM = 0.0;
        // Upstream from the outlet, duct by duct, to a junction, a cylinder
        // port or the reach; a duct that starts inside the reach is cut whole.
        for (std::size_t guard = 0; guard < layout.ducts_.size()
             && endpoint.type != ExhaustEndpointType::junction
             && endpoint.elementIndex < layout.ducts_.size()
             && reachM < discretisation.outletRefinementReachM; ++guard) {
            auto& duct = layout.ducts_[endpoint.elementIndex];
            const auto refined = std::clamp<std::size_t>(
                static_cast<std::size_t>(std::floor(duct.lengthM / refinedCellM)),
                discretisation.minimumCellsPerDuct, discretisation.maximumCellsPerDuct);
            // The network's cell budget holds: past it the duct keeps its cells.
            if (refined > duct.cellCount
                && layout.totalCellCount_ + (refined - duct.cellCount) <= discretisation.maximumTotalCells) {
                layout.totalCellCount_ += refined - duct.cellCount;
                duct.cellCount = refined;
            }
            reachM += duct.lengthM;
            // The duct's other end, and what is joined to it there.
            const auto otherEnd = endpoint.type == ExhaustEndpointType::ductOutlet
                ? ExhaustEndpointType::ductInlet : ExhaustEndpointType::ductOutlet;
            const auto index = endpoint.elementIndex;
            auto next = std::optional<ExhaustEndpoint> {};
            for (const auto& connection : layout.interfaces_) {
                if (connection.downstream.type == otherEnd && connection.downstream.elementIndex == index)
                    next = connection.upstream;
                else if (connection.upstream.type == otherEnd && connection.upstream.elementIndex == index)
                    next = connection.downstream;
            }
            if (!next) break;
            endpoint = *next;
        }
    }
}

ExhaustNetworkLayout ExhaustNetworkLayout::assemble(
    std::vector<CompiledExhaustDuct> ducts,
    std::vector<CompiledExhaustJunction> junctions,
    std::vector<CompiledExhaustInterface> interfaces,
    std::vector<CompiledCylinderPort> cylinderPorts,
    std::vector<CompiledExhaustOutlet> outlets,
    ExhaustNetworkDiscretisation discretisation) {
    ExhaustNetworkLayout layout;
    layout.discretisation_ = discretisation;
    if (!discretisation.valid()) {
        layout.diagnostics_.push_back(
            { ExhaustNetworkLayoutIssue::invalidDiscretisation, 0 });
        return layout;
    }
    layout.ducts_ = std::move(ducts);
    layout.junctions_ = std::move(junctions);
    layout.interfaces_ = std::move(interfaces);
    layout.cylinderPorts_ = std::move(cylinderPorts);
    layout.outlets_ = std::move(outlets);

    const auto finitePositive = [](double value) {
        return std::isfinite(value) && value > 0.0;
    };
    for (auto& duct : layout.ducts_) {
        // Preserve programmatically assembled legacy layouts. Prior callers
        // populated only the mean flow/connection areas.
        if (!(duct.inletFlowAreaM2 > 0.0))
            duct.inletFlowAreaM2 = duct.flowAreaM2;
        if (!(duct.outletFlowAreaM2 > 0.0))
            duct.outletFlowAreaM2 = duct.flowAreaM2;
        if (!(duct.inletConnectionAreaM2 > 0.0))
            duct.inletConnectionAreaM2 = duct.connectionAreaM2;
        if (!(duct.outletConnectionAreaM2 > 0.0))
            duct.outletConnectionAreaM2 = duct.connectionAreaM2;
        if (!finitePositive(duct.lengthM) || !finitePositive(duct.flowAreaM2)
            || !finitePositive(duct.inletFlowAreaM2)
            || !finitePositive(duct.outletFlowAreaM2)
            || !finitePositive(duct.connectionAreaM2)
            || !finitePositive(duct.inletConnectionAreaM2)
            || !finitePositive(duct.outletConnectionAreaM2)
            || !finitePositive(duct.hydraulicDiameterM)
            || !(duct.lossCoefficient >= 0.0) || !std::isfinite(duct.lossCoefficient)
            || duct.cellCount < 1
            || duct.cellCount > discretisation.maximumCellsPerDuct) {
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::unresolvedEndpoint, duct.nodeId });
        }
        layout.totalCellCount_ += duct.cellCount;
    }
    for (const auto& junction : layout.junctions_) {
        if (!finitePositive(junction.volumeM3)
            || !finitePositive(junction.characteristicDiameterM)) {
            layout.diagnostics_.push_back(
                { ExhaustNetworkLayoutIssue::unresolvedEndpoint, junction.nodeId });
        }
    }
    if (layout.totalCellCount_ > discretisation.maximumTotalCells) {
        layout.diagnostics_.push_back(
            { ExhaustNetworkLayoutIssue::cellBudgetExceeded, 0 });
    }

    // Exact face coverage: every duct face is claimed exactly once, and every
    // element sits at the face orientation whose flux sign `evaluateStage`
    // actually applies (see the header comment).
    std::vector<std::uint8_t> inletClaims(layout.ducts_.size(), 0);
    std::vector<std::uint8_t> outletClaims(layout.ducts_.size(), 0);
    const auto endpointInRange = [&layout](const ExhaustEndpoint& endpoint) {
        return endpoint.type == ExhaustEndpointType::junction
            ? endpoint.elementIndex < layout.junctions_.size()
            : endpoint.elementIndex < layout.ducts_.size();
    };
    const auto claim = [&](const ExhaustEndpoint& endpoint) {
        if (endpoint.type == ExhaustEndpointType::junction) return true;
        auto& claims = endpoint.type == ExhaustEndpointType::ductInlet
            ? inletClaims[endpoint.elementIndex]
            : outletClaims[endpoint.elementIndex];
        ++claims;
        return claims == 1;
    };
    const auto reject = [&layout](std::uint32_t nodeId) {
        layout.diagnostics_.push_back(
            { ExhaustNetworkLayoutIssue::unresolvedEndpoint, nodeId });
    };
    for (const auto& connection : layout.interfaces_) {
        if (!endpointInRange(connection.upstream)
            || !endpointInRange(connection.downstream)
            || connection.upstream.type == ExhaustEndpointType::ductInlet
            || connection.downstream.type == ExhaustEndpointType::ductOutlet
            // A restriction meets a duct on at least one side.
            || (connection.restriction
                && connection.upstream.type == ExhaustEndpointType::junction
                && connection.downstream.type == ExhaustEndpointType::junction)
            || !claim(connection.upstream) || !claim(connection.downstream))
            reject(connection.upstream.nodeId);
    }
    for (const auto& port : layout.cylinderPorts_) {
        if (!endpointInRange(port.networkEndpoint)
            || port.networkEndpoint.type == ExhaustEndpointType::ductOutlet
            || !finitePositive(port.runnerConnectionAreaM2)
            || !(port.dischargeCoefficient > 0.0)
            || !claim(port.networkEndpoint))
            reject(port.cylinderId);
    }
    for (const auto& outlet : layout.outlets_) {
        if (!endpointInRange(outlet.networkEndpoint)
            || outlet.networkEndpoint.type == ExhaustEndpointType::ductInlet
            || !finitePositive(outlet.openingAreaM2)
            || !(outlet.dischargeCoefficient > 0.0)
            || !claim(outlet.networkEndpoint))
            reject(outlet.outletNodeId);
    }
    for (std::size_t index = 0; index < layout.ducts_.size(); ++index) {
        if (inletClaims[index] != 1 || outletClaims[index] != 1)
            reject(layout.ducts_[index].nodeId);
    }

    layout.valid_ = layout.diagnostics_.empty() && !layout.ducts_.empty()
        && !layout.cylinderPorts_.empty() && !layout.outlets_.empty();
    return layout;
}

double ExhaustNetworkLayout::minimumCellLengthM() const noexcept {
    auto shortest = 0.0;
    for (const auto& duct : ducts_) {
        if (duct.cellCount == 0 || !(duct.lengthM > 0.0)) continue;
        const auto cellLengthM =
            duct.lengthM / static_cast<double>(duct.cellCount);
        if (shortest == 0.0 || cellLengthM < shortest) shortest = cellLengthM;
    }
    return shortest;
}

double ExhaustNetworkLayout::minimumCflLengthM() const noexcept {
    auto shortest = minimumCellLengthM();
    std::vector<double> junctionPortAreaSums(junctions_.size(), 0.0);
    const auto endpointArea = [this](const ExhaustEndpoint& endpoint) noexcept {
        if (endpoint.type == ExhaustEndpointType::junction) {
            return circularArea(
                junctions_[endpoint.elementIndex].characteristicDiameterM);
        }
        const auto& duct = ducts_[endpoint.elementIndex];
        return endpoint.type == ExhaustEndpointType::ductInlet
            ? std::min(duct.inletConnectionAreaM2, duct.inletFlowAreaM2)
            : std::min(duct.outletConnectionAreaM2, duct.outletFlowAreaM2);
    };
    for (const auto& connection : interfaces_) {
        const auto area = std::min(endpointArea(connection.upstream),
            endpointArea(connection.downstream));
        if (connection.upstream.type == ExhaustEndpointType::junction)
            junctionPortAreaSums[connection.upstream.elementIndex] += area;
        if (connection.downstream.type == ExhaustEndpointType::junction)
            junctionPortAreaSums[connection.downstream.elementIndex] += area;
    }
    for (const auto& port : cylinderPorts_) {
        if (port.networkEndpoint.type != ExhaustEndpointType::junction)
            continue;
        junctionPortAreaSums[port.networkEndpoint.elementIndex] += std::min(
            port.runnerConnectionAreaM2, endpointArea(port.networkEndpoint));
    }
    for (const auto& outlet : outlets_) {
        if (outlet.networkEndpoint.type != ExhaustEndpointType::junction)
            continue;
        junctionPortAreaSums[outlet.networkEndpoint.elementIndex] += std::min(
            outlet.openingAreaM2, endpointArea(outlet.networkEndpoint));
    }
    for (std::size_t index = 0; index < junctions_.size(); ++index) {
        if (!(junctionPortAreaSums[index] > 0.0)) continue;
        // ExhaustGasNetwork's junction bound, 2 C V / sum(A (|u| + c)): a
        // duct cell's C dx / (|u| + c) with dx = 2 V / sum(A).
        const auto characteristicLengthM = 2.0 * junctions_[index].volumeM3
            / junctionPortAreaSums[index];
        if (characteristicLengthM > 0.0
            && (shortest == 0.0 || characteristicLengthM < shortest))
            shortest = characteristicLengthM;
    }
    return shortest;
}

namespace {

[[nodiscard]] bool sameEndpoint(const ExhaustEndpoint& left,
                                const ExhaustEndpoint& right) noexcept {
    return left.type == right.type && left.elementIndex == right.elementIndex
        && left.nodeId == right.nodeId;
}

} // namespace

bool ExhaustNetworkLayout::sameTopology(
    const ExhaustNetworkLayout& other) const noexcept {
    if (!valid_ || !other.valid_ || ducts_.size() != other.ducts_.size()
        || junctions_.size() != other.junctions_.size()
        || interfaces_.size() != other.interfaces_.size()
        || cylinderPorts_.size() != other.cylinderPorts_.size()
        || outlets_.size() != other.outlets_.size())
        return false;
    for (std::size_t index = 0; index < ducts_.size(); ++index) {
        const auto& left = ducts_[index];
        const auto& right = other.ducts_[index];
        if (left.nodeId != right.nodeId
            || left.sourceComponentId != right.sourceComponentId
            || left.pathIndex != right.pathIndex
            || left.sourceType != right.sourceType)
            return false;
    }
    for (std::size_t index = 0; index < junctions_.size(); ++index) {
        const auto& left = junctions_[index];
        const auto& right = other.junctions_[index];
        if (left.nodeId != right.nodeId
            || left.sourceComponentId != right.sourceComponentId
            || left.pathIndex != right.pathIndex
            || left.sourceType != right.sourceType)
            return false;
    }
    for (std::size_t index = 0; index < ducts_.size(); ++index)
        if (ducts_[index].inletValve != other.ducts_[index].inletValve) return false;
    for (std::size_t index = 0; index < interfaces_.size(); ++index) {
        const auto& left = interfaces_[index];
        const auto& right = other.interfaces_[index];
        if (!sameEndpoint(left.upstream, right.upstream)
            || !sameEndpoint(left.downstream, right.downstream)
            || left.upstreamPort != right.upstreamPort
            || left.downstreamPort != right.downstreamPort
            || left.restriction != right.restriction)
            return false;
    }
    for (std::size_t index = 0; index < cylinderPorts_.size(); ++index) {
        const auto& left = cylinderPorts_[index];
        const auto& right = other.cylinderPorts_[index];
        if (left.cylinderId != right.cylinderId || left.pathIndex != right.pathIndex
            || !sameEndpoint(left.networkEndpoint, right.networkEndpoint))
            return false;
    }
    for (std::size_t index = 0; index < outlets_.size(); ++index) {
        const auto& left = outlets_[index];
        const auto& right = other.outlets_[index];
        if (left.outletNodeId != right.outletNodeId || left.pathIndex != right.pathIndex
            || !sameEndpoint(left.networkEndpoint, right.networkEndpoint))
            return false;
    }
    return true;
}

std::vector<std::size_t> exhaustValveInterfaces(const ExhaustNetworkLayout& layout) {
    std::vector<std::size_t> result;
    for (std::size_t index = 0; index < layout.interfaces().size(); ++index) {
        const auto& connection = layout.interfaces()[index];
        if (connection.restriction
            || connection.downstream.type != ExhaustEndpointType::ductInlet
            || connection.downstream.elementIndex >= layout.ducts().size()
            || !layout.ducts()[connection.downstream.elementIndex].inletValve
            || connection.upstream.nodeId == connection.downstream.nodeId)
            continue;
        result.push_back(index);
    }
    return result;
}

std::vector<double> exhaustOutletShares(const ExhaustNetworkLayout& layout) {
    const auto ductCount = layout.ducts().size();
    const auto count = ductCount + layout.junctions().size();
    const auto outletCount = layout.outlets().size();
    std::vector<double> shares(count * outletCount, 0.0);
    if (outletCount == 0 || count == 0) return shares;
    const auto elementOf = [ductCount](const ExhaustEndpoint& endpoint) noexcept {
        return endpoint.type == ExhaustEndpointType::junction ? ductCount + endpoint.elementIndex
                                                              : endpoint.elementIndex;
    };
    // A linear resistance network of the mean flow: an element resists by
    // its length over its area squared, an interface joins two element
    // centres, an outlet grounds its element's end at ambient, and every
    // cylinder port injects the same flow. Its potentials give each face's
    // mean flow and direction: a balance pipe between two like banks (an H)
    // carries none, a well-mixed crossover (an X) shares both banks out.
    std::vector<double> resistance(count, 0.0);
    for (std::size_t d = 0; d < ductCount; ++d) {
        const auto& duct = layout.ducts()[d];
        const auto area = std::max(duct.flowAreaM2, 1.0e-8);
        resistance[d] = std::max(duct.lengthM, 1.0e-4) / (area * area);
    }
    for (std::size_t j = 0; j < layout.junctions().size(); ++j) {
        const auto diameter = std::max(layout.junctions()[j].characteristicDiameterM, 1.0e-3);
        const auto area = circularArea(diameter);
        resistance[ductCount + j] = diameter / (area * area);
    }
    struct Edge final {
        std::size_t from {};
        std::size_t to {};
        double conductance {};
    };
    std::vector<Edge> edges;
    for (const auto& connection : layout.interfaces()) {
        const auto from = elementOf(connection.upstream);
        const auto to = elementOf(connection.downstream);
        if (from >= count || to >= count || from == to) continue;
        edges.push_back({ from, to, 1.0 / (0.5 * resistance[from] + 0.5 * resistance[to]) });
    }
    std::vector<double> grounding(count, 0.0);
    std::vector<std::vector<std::pair<std::size_t, double>>> outletsOf(count);
    for (std::size_t o = 0; o < outletCount; ++o) {
        const auto element = elementOf(layout.outlets()[o].networkEndpoint);
        if (element >= count) continue;
        const auto conductance = 1.0 / (0.5 * resistance[element]);
        grounding[element] += conductance;
        outletsOf[element].emplace_back(o, conductance);
    }
    // Solve G p = q densely (a few hundred elements at most, once a build).
    std::vector<double> matrix(count * count, 0.0);
    std::vector<double> potential(count, 0.0);
    auto largest = 0.0;
    for (const auto& edge : edges) largest = std::max(largest, edge.conductance);
    for (const auto g : grounding) largest = std::max(largest, g);
    // A part no outlet drains (none is compiled) stays solvable.
    const auto leak = 1.0e-12 * std::max(largest, 1.0e-30);
    for (std::size_t e = 0; e < count; ++e) matrix[e * count + e] = grounding[e] + leak;
    for (const auto& edge : edges) {
        matrix[edge.from * count + edge.from] += edge.conductance;
        matrix[edge.to * count + edge.to] += edge.conductance;
        matrix[edge.from * count + edge.to] -= edge.conductance;
        matrix[edge.to * count + edge.from] -= edge.conductance;
    }
    for (const auto& port : layout.cylinderPorts()) {
        const auto element = elementOf(port.networkEndpoint);
        if (element < count) potential[element] += 1.0;
    }
    for (std::size_t column = 0; column < count; ++column) {
        auto pivot = column;
        for (std::size_t r = column + 1; r < count; ++r)
            if (std::abs(matrix[r * count + column]) > std::abs(matrix[pivot * count + column])) pivot = r;
        if (pivot != column) {
            for (std::size_t c = 0; c < count; ++c) std::swap(matrix[column * count + c], matrix[pivot * count + c]);
            std::swap(potential[column], potential[pivot]);
        }
        const auto diagonal = matrix[column * count + column];
        if (std::abs(diagonal) < 1.0e-300) continue;
        for (std::size_t r = column + 1; r < count; ++r) {
            const auto factor = matrix[r * count + column] / diagonal;
            if (factor == 0.0) continue;
            for (std::size_t c = column; c < count; ++c) matrix[r * count + c] -= factor * matrix[column * count + c];
            potential[r] -= factor * potential[column];
        }
    }
    for (std::size_t row = count; row-- > 0;) {
        auto sum = potential[row];
        for (std::size_t c = row + 1; c < count; ++c) sum -= matrix[row * count + c] * potential[c];
        const auto diagonal = matrix[row * count + row];
        potential[row] = std::abs(diagonal) < 1.0e-300 ? 0.0 : sum / diagonal;
    }
    // Each element's outflow, face by face; a flow under 1e-9 of the
    // engine's total is none (the balance pipe of a symmetric H).
    const auto total = static_cast<double>(std::max<std::size_t>(1, layout.cylinderPorts().size()));
    std::vector<std::vector<std::pair<std::size_t, double>>> outflows(count);
    for (const auto& edge : edges) {
        const auto flow = edge.conductance * (potential[edge.from] - potential[edge.to]);
        if (flow > 1.0e-9 * total) outflows[edge.from].emplace_back(edge.to, flow);
        else if (flow < -1.0e-9 * total) outflows[edge.to].emplace_back(edge.from, -flow);
    }
    // Downstream first: the flow runs down the potential, so an element's
    // targets are solved before it.
    std::vector<std::size_t> order(count);
    for (std::size_t e = 0; e < count; ++e) order[e] = e;
    std::sort(order.begin(), order.end(), [&potential](std::size_t a, std::size_t b) {
        return potential[a] < potential[b];
    });
    for (const auto element : order) {
        auto out = 0.0;
        for (const auto& [outlet, conductance] : outletsOf[element]) out += conductance * std::max(0.0, potential[element]);
        for (const auto& flow : outflows[element]) out += flow.second;
        if (!(out > 1.0e-9 * total)) continue;
        const auto row = element * outletCount;
        for (const auto& [outlet, conductance] : outletsOf[element])
            shares[row + outlet] += conductance * std::max(0.0, potential[element]) / out;
        for (const auto& [target, flow] : outflows[element])
            for (std::size_t o = 0; o < outletCount; ++o)
                shares[row + o] += flow / out * shares[target * outletCount + o];
    }
    return shares;
}

bool ExhaustNetworkLayout::makeRestriction(std::size_t interfaceIndex) noexcept {
    if (interfaceIndex >= interfaces_.size()) return false;
    auto& connection = interfaces_[interfaceIndex];
    if (connection.upstream.type == ExhaustEndpointType::junction
        && connection.downstream.type == ExhaustEndpointType::junction)
        return false;
    connection.restriction = true;
    return true;
}

} // namespace enginelab::gasdynamics
