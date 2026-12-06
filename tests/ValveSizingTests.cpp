// The valve diameter an engine runs when its file writes none, for one to
// four valves a side (ValveSizing.hpp). A third or fourth valve used to keep a
// two-valve side's diameter, so the side's head area grew 1.5 or 2 times
// (review D06, owner's note N15).
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/foundation/CylinderResize.hpp>
#include <enginelab/foundation/ValveSizing.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace enginelab::tests {
namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

constexpr double frameSeconds = 1.0 / 240.0;

struct Rig final {
    explicit Rig(EngineConfig engine)
        : config(std::move(engine)), exhaust(ExhaustGraph::makeForEngine(config)),
          simulator(std::make_unique<EngineSimulator>(config, ecu, physics, events, exhaust)) {}
    EngineConfig config;
    SimpleEcuModel ecu;
    SimplifiedGasolinePhysics physics;
    FourStrokeEventGenerator events;
    ExhaustGraph exhaust;
    std::unique_ptr<EngineSimulator> simulator;
};

[[nodiscard]] EngineConfig withValves(std::uint32_t perSide, double intakeMm, double exhaustMm) {
    static const auto catalogue = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    const auto selected = selectSingleEngineCatalogEntry(catalogue.entries, "K20A");
    require(static_cast<bool>(selected), "the catalogue's K20A");
    auto config = selected.entry->config;
    for (auto& cylinder : config.cylinders) {
        cylinder.intakeValveCount = perSide;
        cylinder.exhaustValveCount = perSide;
        cylinder.intakeValveDiameterMm = intakeMm;
        cylinder.exhaustValveDiameterMm = exhaustMm;
    }
    normaliseEngineConfig(config);
    return config;
}

/** The rule: Heywood's one- and two-valve figures unchanged, and beyond two a
 *  side the two-valve side's head area shared out. */
void ruleFollowsTheCount() {
    // One and two a side are the literals the simulator always ran: every
    // catalogue engine keeps its valves to the last bit.
    require(defaultValveBoreRatio(1, true) == 0.50 && defaultValveBoreRatio(1, false) == 0.41,
            "one valve a side keeps 0.50 / 0.41 of the bore");
    require(defaultValveBoreRatio(2, true) == 0.40 && defaultValveBoreRatio(2, false) == 0.34,
            "two a side keep 0.40 / 0.34 of the bore");
    for (const auto intake : { true, false }) {
        const auto pair = 2.0 * std::pow(defaultValveBoreRatio(2, intake), 2.0);
        for (const std::uint32_t n : { 3U, 4U }) {
            const auto side = n * std::pow(defaultValveBoreRatio(n, intake), 2.0);
            require(std::abs(side - pair) < 1.0e-12, "a side's head area does not grow past two valves");
            require(defaultValveBoreRatio(n, intake) < defaultValveBoreRatio(n - 1, intake),
                    "each valve is smaller the more there are");
        }
    }
    // Two production three-intake heads: VW/Audi 1.8T 20V 26.9 mm on 81 mm,
    // Yamaha YZF-R1 (1998) 23.0 mm on 74 mm.
    const auto three = defaultValveBoreRatio(3, true);
    std::cout << "  three intakes a side: " << three << " of the bore (R1 " << 23.0 / 74.0 << ", 1.8T 20V "
              << 26.9 / 81.0 << ")\n";
    require(three > 23.0 / 74.0 - 0.01 && three < 26.9 / 81.0 + 0.01,
            "three intakes a side sit with the production five-valve heads");
    CylinderConfig cylinder;
    cylinder.boreMm = 86.0;
    cylinder.intakeValveCount = 3;
    cylinder.exhaustValveCount = 4;
    require(intakeValveDiameterMm(cylinder) == defaultValveDiameterMm(86.0, 3, true)
                && exhaustValveDiameterMm(cylinder) == defaultValveDiameterMm(86.0, 4, false),
            "a cylinder with no diameter written runs the rule's");
    cylinder.intakeValveDiameterMm = 30.0;
    require(intakeValveDiameterMm(cylinder) == 30.0, "a written diameter is kept");
}

