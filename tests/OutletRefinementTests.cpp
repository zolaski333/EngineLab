// The fine outlet mesh: an engine's opt-in `solver.exhaust_outlet_refinement_mm`.
//
// A coarse exhaust cell at the tailpipe lets the outside air's oxygen reach
// the valve at idle: a designed sport 125 idled at 2,074 rpm for 1,300
// (journal 2026-11-02); its idle governor now hides it (journal
// 2026-12-19). With the option, the ducts within the reach of each outlet are
// cut to the network's own CFL length: the time step does not move, only the
// cell count grows, and only near the outlets. Off, the mesh
// is the one every engine had. The engine files and scripts keep the reach,
// a running engine takes it live, and a value out of range is refused.

#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/gasdynamics/ExhaustNetworkLayout.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <enginelab/serialization/YamlEngineSerializer.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

enginelab::EngineConfig catalogueEngine(const std::string& name) {
    const auto catalog = enginelab::loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    for (const auto& entry : catalog.entries)
        if (entry.config.name.find(name) != std::string::npos) return entry.config;
    require(false, name + " is in the catalogue");
    return {};
}

/** The designer's sport 125 single, the engine the trap was found on. */
enginelab::EngineConfig sport125() {
    enginelab::EngineSpec spec;
    spec.name = "Designed sport 125";
    spec.use = enginelab::EngineUse::sportMotorcycle;
    spec.cylinderCount = 1;
    spec.displacementLitres = 0.125;
    const auto designed = enginelab::designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value(), "the sport 125 designs: " + designed.error);
    return *designed.config;
}

/** The exhaust mesh the simulator builds for `config`. */
enginelab::gasdynamics::ExhaustNetworkLayout simulatorMesh(enginelab::EngineConfig config) {
    enginelab::normaliseEngineConfig(config);
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    auto simulator = std::make_unique<enginelab::EngineSimulator>(config, ecu, physics, events, exhaust);
    return simulator->exhaustLayout();
}

/** `mustGain`: a four-stroke's 360 mm cells must gain; a two-stroke's 100 mm
 *  mesh may already be within twice its CFL length at the outlet. */
void checkMesh(const enginelab::EngineConfig& stock, bool mustGain = true) {
    const auto& name = stock.name;
    require(stock.solver.exhaustOutletRefinementMm == 0.0, name + ": the option is off as the engine ships");
    auto refinedConfig = stock;
    refinedConfig.solver.exhaustOutletRefinementMm = enginelab::defaultExhaustOutletRefinementMm;
    const auto coarse = simulatorMesh(stock);
    const auto refined = simulatorMesh(refinedConfig);
    require(coarse.valid() && refined.valid(), name + ": both meshes compile");
    require(coarse.ducts().size() == refined.ducts().size(), name + ": the same ducts");
    require(refined.minimumCflLengthM() == coarse.minimumCflLengthM(),
            name + ": the network's CFL length, its time step, does not move");
    require(!mustGain || refined.totalCellCount() > coarse.totalCellCount(), name + ": the outlet ends gain cells");

    const auto cflM = coarse.minimumCflLengthM();
    auto refinedLengthM = 0.0;
    auto refinedDucts = 0;
    for (std::size_t index = 0; index < refined.ducts().size(); ++index) {
        const auto& before = coarse.ducts()[index];
        const auto& after = refined.ducts()[index];
        require(after.cellCount >= before.cellCount, name + ": no duct is coarsened");
        if (after.cellCount == before.cellCount) continue;
        ++refinedDucts;
        refinedLengthM += after.lengthM;
        const auto cellM = after.lengthM / static_cast<double>(after.cellCount);
        require(cellM >= cflM * (1.0 - 1.0e-12) && cellM < 2.0 * cflM,
                name + ": a refined duct's cells sit between the CFL length and twice it");
    }
    // Every outlet's own duct (or the duct it opens on) is cut, and the cut
    // ends within a duct of the reach: never the whole pipe.
    require((!mustGain || refinedDucts >= 1) && refinedLengthM < 1.5 * static_cast<double>(refined.outlets().size()),
            name + ": only the ducts near the outlets are refined");
    std::cout << name << ": cells " << coarse.totalCellCount() << " -> " << refined.totalCellCount()
              << " over " << refinedLengthM * 1'000.0 << " mm in " << refinedDucts
              << " ducts; CFL length " << cflM * 1'000.0 << " mm\n";
}

void checkLive(const enginelab::EngineConfig& stock) {
    auto config = stock;
    enginelab::normaliseEngineConfig(config);
    enginelab::SimpleEcuModel ecu;
    enginelab::SimplifiedGasolinePhysics physics;
    enginelab::FourStrokeEventGenerator events;
    auto exhaust = enginelab::ExhaustGraph::makeForEngine(config);
    auto simulator = std::make_unique<enginelab::EngineSimulator>(config, ecu, physics, events, exhaust);
    auto edited = config;
    edited.solver.exhaustOutletRefinementMm = enginelab::defaultExhaustOutletRefinementMm;
    auto network = simulator->buildLiveExhaustNetwork(edited);
    require(network != nullptr, stock.name + ": a running engine takes the fine outlet mesh live");
    require(network->layout().totalCellCount() > simulator->exhaustLayout().totalCellCount(),
            stock.name + ": the live network is the refined one");
    require(simulator->replaceExhaustNetwork(network, edited)
                && simulator->config().solver.exhaustOutletRefinementMm == enginelab::defaultExhaustOutletRefinementMm,
            stock.name + ": the running engine now describes the refined exhaust");
}

void checkFiles(const enginelab::EngineConfig& stock) {
    auto config = stock;
    config.solver.exhaustOutletRefinementMm = 250.0;
    const auto check = [&](const enginelab::IEngineSerializer& serializer, const char* name) {
        const auto decoded = serializer.decode(serializer.encode(config));
        require(static_cast<bool>(decoded), std::string(name) + " reads the engine back: " + decoded.error);
        require(decoded.config->solver.exhaustOutletRefinementMm == 250.0,
                std::string(name) + " keeps the outlet refinement's reach");
        require(decoded.unknownKeys.empty(), std::string(name) + " reads every key it wrote");
        const auto stockDecoded = serializer.decode(serializer.encode(stock));
        require(static_cast<bool>(stockDecoded) && stockDecoded.config->solver.exhaustOutletRefinementMm == 0.0,
                std::string(name) + " keeps an engine without it off");
        require(serializer.encode(stock).find("exhaust_outlet_refinement_mm") == std::string::npos
                    && serializer.encode(config).find("exhaust_outlet_refinement_mm") != std::string::npos,
                std::string(name) + " writes the key only when it is set (older files save unchanged)");
    };
    check(enginelab::JsonEngineSerializer {}, "JSON");
    check(enginelab::YamlEngineSerializer {}, "YAML");
    auto negative = stock;
    negative.solver.exhaustOutletRefinementMm = -1.0;
    require(enginelab::validateEngineConfig(negative).has_value(), "a negative reach is refused");
    auto far = stock;
    far.solver.exhaustOutletRefinementMm = 6'000.0;
    require(enginelab::validateEngineConfig(far).has_value(), "a reach past 5 m is refused");
}

} // namespace

int main() {
    const auto k20 = catalogueEngine("K20");
    const auto single = sport125();
    checkMesh(single);
    checkMesh(k20);
    checkMesh(catalogueEngine("RD350"), false);
    checkLive(k20);
    checkFiles(k20);
    std::cout << "EngineLab.OutletRefinement PASS\n";
    return 0;
}