/** The simulator runs an engine with no diameter written exactly as one with
 *  the rule's diameters written, for three and four valves a side; a
 *  two-valve side's diameter (what it ran before) breathes differently. */
void simulatorRunsTheRule() {
    const auto bore = withValves(2, 0.0, 0.0).cylinders.front().boreMm;
    for (const std::uint32_t n : { 3U, 4U }) {
        const auto share = std::sqrt(2.0 / static_cast<double>(n));
        Rig unwritten(withValves(n, 0.0, 0.0));
        // Written as the rule computes it (bore x ratio), to the last bit.
        Rig written(withValves(n, bore * (0.40 * share), bore * (0.34 * share)));
        Rig pairSized(withValves(n, bore * 0.40, bore * 0.34));
        double torque[3] {};
        bool identical = true;
        bool differs = false;
        // Started, then held at full throttle near 60 % of the redline by a
        // speed-proportional absorber (LiveTuningTests' hold).
        constexpr auto frames = 4 * 240;
        double rpm = 0.0;
        for (auto frame = 0; frame < frames; ++frame) {
            const auto t = frame * frameSeconds;
            EngineControls controls;
            controls.ignitionEnabled = true;
            controls.starterEngaged = t < 1.5;
            controls.throttle = t < 2.0 ? 0.0 : 1.0;
            if (t >= 2.0)
                controls.dynamometerTorqueNm = std::max(0.0, 2.0 * (rpm - 0.6 * unwritten.config.redlineRpm));
            const auto a = unwritten.simulator->step(frameSeconds, controls).state;
            rpm = a.rpm;
            const auto b = written.simulator->step(frameSeconds, controls).state;
            const auto c = pairSized.simulator->step(frameSeconds, controls).state;
            identical = identical && a.rpm == b.rpm && a.crankAngleDegrees == b.crankAngleDegrees
                && a.torqueNm == b.torqueNm;
            differs = differs || a.rpm != c.rpm || a.torqueNm != c.torqueNm;
            if (frame >= frames - 240) {
                torque[0] += a.torqueNm / 240.0;
                torque[1] += b.torqueNm / 240.0;
                torque[2] += c.torqueNm / 240.0;
            }
        }
        std::cout << "  K20A, " << n << " valves a side, none written: last-second torque " << torque[0]
                  << " Nm; rule's written " << torque[1] << "; two-valve diameters " << torque[2] << "\n";
        require(identical, std::to_string(n) + " valves a side with none written run the rule's diameters");
        require(differs, std::to_string(n) + " valves a side: the diameter is felt (the comparison has power)");
    }
}

/** The designer's lift goes with the valve it lifts: a third valve a side is
 *  smaller, so is its lift (L/D held). */
void designerLiftFollowsTheValve() {
    EngineSpec spec;
    spec.name = "Five-valve four";
    spec.use = EngineUse::sportMotorcycle;
    spec.cylinderCount = 4;
    spec.boreMm = 74.0;
    spec.strokeMm = 58.0;
    double lift[2] {};
    for (const std::uint32_t n : { 2U, 3U }) {
        auto each = spec;
        each.overrides["valves_per_side"] = static_cast<double>(n);
        const auto designed = designCatalogueEngine(each, ENGINELAB_CATALOG_ROOT);
        require(designed.config.has_value(), "a " + std::to_string(n) + "-valve side designs: " + designed.error);
        require(designed.config->cylinders.front().intakeValveCount == n, "with its valves");
        lift[n - 2U] = designed.config->camshafts.intakeLiftMm;
    }
    std::cout << "  designed 74 x 58 four: intake lift " << lift[0] << " mm with two a side, " << lift[1]
              << " with three\n";
    require(std::abs(lift[1] / lift[0] - std::sqrt(2.0 / 3.0)) < 1.0e-9,
            "three valves a side lift as their diameter, sqrt(2/3) of two's");
}

} // namespace
} // namespace enginelab::tests

int main() {
    try {
        std::cout << "ValveSizing\n";
        enginelab::tests::ruleFollowsTheCount();
        enginelab::tests::simulatorRunsTheRule();
        enginelab::tests::designerLiftFollowsTheValve();
        std::cout << "ValveSizing: OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
