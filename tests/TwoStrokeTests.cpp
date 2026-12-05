// Two-stroke engines: the piston uncovers the ports, the crankcase pumps the
// charge through a reed, and the catalogue twin runs at its maker's figures.

#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/foundation/TwoStrokePorts.hpp>
#include <enginelab/foundation/TwoStrokeScavenging.hpp>
#include <enginelab/gasdynamics/FiniteVolumeDuct.hpp>
#include <enginelab/physics/CarburettorModel.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/serialization/JsonEngineSerializer.hpp>
#include <enginelab/serialization/YamlEngineSerializer.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace enginelab;
constexpr double frameSeconds = 1.0 / 240.0;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
    std::cout << "ok: " << message << '\n';
}

[[nodiscard]] EngineConfig catalogueTwoStroke() {
    static const auto catalogue = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    const auto selected = selectSingleEngineCatalogEntry(catalogue.entries, "RD350LC");
    require(static_cast<bool>(selected), "the catalogue has the RD350LC-like twin");
    auto config = selected.entry->config;
    normaliseEngineConfig(config);
    return config;
}

struct Rig final {
    explicit Rig(EngineConfig engine, EngineSimulatorOptions options = {})
        : config(std::move(engine)), exhaust(ExhaustGraph::makeForEngine(config)),
          simulator(std::make_unique<EngineSimulator>(config, ecu, physics, events, exhaust, std::move(options))) {}
    EngineConfig config;
    SimpleEcuModel ecu;
    SimplifiedGasolinePhysics physics;
    FourStrokeEventGenerator events;
    ExhaustGraph exhaust;
    std::unique_ptr<EngineSimulator> simulator;
};

void portsFollowThePiston() {
    CylinderConfig cylinder;
    cylinder.boreMm = 64.0;
    cylinder.strokeMm = 54.0;
    cylinder.connectingRodMm = 110.0;
    require(pistonTravelMm(54.0, 110.0, 0.0) == 0.0 && std::abs(pistonTravelMm(54.0, 110.0, 180.0) - 54.0) < 1.0e-9,
        "the piston travels the stroke from top to bottom dead centre");
    require(portOpenAreaMm2(cylinder, 82.0, 41.6, 0.72, 81.0) == 0.0, "the exhaust port is shut before it opens");
    const auto bottom = portOpenAreaMm2(cylinder, 82.0, 41.6, 0.72, 180.0);
    require(bottom > 0.0 && portOpenAreaMm2(cylinder, 82.0, 41.6, 0.72, 120.0) < bottom,
        "and opens wider down to bottom dead centre");
    require(std::abs(portOpenAreaMm2(cylinder, 82.0, 41.6, 0.72, 150.0)
                     - portOpenAreaMm2(cylinder, 82.0, 41.6, 0.72, 210.0)) < 1.0e-9,
        "symmetrically about it");
    require(portOpenAreaMm2(cylinder, 82.0, 41.6, 0.72, 279.0) == 0.0, "and is shut again past 278 degrees");
    const auto top = crankcaseVolumeLitres(cylinder, 1.35, 0.0);
    const auto bottomVolume = crankcaseVolumeLitres(cylinder, 1.35, 180.0);
    require(std::abs(top / bottomVolume - 1.35) < 1.0e-9, "the crankcase compresses by its ratio");
}

void configurationIsChecked() {
    auto config = catalogueTwoStroke();
    require(config.cycle == EngineCycle::twoStroke && !validateEngineConfig(config), "the catalogue twin is valid");
    require(config.intakePaths.size() == 2, "each cylinder has its own crankcase circuit");
    auto diesel = config;
    diesel.fuel = FuelType::diesel;
    require(validateEngineConfig(diesel).has_value(), "a two-stroke diesel is refused");
    auto late = config;
    late.twoStroke.transferPortOpenDegrees = late.twoStroke.exhaustPortOpenDegrees;
    require(validateEngineConfig(late).has_value(), "transfers opening with the exhaust are refused");
    auto injection = config;
    injection.injection.endAngleDegrees = 400.0;
    require(validateEngineConfig(injection).has_value(), "an injection angle past the 360-degree cycle is refused");
}

/** A file that leaves out the crank offsets spaces the cylinders evenly over
 *  the engine's own cycle: 180 degrees apart for a two-stroke twin, not 360,
 *  where both would fire together. */
void missingCrankOffsetsFollowTheCycle() {
    const auto config = catalogueTwoStroke();
    const auto withoutOffsets = [](std::string text) {
        for (auto at = text.find("crank_offset_deg"); at != std::string::npos;
             at = text.find("crank_offset_deg", at + 1))
            text.replace(at, 16, "unread_offset_d");
        return text;
    };
    const JsonEngineSerializer json;
    const YamlEngineSerializer yaml;
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        const auto decoded = serializer->decode(withoutOffsets(serializer->encode(config)));
        require(decoded && decoded.config->cylinders.size() == 2, "a file without crank offsets decodes");
        const auto apart = std::fmod(std::abs(decoded.config->cylinders[1].crankOffsetDegrees
            - decoded.config->cylinders[0].crankOffsetDegrees), 360.0);
        require(std::abs(apart - 180.0) < 1.0e-9, "without crank offsets, the twin's cylinders are 180 degrees apart");
    }
}

/** Every two-stroke field a file holds comes back as written, in both
 *  formats, and a width left at zero stays zero in the file -- the derived
 *  width (0.65 / 1.30 / 0.70 x bore) is computed at run time, never frozen
 *  into the file, so a bore change still moves it (audit 2026-11-24). */
void everyTwoStrokeFieldSurvivesAFile() {
    auto config = catalogueTwoStroke();
    auto& t = config.twoStroke;
    t.intake = TwoStrokeIntake::cylinderPort;
    t.intakePortOpenDegreesBtdc = 71.5;
    t.intakePortWidthMm = 38.25;
    t.intakePortReed = false;
    t.exhaustPortOpenDegrees = 94.5;
    t.transferPortOpenDegrees = 121.25;
    t.exhaustPortWidthMm = 44.5;
    t.transferPortWidthMm = 81.75;
    t.portDischargeCoefficient = 0.685;
    t.crankcaseCompressionRatio = 1.4125;
    t.scavengeLoopLengthRatio = 1.65;
    t.powerValveClosedExhaustPortOpenDegrees = 101.0;
    t.powerValveOpeningStartRpm = 6'250.0;
    t.powerValveFullyOpenRpm = 8'125.0;
    require(!validateEngineConfig(config), "the edited two-stroke is valid");
    const JsonEngineSerializer json;
    const YamlEngineSerializer yaml;
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        const auto decoded = serializer->decode(serializer->encode(config));
        require(static_cast<bool>(decoded), "the edited two-stroke decodes");
        const auto& d = decoded.config->twoStroke;
        require(d.intake == t.intake && d.intakePortOpenDegreesBtdc == t.intakePortOpenDegreesBtdc
                && d.intakePortWidthMm == t.intakePortWidthMm && d.intakePortReed == t.intakePortReed
                && d.exhaustPortOpenDegrees == t.exhaustPortOpenDegrees
                && d.transferPortOpenDegrees == t.transferPortOpenDegrees
                && d.exhaustPortWidthMm == t.exhaustPortWidthMm
                && d.transferPortWidthMm == t.transferPortWidthMm
                && d.portDischargeCoefficient == t.portDischargeCoefficient
                && d.crankcaseCompressionRatio == t.crankcaseCompressionRatio
                && d.scavengeLoopLengthRatio == t.scavengeLoopLengthRatio
                && d.powerValveClosedExhaustPortOpenDegrees == t.powerValveClosedExhaustPortOpenDegrees
                && d.powerValveOpeningStartRpm == t.powerValveOpeningStartRpm
                && d.powerValveFullyOpenRpm == t.powerValveFullyOpenRpm,
            "every two-stroke field comes back as written");
    }
    // Reed petals (ReedValve.hpp), on a port that keeps its reed.
    t.intakePortReed = true;
    t.reed = { 3, 31.5, 22.25, 0.35, 21.5, 1'875.0, 0.075, 7.25, 1'450.5, 0.615 };
    require(!validateEngineConfig(config), "the two-stroke with petals is valid");
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        const auto decoded = serializer->decode(serializer->encode(config));
        require(static_cast<bool>(decoded), "the two-stroke with petals decodes");
        const auto& r = decoded.config->twoStroke.reed;
        require(r.petalCount == t.reed.petalCount && r.freeLengthMm == t.reed.freeLengthMm
                && r.widthMm == t.reed.widthMm && r.thicknessMm == t.reed.thicknessMm
                && r.youngsModulusGpa == t.reed.youngsModulusGpa
                && r.densityKgPerM3 == t.reed.densityKgPerM3 && r.dampingRatio == t.reed.dampingRatio
                && r.stopLiftMm == t.reed.stopLiftMm && r.windowAreaMm2 == t.reed.windowAreaMm2
                && r.dischargeCoefficient == t.reed.dischargeCoefficient,
            "every reed petal field comes back as written");
    }
    // The inlet tract, on those petals.
    t.inletTractLengthMm = 137.5;
    t.inletTractDiameterMm = 28.25;
    t.inletTractSlideFromReedMm = 61.5;
    require(!validateEngineConfig(config), "the two-stroke with an inlet tract is valid");
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        const auto decoded = serializer->decode(serializer->encode(config));
        require(static_cast<bool>(decoded), "the two-stroke with an inlet tract decodes");
        const auto& d = decoded.config->twoStroke;
        require(d.inletTractLengthMm == t.inletTractLengthMm && d.inletTractDiameterMm == t.inletTractDiameterMm
                && d.inletTractSlideFromReedMm == t.inletTractSlideFromReedMm,
            "every inlet tract field comes back as written");
    }
    // A measured scavenging curve (Blair's YAM14, Fig. 3.16), on that tract;
    // without one the file carries no key and the front race stays.
    require(!t.scavengeCurve.enabled, "the front race is the default");
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        require(serializer->encode(config).find("scavenge_curve") == std::string::npos,
            "a front-race file carries no scavenging curve");
    }
    t.scavengeCurve = { true, 2.9204e-2, -1.0508, -0.34226 };
    require(!validateEngineConfig(config), "the two-stroke with a scavenging curve is valid");
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        const auto decoded = serializer->decode(serializer->encode(config));
        require(static_cast<bool>(decoded), "the two-stroke with a scavenging curve decodes");
        const auto& c = decoded.config->twoStroke.scavengeCurve;
        require(c.enabled && c.k0 == t.scavengeCurve.k0 && c.k1 == t.scavengeCurve.k1
                && c.k2 == t.scavengeCurve.k2,
            "every scavenging curve field comes back as written");
    }
    t.scavengeCurve.k1 = 0.5;
    require(static_cast<bool>(validateEngineConfig(config)),
        "a curve that does not fall with the scavenge ratio is refused");
    t.scavengeCurve = {};

    auto derived = catalogueTwoStroke();
    derived.twoStroke.exhaustPortWidthMm = 0.0;
    derived.twoStroke.transferPortWidthMm = 0.0;
    derived.twoStroke.intakePortWidthMm = 0.0;
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        auto decoded = serializer->decode(serializer->encode(derived));
        require(static_cast<bool>(decoded)
                && decoded.config->twoStroke.exhaustPortWidthMm == 0.0
                && decoded.config->twoStroke.transferPortWidthMm == 0.0
                && decoded.config->twoStroke.intakePortWidthMm == 0.0,
            "a width left at zero stays zero in the file");
        auto& cylinder = decoded.config->cylinders.front();
        const auto bore = cylinder.boreMm;
        require(std::abs(exhaustPortWidthMm(decoded.config->twoStroke, cylinder) - 0.65 * bore) < 1.0e-12
                && std::abs(transferPortWidthMm(decoded.config->twoStroke, cylinder) - 1.30 * bore) < 1.0e-12,
            "and is derived from the bore when the engine runs");
        cylinder.boreMm = bore + 4.0;
        require(std::abs(exhaustPortWidthMm(decoded.config->twoStroke, cylinder) - 0.65 * (bore + 4.0)) < 1.0e-12,
            "so a bore change still moves it");
    }
}

/** A power valve lowers the exhaust port's roof at low speed, so the port
 *  opens later and is lower, and lifts as the speed rises. Off, a file and
 *  the port are what they were. */
void thePowerValveLowersThePortAtLowSpeed() {
    auto config = catalogueTwoStroke();
    require(!hasPowerValve(config.twoStroke)
            && exhaustPortOpenDegreesAt(config.twoStroke, 0.0) == config.twoStroke.exhaustPortOpenDegrees
            && powerValveTargetOpening(config.twoStroke, 0.0) == 1.0,
        "without a power valve the exhaust port is the one authored, at every speed");
    config.twoStroke.powerValveClosedExhaustPortOpenDegrees = config.twoStroke.exhaustPortOpenDegrees + 12.0;
    config.twoStroke.powerValveOpeningStartRpm = 5'000.0;
    config.twoStroke.powerValveFullyOpenRpm = 7'000.0;
    require(!validateEngineConfig(config), "a power valve that lowers the port is valid");
    require(powerValveTargetOpening(config.twoStroke, 4'000.0) == 0.0
            && powerValveTargetOpening(config.twoStroke, 7'500.0) == 1.0
            && std::abs(powerValveTargetOpening(config.twoStroke, 6'000.0) - 0.5) < 1.0e-12,
        "the valve is shut below its start, open above its end, half open between");
    const auto& cylinder = config.cylinders.front();
    const auto bottom = [&](double opening) {
        return portOpenAreaMm2(cylinder, exhaustPortOpenDegreesAt(config.twoStroke, opening),
            exhaustPortWidthMm(config.twoStroke, cylinder), 0.72, 180.0);
    };
    require(exhaustPortOpenDegreesAt(config.twoStroke, 0.0) == config.twoStroke.exhaustPortOpenDegrees + 12.0
            && bottom(0.0) < bottom(0.5) && bottom(0.5) < bottom(1.0),
        "shut, the port opens 12 deg later and is lower: its area grows as the valve lifts");

    auto early = config;
    early.twoStroke.powerValveClosedExhaustPortOpenDegrees = config.twoStroke.exhaustPortOpenDegrees - 2.0;
    require(validateEngineConfig(early).has_value(), "a power valve that would open the port earlier is refused");
    auto pastTransfers = config;
    pastTransfers.twoStroke.powerValveClosedExhaustPortOpenDegrees = config.twoStroke.transferPortOpenDegrees;
    require(validateEngineConfig(pastTransfers).has_value(),
        "a power valve that would open the exhaust with the transfers is refused");

    config.twoStroke.scavengeLoopLengthRatio = 2.1;
    const JsonEngineSerializer json;
    const YamlEngineSerializer yaml;
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        const auto decoded = serializer->decode(serializer->encode(config));
        require(decoded
                && decoded.config->twoStroke.powerValveClosedExhaustPortOpenDegrees
                    == config.twoStroke.powerValveClosedExhaustPortOpenDegrees
                && decoded.config->twoStroke.powerValveOpeningStartRpm == 5'000.0
                && decoded.config->twoStroke.powerValveFullyOpenRpm == 7'000.0
                && decoded.config->twoStroke.scavengeLoopLengthRatio == 2.1,
            "a file keeps the power valve and the scavenging loop");
    }

    // At idle the servo holds the valve shut.
    auto rig = std::make_unique<Rig>(config);
    EngineState last;
    for (auto frame = 0; frame < 6 * 240; ++frame) {
        EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = frame * frameSeconds < 1.5;
        last = rig->simulator->step(frameSeconds, controls).state;
    }
    std::cout << "power-valve twin after 6 s of idle: " << last.rpm << " rpm, valve "
              << last.powerValveOpening << '\n';
    require(last.rpm > 600.0 && last.powerValveOpening < 1.0e-6, "idling, the power valve is shut");
}

struct Held final {
    double torqueNm { 0.0 };
    double lambda { 0.0 };
    double firingsPerCylinderRevolution { 0.0 };
    double deliveredVolumetricEfficiency { 0.0 };
    double frictionTorqueNm { 0.0 };
    double meanPistonSpeedMps { 0.0 };
};

/** Cranked with the slide at `crankingThrottle`, then full throttle against a
 *  dyno holding `rpm`; means over the last 2 s of 8. */
[[nodiscard]] Held heldFullLoad(const EngineConfig& config, double rpm,
                                bool exhaustEverySubstep = false, double crankingThrottle = 0.0) {
    auto rig = std::make_unique<Rig>(config);
    rig->simulator->setExhaustCouplingEverySubstep(exhaustEverySubstep);
    constexpr int frames = 8 * 240;
    constexpr int firstMeasured = frames - 2 * 240;
    constexpr double weight = 1.0 / static_cast<double>(frames - firstMeasured);
    Held held;
    auto speed = 0.0;
    auto firings = 0.0;
    auto revolutions = 0.0;
    for (auto frame = 0; frame < frames; ++frame) {
        const auto t = frame * frameSeconds;
        EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = t < 1.5;
        controls.throttle = t < 2.0 ? crankingThrottle : 1.0;
        if (t >= 2.0) controls.dynamometerTorqueNm = std::max(0.0, 2.0 * (speed - rpm));
        const auto& result = rig->simulator->step(frameSeconds, controls);
        speed = result.state.rpm;
        if (frame < firstMeasured) continue;
        held.torqueNm += result.state.torqueNm * weight;
        held.lambda += result.state.lambda * weight;
        held.deliveredVolumetricEfficiency += result.state.deliveredVolumetricEfficiency * weight;
        held.frictionTorqueNm += result.state.frictionTorqueNm * weight;
        held.meanPistonSpeedMps += result.state.meanPistonSpeedMps * weight;
        for (std::size_t index = 0; index < result.firingEventCount; ++index)
            if (!result.firingEvents[index].misfire) firings += 1.0;
        revolutions += result.state.rpm / 60.0 * frameSeconds;
    }
    held.firingsPerCylinderRevolution = firings / std::max(1.0e-9, revolutions)
        / static_cast<double>(config.cylinders.size());
    return held;
}

/** Maker: 40.2 N.m at 8,000 rpm (37 N.m in the Japanese listing). The model
 *  makes about 41 here since a two-stroke takes Blair's friction (journal
 *  2026-10-26; 33 with a four-stroke's). The test guards what holds -- one
 *  firing per cylinder per revolution, a sane mixture, positive torque, the
 *  friction -- and prints the figure. */
void catalogueTwinMakesItsTorque() {
    const auto config = catalogueTwoStroke();
    const auto held = heldFullLoad(config, 8'000.0);
    std::cout << "RD350LC-like at 8,000 rpm: " << held.torqueNm << " N.m (maker 37-40.2), lambda "
              << held.lambda << ", " << held.firingsPerCylinderRevolution
              << " firings per cylinder per revolution\n";
    require(held.firingsPerCylinderRevolution > 0.9 && held.firingsPerCylinderRevolution < 1.1,
        "each cylinder fires once per revolution");
    require(held.lambda > 0.7 && held.lambda < 1.3, "the full-load mixture is near stoichiometric");
    require(held.torqueNm > 0.0 && held.torqueNm < 1.15 * 40.2,
        "the full-load torque at 8,000 rpm is positive and not above the maker's");
    // Blair's rolling-bearing motorcycle two-stroke: fmep = 3,150 Pa per m/s of
    // mean piston speed, per revolution (four-stroke friction was 2.8 x that).
    const auto blairNm = 3'150.0 * held.meanPistonSpeedMps * 0.347e-3 / (2.0 * std::numbers::pi);
    std::cout << "RD350LC-like friction at 8,000 rpm: " << held.frictionTorqueNm << " N.m (Blair "
              << blairNm << ")\n";
    require(std::abs(held.frictionTorqueNm - blairNm) < 0.05 * blairNm,
        "a two-stroke's friction is Blair's, not a four-stroke's");
}

/** A cylinder intake port is a window the piston skirt uncovers around top
 *  dead centre: shut until its opening angle before it, widest at it, shut
 *  again as far after. The charge goes through it into the crankcase, so a
 *  short window starves the engine a crankcase reed would have fed, and
 *  without a reed the crankcase blows the charge back out of it. */
void aCylinderPortOnlyBreathesAroundTopDeadCentre() {
    auto config = catalogueTwoStroke();
    const auto& cylinder = config.cylinders.front();
    require(intakePortOpenAreaMm2(config.twoStroke, cylinder, 0.0) == 0.0,
        "a crankcase reed has no cylinder intake port");
    auto ported = config;
    ported.twoStroke.intake = TwoStrokeIntake::cylinderPort;
    ported.twoStroke.intakePortOpenDegreesBtdc = 75.0;
    require(!validateEngineConfig(ported), "a cylinder intake port is valid");
    const auto area = [&](double phase) { return intakePortOpenAreaMm2(ported.twoStroke, cylinder, phase); };
    require(area(360.0 - 76.0) == 0.0 && area(76.0) == 0.0 && area(180.0) == 0.0,
        "the skirt covers the port beyond 75 deg either side of top dead centre");
    require(area(360.0 - 40.0) > 0.0 && area(360.0 - 40.0) < area(0.0) && std::abs(area(330.0) - area(30.0)) < 1.0e-9,
        "and uncovers it widest at top dead centre, symmetrically");
    auto early = ported;
    early.twoStroke.intakePortOpenDegreesBtdc = 20.0;
    require(validateEngineConfig(early).has_value(), "a cylinder port opening 20 deg before TDC is refused");

    ported.twoStroke.intakePortWidthMm = 41.0;
    ported.twoStroke.intakePortReed = false;
    const JsonEngineSerializer json;
    const YamlEngineSerializer yaml;
    for (const auto* serializer : { static_cast<const IEngineSerializer*>(&json),
                                    static_cast<const IEngineSerializer*>(&yaml) }) {
        const auto decoded = serializer->decode(serializer->encode(ported));
        require(decoded && decoded.config->twoStroke.intake == TwoStrokeIntake::cylinderPort
                && decoded.config->twoStroke.intakePortOpenDegreesBtdc == 75.0
                && decoded.config->twoStroke.intakePortWidthMm == 41.0
                && !decoded.config->twoStroke.intakePortReed,
            "a file keeps the cylinder intake port");
        const auto reed = serializer->decode(serializer->encode(config));
        require(reed && reed.config->twoStroke.intake == TwoStrokeIntake::crankcaseReed,
            "and a crankcase reed stays one");
    }

    // A window 110 deg long at 8,000 rpm against the reed that is always
    // ready; the engine still runs on it. Both are cranked with the slide a
    // little open: shut, the window passes half the idle air the reed does
    // (19 mg a cycle for 40 at cranking speed) and the catalogue twin's idle
    // opening, sized for its reed, does not catch.
    constexpr double crankingThrottle = 0.12;
    const auto crankcase = heldFullLoad(config, 8'000.0, false, crankingThrottle);
    auto shortPort = config;
    shortPort.twoStroke.intake = TwoStrokeIntake::cylinderPort;
    shortPort.twoStroke.intakePortOpenDegreesBtdc = 55.0;
    const auto starved = heldFullLoad(shortPort, 8'000.0, false, crankingThrottle);
    std::cout << "delivery ratio at 8,000 rpm: crankcase reed " << crankcase.deliveredVolumetricEfficiency
              << ", cylinder port open 110 deg " << starved.deliveredVolumetricEfficiency << " ("
              << starved.firingsPerCylinderRevolution << " firings per revolution)\n";
    require(starved.firingsPerCylinderRevolution > 0.5
            && starved.deliveredVolumetricEfficiency < 0.9 * crankcase.deliveredVolumetricEfficiency,
        "a short cylinder port runs, and delivers less than a crankcase reed");

    // At low speed the crankcase is above the carburettor for much of the
    // window: a reed holds the charge, an open port lets it back out.
    auto withReed = config;
    withReed.twoStroke.intake = TwoStrokeIntake::cylinderPort;
    withReed.twoStroke.intakePortOpenDegreesBtdc = 95.0;
    auto withoutReed = withReed;
    withoutReed.twoStroke.intakePortReed = false;
    const auto held = heldFullLoad(withReed, 3'000.0);
    const auto blown = heldFullLoad(withoutReed, 3'000.0);
    std::cout << "delivery ratio at 3,000 rpm, a 190 deg cylinder port: with a reed "
              << held.deliveredVolumetricEfficiency << ", without " << blown.deliveredVolumetricEfficiency << '\n';
    require(blown.deliveredVolumetricEfficiency < held.deliveredVolumetricEfficiency,
        "without a reed, a long cylinder port blows back at low speed");
}

/** The scavenging model's own switch, measured in one binary on one engine.
 *
 *  A loop length of zero is the perfectly mixed cylinder the simulator had
 *  before the model existed, so this is the cleanest control available: the
 *  same code, the same catalogue engine, one field changed. It is also the
 *  answer to "what did the model actually buy", without comparing two builds
 *  whose toolchains or meshes might differ.
 *
 *  The assertion is only that the switch works and that the result stays below
 *  the maker's figure. It deliberately does NOT assert that the biased torque
 *  is higher by some amount: the reference is the real engine's 40.2 N.m, not
 *  this simulator's output on either setting. */
void theScavengingLoopIsASwitch() {
    auto mixed = catalogueTwoStroke();
    mixed.twoStroke.scavengeLoopLengthRatio = 0.0;
    const auto mixedHeld = heldFullLoad(mixed, 8'000.0);

    auto looped = catalogueTwoStroke();
    looped.twoStroke.scavengeLoopLengthRatio = 1.8;
    const auto loopedHeld = heldFullLoad(looped, 8'000.0);

    std::cout << "RD350LC-like at 8,000 rpm: perfectly mixed " << mixedHeld.torqueNm
              << " N.m, loop 1.8 x bore " << loopedHeld.torqueNm
              << " N.m (maker 40.2)\n";
    require(std::abs(loopedHeld.torqueNm - mixedHeld.torqueNm) > 1.0e-6,
        "the scavenging loop length actually reaches the cylinder");
    require(mixedHeld.torqueNm > 0.0 && loopedHeld.torqueNm > 0.0,
        "the twin runs on either setting");
    require(loopedHeld.torqueNm < 1.15 * 40.2,
        "a loop-scavenged cylinder still does not beat the maker's figure");

    // Blair's measured curve (YAM14, Fig. 3.16) in place of the front race.
    auto curved = looped;
    curved.twoStroke.scavengeCurve = { true, 2.9204e-2, -1.0508, -0.34226 };
    const auto curvedHeld = heldFullLoad(curved, 8'000.0);
    std::cout << "RD350LC-like at 8,000 rpm: YAM14 curve " << curvedHeld.torqueNm << " N.m\n";
    require(std::abs(curvedHeld.torqueNm - loopedHeld.torqueNm) > 1.0e-6
            && curvedHeld.torqueNm > 0.0,
        "a measured scavenging curve actually reaches the cylinder, and the twin runs on it");
}

/** From bottom dead centre to the transfers' closing the cylinder's pressure
 *  rides on a few kPa between two open ports. Coupled to the exhaust every
 *  117 us there, the RD350 made 12 % less than with the exhaust coupled on
 *  every substep (journal 2026-10-16); the production coupling must stay
 *  within 5 % of that reference. */
void scavengingIsCoupledFinely() {
    const auto config = catalogueTwoStroke();
    const auto production = heldFullLoad(config, 8'000.0);
    const auto reference = heldFullLoad(config, 8'000.0, true);
    std::cout << "RD350LC-like at 8,000 rpm: " << production.torqueNm
              << " N.m, exhaust coupled every substep " << reference.torqueNm << " N.m\n";
    require(std::abs(production.torqueNm - reference.torqueNm) < 0.05 * reference.torqueNm,
        "the production exhaust coupling is within 5 % of the every-substep torque");
}

/** A two-stroke's "manifold" is its crankcase, which pumps about ambient at
 *  any throttle. Read as MAP it put the idle at 0.8 of full load: the flame
 *  burned with almost full-load turbulence and the ECU's maps saw boost at
 *  WOT. Its load is the charge it delivered (journal 2026-10-16). */
void loadIsTheDeliveredCharge() {
    const auto config = catalogueTwoStroke();
    SimpleEcuModel ecu;
    ecu.initialiseCalibration(config);
    ecu.beginFrame();
    EngineState state;
    state.rpm = 8'000.0;
    state.load = 0.8;
    state.coolantTemperatureC = 90.0;
    state.simulationTimeSeconds = 1.0;
    EngineControls controls;
    controls.ignitionEnabled = true;
    controls.throttle = 1.0;
    state.manifoldPressureKpa = config.ambientPressureKpa * 1.07;
    const auto pumping = ecu.evaluate(config, state, controls);
    state.manifoldPressureKpa = config.ambientPressureKpa * 0.8;
    const auto atLoad = ecu.evaluate(config, state, controls);
    std::cout << "ECU advance at delivery ratio 0.8, crankcase 1.07 vs 0.8 x ambient: "
              << pumping.ignitionAdvanceDegrees << " / " << atLoad.ignitionAdvanceDegrees << " deg\n";
    require(std::abs(pumping.ignitionAdvanceDegrees - atLoad.ignitionAdvanceDegrees) < 1.0e-9,
        "the ECU's advance follows the delivered charge, not the crankcase pressure");

    auto rig = std::make_unique<Rig>(config);
    auto crankcase = 0.0;
    auto load = 0.0;
    auto delivered = 0.0;
    auto samples = 0.0;
    for (auto frame = 0; frame < 10 * 240; ++frame) {
        const auto t = frame * frameSeconds;
        EngineControls idle;
        idle.ignitionEnabled = true;
        idle.starterEngaged = t < 1.5;
        const auto& result = rig->simulator->step(frameSeconds, idle);
        if (t < 8.0) continue;
        crankcase += result.state.manifoldPressureKpa / config.ambientPressureKpa;
        load += result.state.load;
        delivered += result.state.deliveredVolumetricEfficiency;
        samples += 1.0;
    }
    crankcase /= samples;
    load /= samples;
    delivered /= samples;
    std::cout << "RD350LC-like idle: crankcase/ambient " << crankcase << ", load " << load
              << ", delivery ratio " << delivered << '\n';
    require(crankcase > 0.6, "the idling crankcase pumps near ambient");
    require(load < 0.4 && std::abs(load - delivered) < 0.05,
        "the idle load is the delivery ratio, far below the crankcase's pressure");
}

struct IdleFiring final {
    double lowestRpm { 1.0e9 };
    double firedShare { 0.0 };
};

/** Idles `config` for 12 s and counts, after 4 s, the sparks that lit. */
[[nodiscard]] IdleFiring idleFiring(EngineConfig config) {
    auto rig = std::make_unique<Rig>(std::move(config));
    IdleFiring idle;
    std::uint64_t sparksAtStart = 0;
    std::uint64_t misfiresAtStart = 0;
    std::uint64_t sparks = 0;
    std::uint64_t misfires = 0;
    for (auto frame = 0; frame < 12 * 240; ++frame) {
        const auto t = frame * frameSeconds;
        EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = t < 1.5;
        const auto& state = rig->simulator->step(frameSeconds, controls).state;
        if (frame == 4 * 240) {
            sparksAtStart = state.commandedSparkEventCount;
            misfiresAtStart = state.misfireEventCount;
        }
        if (t > 4.0) idle.lowestRpm = std::min(idle.lowestRpm, state.rpm);
        sparks = state.commandedSparkEventCount - sparksAtStart;
        misfires = state.misfireEventCount - misfiresAtStart;
    }
    idle.firedShare = sparks > 0 ? 1.0 - static_cast<double>(misfires) / static_cast<double>(sparks) : 0.0;
    return idle;
}

/** Left at idle, it keeps running, and it four-strokes: a real two-stroke's
 *  idle charge is so diluted by what stayed behind that it fires every few
 *  revolutions, while a four-stroke's lights every spark (journal 2026-10-24).
 *  The floor is 0.10 since the sourced dilution law (issue #9): the twin
 *  lights 0.135 of its sparks there (0.16-0.17 before), about one in seven,
 *  and never stalls. The band is not sourced; it says "skips, still runs". */
void catalogueTwinIdles() {
    const auto twoStroke = idleFiring(catalogueTwoStroke());
    std::cout << "RD350LC-like idle: lowest " << twoStroke.lowestRpm << " rpm after 4 s, "
              << twoStroke.firedShare << " of the sparks fired\n";
    require(twoStroke.lowestRpm > 600.0, "the twin idles without stalling");
    require(twoStroke.firedShare > 0.10 && twoStroke.firedShare < 0.75,
        "the two-stroke's idle skips: its diluted charge does not light every spark");

    static const auto catalogue = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    const auto selected = selectSingleEngineCatalogEntry(catalogue.entries, "Yamaha CP2");
    require(static_cast<bool>(selected), "the catalogue has the CP2");
    auto fourStrokeConfig = selected.entry->config;
    normaliseEngineConfig(fourStrokeConfig);
    const auto fourStroke = idleFiring(std::move(fourStrokeConfig));
    std::cout << "CP2 idle: " << fourStroke.firedShare << " of the sparks fired\n";
    require(fourStroke.firedShare > 0.999, "the four-stroke's idle lights every spark");
}

/** Instrument: `--trace <rpm> [--single] [--exhaust-cell <m>] [--cylinder-port <deg BTDC>]` holds full
 *  load at `rpm` for 6 s (rpm 0: a free idle, throttle shut), then prints one
 *  cylinder's cycle state and a 0.5-degree trace of one revolution. `--single` runs one cylinder alone
 *  (the manifold pressure is then its crankcase's). */
int trace(double rpm, bool single, double exhaustCellM, double cylinderPortBtdc) {
    auto config = catalogueTwoStroke();
    if (cylinderPortBtdc > 0.0) {
        config.twoStroke.intake = TwoStrokeIntake::cylinderPort;
        config.twoStroke.intakePortOpenDegreesBtdc = cylinderPortBtdc;
    }
    if (single) {
        // One cylinder alone, so the manifold pressure is its crankcase's.
        config.name += " (one cylinder)";
        config.cylinders.resize(1);
        config.firingOrder = { config.cylinders.front().id };
        config.intakePaths.resize(1);
        config.exhaustPaths.resize(1);
        for (auto& bank : config.banks) bank.cylinderIds = { config.cylinders.front().id };
        normaliseEngineConfig(config);
        if (const auto error = validateEngineConfig(config)) {
            std::cerr << *error << '\n';
            return EXIT_FAILURE;
        }
    }
    EngineSimulatorOptions options;
    if (exhaustCellM > 0.0) options.exhaustTargetCellLengthM = exhaustCellM;
    auto rig = std::make_unique<Rig>(config, options);
    auto speed = 0.0;
    const auto control = [&](double t) {
        EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = t < 1.5;
        controls.throttle = t < 2.0 || rpm <= 0.0 ? 0.0 : 1.0;
        if (t >= 2.0 && rpm > 0.0) controls.dynamometerTorqueNm = std::max(0.0, 2.0 * (speed - rpm));
        return controls;
    };
    auto meanTorqueNm = 0.0;
    for (auto frame = 0; frame < 6 * 240; ++frame) {
        speed = rig->simulator->step(frameSeconds, control(frame * frameSeconds)).state.rpm;
        if (frame >= 4 * 240) meanTorqueNm += rig->simulator->state().torqueNm / (2.0 * 240.0);
    }
    const auto& state = rig->simulator->state();
    std::cout << "mean torque over 4-6 s " << meanTorqueNm << " N.m\n";
    const auto& cylinder = state.cylinderStates[0];
    std::cout << "rpm " << state.rpm << " torque " << state.torqueNm << " imep " << state.indicatedMeanEffectivePressureBar
              << " map " << state.manifoldPressureKpa
              << " back pressure " << state.exhaustBackPressureKpa << "\ntrapped fresh " << cylinder.trappedFreshAirMassMg
              << " mg, delivered " << cylinder.deliveredFreshAirMassMgPerCycle << " mg, trapped " << cylinder.trappedMassMg
              << " mg, residual at spark " << cylinder.residualGasFractionAtSpark << ", phi at spark "
              << cylinder.equivalenceRatioAtSpark << ", efficiency " << cylinder.combustionEfficiency
              << ", sparks " << cylinder.completedIgnitionEventsLastCycle << " at " << cylinder.completedIgnitionPhaseLastCycle
              << ", fuel delivered " << cylinder.deliveredFuelMgPerCycle << " requested " << cylinder.requestedFuelMgPerCycle
              << ", work " << cylinder.indicatedWorkJoulesPerCycle << " J, afr " << cylinder.airFuelRatio
              << ", trim " << cylinder.closedLoopFuelTrim << ", misfires " << state.misfireEventCount << '\n';
    const auto dt = 0.5 / (std::max(rpm, state.rpm) * 6.0);
    auto t = 6.0;
    std::cout << "phase,chamber_bar,runner_kpa,map_kpa,gas_c,burned_fraction,fresh_mg,trapped_mg,exh_flow_kg_s,intake_v,exh_v\n";
    for (auto step = 0; step < 720; ++step) {
        const auto& s = rig->simulator->step(dt, control(t)).state;
        t += dt;
        const auto& c = s.cylinderStates[0];
        std::cout << c.cyclePhaseDegrees << ',' << c.pressureEstimateBar << ',' << c.intakeRunnerChargePressureKpa << ','
                  << s.manifoldPressureKpa << ',' << c.gasTemperatureC << ',' << c.burnedFraction << ','
                  << c.trappedFreshAirMassMg << ',' << c.trappedMassMg << ',' << c.exhaustMassFlowKgPerSecond << ','
                  << c.intakeVelocityMps << ',' << c.exhaustVelocityMps << '\n';
    }
    return EXIT_SUCCESS;
}

// The scavenging law on its own, before any engine runs it. These are the
// properties that make it a scavenging model rather than a fudge factor: it
// must reduce to the old perfect mixing where the geometry is unknown, reach
// the displacement bound where the window is short, and carry engine speed
// through a ratio of two times rather than a fitted curve.
// A port's opening ANGLE is not its duration, and reading one as the other is
// a quiet 5 % error in the scavenging window. It also fixes the ordering the
// whole model rests on: the exhaust port must open before the transfer ports
// and close after them, or there is no blowdown and no tail to short-circuit
// through.
void portDurationIsNotTheOpeningAngle() {
    const TwoStrokeConfig stock {};
    const auto exhaustDuration =
        portOpenDurationDegrees(stock.exhaustPortOpenDegrees);
    const auto transferDuration =
        portOpenDurationDegrees(stock.transferPortOpenDegrees);
    require(std::abs(exhaustDuration - 176.0) < 1.0e-12,
        "the stock exhaust port is open for 176 deg, not 92");
    require(std::abs(transferDuration - 124.0) < 1.0e-12,
        "the stock transfer ports are open for 124 deg, not 118");
    require(exhaustDuration > transferDuration,
        "the exhaust port outlasts the transfer ports, as a two-stroke needs");
    require(stock.exhaustPortOpenDegrees < stock.transferPortOpenDegrees,
        "the exhaust port opens first, giving a blowdown before transfer");
    require(portOpenDurationDegrees(200.0) == 0.0,
        "a port the piston never uncovers is never open");
}

void scavengingLawBracketsTheClassicalBounds() {
    // Perfect displacement keeps everything up to a full cylinder; perfect
    // mixing always loses some. Displacement is the better bound everywhere.
    for (const auto deliveryRatio : { 0.25, 0.5, 1.0, 1.5, 2.0 }) {
        require(perfectDisplacementEfficiency(deliveryRatio)
                > perfectMixingEfficiency(deliveryRatio),
            "perfect displacement traps more than perfect mixing");
    }
    require(std::abs(perfectDisplacementEfficiency(2.0) - 1.0) < 1.0e-12,
        "displacement saturates at a full cylinder");
    require(perfectMixingEfficiency(0.0) == 0.0,
        "no delivered charge scavenges nothing");

    // A window nobody opened behaves exactly as the simulator did before this
    // existed: perfect mixing, so no default figure can move.
    TwoStrokeScavengeState closed;
    require(scavengeMixedFraction(closed) == 1.0,
        "a closed scavenging window is perfect mixing");

    // Geometry for these: a 64 mm bore loops up, over and down in roughly
    // 1.8 bores, so 0.12 m, and a transfer jet runs tens of m/s. Transfers
    // opening 116 deg ATDC last 2 x (180 - 116) = 128 deg, which is 3.6 ms at
    // 6,000 rpm.
    constexpr auto loopM = 0.12;
    const auto windowSeconds = [](double rpm) {
        return portOpenDurationDegrees(116.0) / (6.0 * rpm);
    };
    // Integrate a window at a constant jet velocity, in `steps` sub-steps,
    // exactly as the simulator does.
    const auto runWindow = [loopM](double jetMps, double seconds, int steps) {
        TwoStrokeScavengeState state;
        openScavengeWindow(state, loopM);
        for (auto step = 0; step < steps; ++step)
            advanceScavengeWindow(state, jetMps, seconds / steps);
        return state;
    };

    // A window the front cannot cross before the ports shut is pure
    // displacement throughout: nothing fresh escapes. A slow jet at high speed
    // is that case: 40 m/s covers 0.053 m of the 0.12 m loop in the 1.8 ms a
    // 12,000 rpm window lasts.
    const auto brief = runWindow(40.0, windowSeconds(12'000.0), 64);
    require(brief.frontProgress < 1.0,
        "the front does not reach the port in this window");
    require(scavengeMixedFraction(brief) == 0.0,
        "a window the front cannot cross is pure displacement throughout");

    // A normal window: burned gas only until the front arrives, then a
    // monotone breakdown towards mixing by the time the ports shut.
    const auto full = windowSeconds(6'000.0);
    require(scavengeMixedFraction(runWindow(80.0, full, 64)) > 0.0,
        "the front arrives inside a 6,000 rpm window at 80 m/s");
    auto previous = 0.0;
    auto rose = 0;
    for (auto step = 1; step <= 20; ++step) {
        const auto mixed =
            scavengeMixedFraction(runWindow(80.0, full * 0.05 * step, 16));
        require(mixed >= previous - 1.0e-12,
            "the mixed fraction never falls inside a window");
        if (mixed > previous + 1.0e-9) ++rose;
        previous = mixed;
    }
    require(rose >= 5, "the mixed fraction actually rises across the window");
    require(std::abs(previous - 1.0) < 1.0e-9,
        "the window ends at perfect mixing");

    // Integrating the front is what makes the model indifferent to the one
    // instant the ports crack open. A jet that is fast early and slow late
    // must land where its time average does, not where either half says: the
    // one-shot sample this replaced read the opening instant alone, which in
    // the 5,000-6,000 band is the exhaust pipe's returning wave.
    {
        TwoStrokeScavengeState split;
        openScavengeWindow(split, loopM);
        for (auto step = 0; step < 32; ++step)
            advanceScavengeWindow(split, 120.0, full * 0.5 / 32);
        for (auto step = 0; step < 32; ++step)
            advanceScavengeWindow(split, 40.0, full * 0.5 / 32);
        const auto average = runWindow(80.0, full, 64);
        require(std::abs(split.frontProgress - average.frontProgress) < 1.0e-12,
            "a window's front progress is its time-averaged jet velocity");
    }

    // A stalled jet does not move the front. A cycle where the crankcase never
    // builds a pressure difference must not creep towards mixing.
    {
        TwoStrokeScavengeState stalled;
        openScavengeWindow(stalled, loopM);
        for (auto step = 0; step < 64; ++step)
            advanceScavengeWindow(stalled, 0.0, full / 64);
        require(stalled.frontProgress == 0.0,
            "no pressure across the ports leaves the front where it was");
    }

    // The engine-speed mechanism. Same geometry, same jet: a faster engine has
    // a shorter window, so the front covers less of the loop and the
    // displacement phase owns more of the window. This is the term the model
    // had no mechanism for at all.
    const auto mixedAtRpm = [&](double rpm) {
        return scavengeMixedFraction(runWindow(80.0, windowSeconds(rpm), 64));
    };
    const auto slow = mixedAtRpm(3'000.0);
    const auto fast = mixedAtRpm(9'000.0);
    require(fast < slow,
        "a faster engine keeps more of its charge over its whole window");
    // A loop length of zero is the switch that restores the perfectly mixed
    // cylinder. It must report mixing on EVERY sub-step of the window,
    // including the first.
    {
        TwoStrokeScavengeState noLoop {};
        openScavengeWindow(noLoop, 0.0);
        for (int step = 0; step <= 10; ++step) {
            require(scavengeMixedFraction(noLoop) == 1.0,
                "a cylinder with no loop mixes on every sub-step of the window");
            advanceScavengeWindow(noLoop, 80.0, 0.0001);
        }
    }

    std::cout << "    scavenging over a whole window at 80 m/s: 3000 rpm mixed="
              << slow << "  9000 rpm mixed=" << fast << '\n';
}

// The residual zone and the port composition it gives. These are checked
// against the two classical laws, which hold exactly under their own
// assumptions: a constant-volume, constant-mass cylinder full of residual,
// through which fresh air flows at a steady rate (Blair 1996 ch. 3; Benson &
// Brandham 1969). Delivery ratio here is delivered mass over the cylinder's
// mass, scavenging efficiency the delivered charge kept over the mass held.
//
//     perfect displacement: SE = min(DR, 1)
//     perfect mixing:       SE = 1 - exp(-DR)
//
// The element balance is held all the way: nitrogen enters only with air, so
// N2 = 3.762 x (O2 + (12.5/17) x burned) at every step.
struct ZeroDimensionalScavenge final {
    double deliveryRatio { 0.0 };
    double scavengingEfficiency { 0.0 };
    double worstNitrogenError { 0.0 };
    double leastSpecies { 0.0 };
};

[[nodiscard]] ZeroDimensionalScavenge scavengeConstantVolume(
    double mixedFraction, double finalDeliveryRatio, int steps) {
    constexpr double mO2 = 0.032, mN2 = 0.028;
    constexpr double mBurned = (8 * 0.044 + 9 * 0.018) / 17.0;
    constexpr double inertPerOxygen = 0.79 / 0.21;
    constexpr double oxygenPerBurned = 12.5 / 17.0;
    // Stoichiometric residual: 1 mol of products and the nitrogen of its air.
    double o2 = 0.0, n2 = inertPerOxygen * oxygenPerBurned, burned = 1.0;
    const auto massKg = [&] { return o2 * mO2 + n2 * mN2 + burned * mBurned; };
    const auto startKg = massKg();
    ScavengeResidualZone zone { 0.0, n2 * mN2, 0.0, burned * mBurned };
    const auto dm = finalDeliveryRatio * startKg / steps;
    ZeroDimensionalScavenge result;
    result.leastSpecies = 1.0;
    for (auto step = 0; step < steps; ++step) {
        // Fresh air in.
        const auto airMoles = dm / (0.21 * mO2 + 0.79 * mN2);
        o2 += 0.21 * airMoles;
        n2 += 0.79 * airMoles;
        // The same mass out, at the composition the port is shown.
        const auto total = massKg();
        const ScavengeOutflowDensities mean {
            o2 * mO2 / total, n2 * mN2 / total, 0.0, burned * mBurned / total };
        const auto share = residualOutflowShare(mixedFraction, zone.massKg(), total, dm);
        const auto leaving = scavengedOutflowFractions(mean, zone, share);
        o2 -= leaving.oxygen * dm / mO2;
        n2 -= leaving.inert * dm / mN2;
        burned -= leaving.burned * dm / mBurned;
        drawResidualZoneThroughExhaust(zone, dm, share, total);
        result.leastSpecies = std::min({ result.leastSpecies, o2, n2, burned });
        const auto required = inertPerOxygen * (o2 + oxygenPerBurned * burned);
        result.worstNitrogenError =
            std::max(result.worstNitrogenError, std::abs(n2 / required - 1.0));
    }
    result.deliveryRatio = finalDeliveryRatio;
    result.scavengingEfficiency = 1.0 - zone.massKg() / massKg();
    return result;
}

void theResidualZoneGivesTheClassicalLaws() {
    // Identity where the model has no claim: bit-exact, so a four-stroke, a
    // closed window and a perfectly mixed cylinder cannot move.
    const ScavengeOutflowDensities mean { 0.20, 0.70, 0.01, 0.09 };
    const ScavengeResidualZone zone { 0.0, 0.7, 0.0, 0.3 };
    const auto identity = scavengedOutflowFractions(mean, zone, 0.0);
    require(identity.oxygen == mean.oxygen && identity.inert == mean.inert
            && identity.fuel == mean.fuel && identity.burned == mean.burned,
        "a zero residual share is bit-exact identity");
    require(residualOutflowShare(1.0, 1.0, 2.0, 0.01) == 0.0,
        "perfect mixing gives the residual zone no share");
    require(residualOutflowShare(0.0, 0.0, 2.0, 0.01) == 0.0,
        "an empty residual zone gives no share");
    for (const auto share : { 0.0, 0.3, 0.7, 1.0 }) {
        const auto f = scavengedOutflowFractions(mean, zone, share);
        require(std::abs(f.oxygen + f.inert + f.fuel + f.burned - 1.0) < 1.0e-12,
            "the port's mass fractions sum to one");
    }
    // The share's cap: it never lets the zone give more than it has.
    require(residualOutflowShare(0.0, 0.001, 1.0, 0.01) <= 0.1 + 1.0e-12,
        "a nearly empty zone gives at most its own mass");

    // Held within the cylinder, the zone keeps its own element balance. Its
    // burned gas has drifted 3 % past the cylinder's (the RD350 at 7,000 rpm
    // showed 4.38 against 4.24 mg); clipping that species alone left the
    // zone's nitrogen without its products and broke the cylinder's balance
    // by 0.45 % (measured before this hold).
    {
        constexpr double mN2 = 0.028;
        constexpr double mBurned = (8 * 0.044 + 9 * 0.018) / 17.0;
        constexpr double inertPerBurned = 0.79 / 0.21 * 12.5 / 17.0;
        const auto balance = [&](const ScavengeResidualZone& z) {
            return (z.inertKg / mN2) / (inertPerBurned * z.burnedKg / mBurned) - 1.0;
        };
        const ScavengeResidualZone drifted { 0.0, 1.03 * inertPerBurned * mN2, 0.0, 1.03 * mBurned };
        const ScavengeResidualZone holding { 0.10, 2.0, 0.0, mBurned };
        auto clipped = drifted;
        clipped.burnedKg = std::min(clipped.burnedKg, holding.burnedKg);
        auto held = drifted;
        holdResidualZoneWithin(held, holding);
        std::cout << "  zone N2 balance after holding: per species " << balance(clipped)
                  << ", whole " << balance(held) << " (drifted " << balance(drifted) << ")\n";
        require(std::abs(balance(clipped) - balance(drifted)) > 1.0e-2,
            "clipping one species changes the zone's composition (the original issue)");
        require(std::abs(balance(held) - balance(drifted)) < 1.0e-12
                && held.burnedKg <= holding.burnedKg * (1.0 + 1.0e-12),
            "holding the zone whole keeps its composition within the cylinder");
    }

    for (const auto deliveryRatio : { 0.25, 0.5, 0.75, 1.0, 1.5, 2.0 }) {
        const auto displaced = scavengeConstantVolume(0.0, deliveryRatio, 4'000);
        const auto mixed = scavengeConstantVolume(1.0, deliveryRatio, 4'000);
        std::cout << "  DR " << deliveryRatio << ": displacement SE "
                  << displaced.scavengingEfficiency << " (law "
                  << perfectDisplacementEfficiency(deliveryRatio) << "), mixing SE "
                  << mixed.scavengingEfficiency << " (law "
                  << perfectMixingEfficiency(deliveryRatio) << "), worst N2 error "
                  << std::max(displaced.worstNitrogenError, mixed.worstNitrogenError)
                  << '\n';
        require(std::abs(displaced.scavengingEfficiency
                    - perfectDisplacementEfficiency(deliveryRatio)) < 1.0e-3,
            "perfect displacement gives SE = min(DR, 1)");
        require(std::abs(mixed.scavengingEfficiency
                    - perfectMixingEfficiency(deliveryRatio)) < 1.0e-3,
            "perfect mixing gives SE = 1 - exp(-DR)");
        require(displaced.worstNitrogenError < 1.0e-9 && mixed.worstNitrogenError < 1.0e-9,
            "the scavenged cylinder keeps the element balance");
        require(displaced.leastSpecies > -1.0e-12 && mixed.leastSpecies > -1.0e-12,
            "no species is drawn below zero");
        // Between the two laws, every partial mixing the front can produce
        // stays inside them (audit 2026-11-24, test 2): no share of the zone
        // traps more than displacement or less than mixing.
        for (const auto partial : { 0.25, 0.5, 0.75 }) {
            const auto between = scavengeConstantVolume(partial, deliveryRatio, 4'000);
            std::cout << "  DR " << deliveryRatio << " mixed share " << partial << ": SE "
                      << between.scavengingEfficiency << '\n';
            require(between.scavengingEfficiency <= perfectDisplacementEfficiency(deliveryRatio) + 1.0e-3
                    && between.scavengingEfficiency >= perfectMixingEfficiency(deliveryRatio) - 1.0e-3,
                "a partly mixed cylinder scavenges between mixing and displacement");
            require(between.worstNitrogenError < 1.0e-9 && between.leastSpecies > -1.0e-12,
                "and keeps its element balance");
        }
    }
}

/** Nitrogen is never made or destroyed, and the only nitrogen a two-stroke's
 *  cylinder ever receives came in with air (0.79/0.21 per oxygen molecule).
 *  Fuel burns as 1 fuel + a O2 -> p products (`FuelConfig`), so a mole of
 *  burned products stands for a/p moles of the air's oxygen. Whatever the
 *  cylinder holds -- fresh charge, residual, short-circuited charge the pipe
 *  pushes back -- must therefore satisfy
 *
 *      N2 = (0.79/0.21) x (O2 + (a/p) x burned)
 *
 *  up to rounding. This is an element balance, not a model: it holds for
 *  perfect mixing, perfect displacement and anything between. The scavenging
 *  bias broke it by expelling nitrogen in the ratio the cylinder held it --
 *  mostly the fresh air's -- instead of the residual's own: a V3's trapped
 *  charge read 3.2 inert per oxygen (audit 2026-11-24). */
[[nodiscard]] double worstNitrogenBalanceError(EngineConfig config, double rpm) {
    normaliseEngineConfig(config);
    const auto inertPerOxygen = 0.79 / 0.21;
    const auto oxygenPerBurned = config.fuelProperties.oxygenMolesPerFuelMole
        / config.fuelProperties.productMolesPerFuelMole;
    auto rig = std::make_unique<Rig>(config);
    constexpr int frames = 6 * 240;
    auto speed = 0.0;
    auto worst = 0.0;
    for (auto frame = 0; frame < frames; ++frame) {
        const auto t = frame * frameSeconds;
        EngineControls controls;
        controls.ignitionEnabled = true;
        controls.starterEngaged = t < 1.5;
        controls.throttle = t < 2.0 ? 0.0 : 1.0;
        if (t >= 2.0) controls.dynamometerTorqueNm = std::max(0.0, 2.0 * (speed - rpm));
        const auto& result = rig->simulator->step(frameSeconds, controls);
        speed = result.state.rpm;
        if (t < 4.0) continue;
        for (const auto& cylinder : result.state.cylinderStates) {
            const auto required = inertPerOxygen
                * (cylinder.oxygenMoles + oxygenPerBurned * cylinder.burnedMoles);
            if (!(required > 0.0)) continue;
            worst = std::max(worst, std::abs(cylinder.inertMoles / required - 1.0));
        }
        if (frame + 1 == frames) {
            const auto efficiency = result.state.cylinderStates.front().trappedScavengingEfficiency;
            std::cout << "  trapped scavenging efficiency at " << speed << " rpm: "
                      << efficiency << '\n';
            require(efficiency > 0.0 && efficiency <= 1.0,
                "the latched scavenging efficiency is a fraction");
        }
    }
    return worst;
}

// Blair's measured curves (Design and Simulation of Two-Stroke Engines, 1996,
// Fig. 3.16) replayed on his own rig: a constant-volume, isothermal, isobaric
// cylinder full of residual through which air flows, so volume is moles and
// SR_v is the air's moles over the cylinder's. Read the way his simulation
// reads it (Sec. 3.3.4: SR_v from the present SE_v, Eq. 3.3.3 inverted, then
// the exit purity of Eq. 3.3.12), the zone must trace the curve itself,
// shifted by the SR_v at which the curve's SE_v is zero (K0 is not).
[[nodiscard]] double scavengeConstantVolumeOnCurve(
    const ScavengeCurve& curve, double finalScavengeRatio, int steps,
    double* worstNitrogenError = nullptr) {
    constexpr double mO2 = 0.032, mN2 = 0.028;
    constexpr double mBurned = (8 * 0.044 + 9 * 0.018) / 17.0;
    constexpr double inertPerOxygen = 0.79 / 0.21;
    constexpr double oxygenPerBurned = 12.5 / 17.0;
    double o2 = 0.0, n2 = inertPerOxygen * oxygenPerBurned, burned = 1.0;
    const auto startMoles = o2 + n2 + burned;
    ScavengeResidualZone zone { 0.0, n2 * mN2, 0.0, burned * mBurned };
    const auto zoneMoles = [&] {
        return zone.oxygenKg / mO2 + zone.inertKg / mN2 + zone.burnedKg / mBurned;
    };
    const auto airMolesPerStep = finalScavengeRatio * startMoles / steps;
    auto worst = 0.0;
    for (auto step = 0; step < steps; ++step) {
        o2 += 0.21 * airMolesPerStep;
        n2 += 0.79 * airMolesPerStep;
        const auto moles = o2 + n2 + burned;
        const auto massKg = o2 * mO2 + n2 * mN2 + burned * mBurned;
        const auto se = 1.0 - zoneMoles() / moles;
        const auto mixed = mixedFractionOnCurve(curve, se,
            zone.massKg() / zoneMoles(), massKg / moles);
        // The same moles out as came in (constant volume, pressure and
        // temperature), at the composition the port is shown.
        const ScavengeOutflowDensities mean {
            o2 * mO2 / massKg, n2 * mN2 / massKg, 0.0, burned * mBurned / massKg };
        const auto share = residualOutflowShare(mixed, zone.massKg(), massKg,
            airMolesPerStep * massKg / moles);
        const auto leaving = scavengedOutflowFractions(mean, zone, share);
        const auto leavingMolarMass = 1.0
            / (leaving.oxygen / mO2 + leaving.inert / mN2 + leaving.burned / mBurned);
        const auto outKg = airMolesPerStep * leavingMolarMass;
        o2 -= leaving.oxygen * outKg / mO2;
        n2 -= leaving.inert * outKg / mN2;
        burned -= leaving.burned * outKg / mBurned;
        drawResidualZoneThroughExhaust(zone, outKg, share, massKg);
        worst = std::max(worst,
            std::abs(n2 / (inertPerOxygen * (o2 + oxygenPerBurned * burned)) - 1.0));
    }
    if (worstNitrogenError != nullptr) *worstNitrogenError = worst;
    return 1.0 - zoneMoles() / (o2 + n2 + burned);
}

void blairsScavengingCurveIsTraced() {
    const ScavengeCurve yam14 { true, 2.9204e-2, -1.0508, -0.34226 };
    const ScavengeCurve scre { true, 1.6182e-2, -1.1682, -0.28773 };
    const ScavengeCurve gpbdef { true, 8.0384e-2, -1.7861, 0.29291 };
    const auto law = [](const ScavengeCurve& c, double sr) {
        return 1.0 - std::exp(c.k0 + c.k1 * sr + c.k2 * sr * sr);
    };
    // The inverse is the curve's own: SE -> SR -> SE.
    for (const auto& curve : { yam14, scre, gpbdef }) {
        for (const auto sr : { 0.3, 0.8, 1.4, 2.2 }) {
            const auto back = scavengeRatioOnCurve(curve, law(curve, sr));
            require(std::abs(back - sr) < 1.0e-9, "SR_v from SE_v inverts Eq. 3.3.3");
        }
    }
    // Eq. 3.3.12 is 1 - dSE/dSR: a finite difference of the curve agrees.
    for (const auto sr : { 0.4, 1.0, 1.6 }) {
        const auto h = 1.0e-6;
        const auto slope = (law(yam14, sr + h) - law(yam14, sr - h)) / (2.0 * h);
        require(std::abs(exhaustPortPurityOnCurve(yam14, sr) - (1.0 - slope)) < 1.0e-6,
            "the exit purity is one less the curve's slope");
    }
    // At low SR_v the fitted curves rise faster than perfect displacement
    // (YAM14's slope is 1.07 at its SE_v = 0, GPBDEF's 1.79), which no
    // cylinder can: the purity there is below zero and is held at zero, the
    // displacement bound, so the rig trails the fit a little and rejoins it
    // as the slope falls under one (YAM14: 0.004 at SR_v 0.25-0.5, 0.002 at
    // 1.0, 0.001 at 1.5; SCRE 0.014, 0.008, 0.004). GPBDEF's slope stays
    // above one to SR_v 0.4: checked within the bounds only.
    for (const auto& [name, curve] : { std::pair { "YAM14", yam14 }, std::pair { "SCRE", scre },
             std::pair { "GPBDEF", gpbdef } }) {
        const auto offset = scavengeRatioOnCurve(curve, 0.0);
        const auto traced = std::string_view(name) != "GPBDEF";
        for (const auto sr : { 0.25, 0.5, 1.0, 1.5, 2.0 }) {
            auto nitrogen = 0.0;
            const auto se = scavengeConstantVolumeOnCurve(curve, sr, 20'000, &nitrogen);
            const auto expected = law(curve, sr + offset);
            std::cout << "  " << name << " SR_v " << sr << ": rig SE_v " << se
                      << " (curve " << expected << ", mixing " << perfectMixingEfficiency(sr)
                      << "), N2 error " << nitrogen << '\n';
            require(se <= perfectDisplacementEfficiency(sr) + 1.0e-9
                    && se >= perfectMixingEfficiency(sr) - 1.0e-9,
                "the rig stays between displacement and mixing");
            if (traced && sr >= 1.5)
                require(std::abs(se - expected) < 5.0e-3, "the rig traces Blair's measured curve");
            else if (traced)
                require(std::abs(se - expected) < 2.0e-2, "and trails it by little where the fit outruns displacement");
            require(nitrogen < 1.0e-9, "and keeps its element balance");
        }
    }
    // A short-circuiting cylinder (YAM12: log slope -0.84 at SR_v 0) would send
    // fresh charge out first; the zone cannot, so it is held at mixing there,
    // then rejoins its curve once the curve's purity falls under the
    // cylinder's (SE_v 0.684 against 0.681 at SR_v 1; mixing 0.632).
    const ScavengeCurve yam12 { true, -1.4568e-2, -0.84285, -0.28438 };
    require(mixedFractionOnCurve(yam12, 0.1, 0.0287, 0.0288) == 1.0,
        "a purity above the cylinder's is held at mixing");
    const auto se12 = scavengeConstantVolumeOnCurve(yam12, 1.0, 20'000);
    std::cout << "  YAM12 SR_v 1: rig SE_v " << se12 << " (curve " << law(yam12, 1.0)
              << ", mixing " << perfectMixingEfficiency(1.0) << ")\n";
    require(se12 > perfectMixingEfficiency(1.0) + 1.0e-2 && std::abs(se12 - law(yam12, 1.0)) < 5.0e-3,
        "YAM12 leaves mixing and rejoins its curve");
}

void theScavengedCylinderKeepsItsNitrogenBalance() {
    auto mixing = catalogueTwoStroke();
    mixing.twoStroke.scavengeLoopLengthRatio = 0.0;
    const auto mixed = worstNitrogenBalanceError(mixing, 7'000.0);
    const auto scavenged = worstNitrogenBalanceError(catalogueTwoStroke(), 7'000.0);
    std::cout << "worst nitrogen balance error at 7,000 rpm WOT: perfect mixing "
              << mixed << ", loop scavenging " << scavenged << '\n';
    require(mixed < 1.0e-3,
        "a perfectly mixed cylinder keeps the air's nitrogen with its oxygen");
    require(scavenged < 1.0e-3,
        "a loop-scavenged cylinder keeps the air's nitrogen with its oxygen");
}

/** Gas leaving a single-temperature cylinder leaves at that temperature and
 *  pressure, whatever it is made of. The scavenging bias used to present the
 *  biased composition at the cylinder's own density and energy density; with
 *  species whose heat capacities differ, that is a different gas -- colder or
 *  hotter, at another pressure -- and every kilogram expelled carried the
 *  mean's specific energy instead of its own (audit 2026-11-24). The port state
 *  is now built from the cylinder's pressure and temperature. */
void theExpelledResidualLeavesAtTheCylindersState() {
    const gasdynamics::EulerMixtureModel model;
    constexpr double pressurePa = 400'000.0;
    constexpr double temperatureK = 1'300.0;
    // A cylinder half-way through its window: fresh charge with its fuel, and
    // the stoichiometric residual (47.0 mol N2 a 17 mol of products).
    gasdynamics::GasComposition cylinder;
    cylinder.massFractions = { 0.110, 0.725, 0.005, 0.160 };
    gasdynamics::GasComposition residual;
    residual.massFractions = { 0.0, 0.7193, 0.0, 0.2807 };
    constexpr double share = 0.6;
    gasdynamics::GasComposition leaving;
    for (std::size_t i = 0; i < leaving.massFractions.size(); ++i)
        leaving.massFractions[i] = (1.0 - share) * cylinder.massFractions[i]
            + share * residual.massFractions[i];

    const auto held = model.conservativeFromPressureTemperature(
        pressurePa, temperatureK, 0.0, cylinder);
    require(held.has_value(), "the cylinder's state is physical");
    // The old way: the cylinder's density and energy density, re-apportioned.
    auto reapportioned = *held;
    const auto density = held->densityKgPerM3();
    for (std::size_t i = 0; i < leaving.massFractions.size(); ++i)
        reapportioned.speciesMassDensityKgPerM3[i] = density * leaving.massFractions[i];
    const auto old = model.primitiveFromConservative(reapportioned);
    // The new way: the cylinder's pressure and temperature, the port's gas.
    const auto port = model.conservativeFromPressureTemperature(
        pressurePa, temperatureK, 0.0, leaving);
    require(old.has_value() && port.has_value(), "both port states are physical");
    const auto now = model.primitiveFromConservative(*port);
    require(now.has_value(), "the port state recovers");
    std::cout << "  residual-biased port gas at the cylinder's energy density reads "
              << old->temperatureK << " K, " << old->pressurePa / 1'000.0
              << " kPa; built from p and T it reads " << now->temperatureK << " K, "
              << now->pressurePa / 1'000.0 << " kPa (cylinder " << temperatureK
              << " K, " << pressurePa / 1'000.0 << " kPa)\n";
    require(std::abs(old->temperatureK - temperatureK) > 1.0,
        "the re-apportioned state is a different gas (the original issue)");
    require(std::abs(now->temperatureK - temperatureK) < 1.0e-6
            && std::abs(now->pressurePa / pressurePa - 1.0) < 1.0e-9,
        "the port gas leaves at the cylinder's temperature and pressure");
}

// A carburettor is checked against the convention its jets are stamped with
// and against one real engine's numbers, never against its own output.
struct CarburettorRig final {
    CarburettorConfig carburettor {};
    FuelConfig fuel {};
    // The RD350LC-like twin, per cylinder: 173.5 cc on a 26 mm carburettor.
    double throttleDiameterMm { 26.0 };
    double displacementPerCylinderM3 { 173.5e-6 };
    double airDensityKgPerM3 { 1.2 };

    CarburettorRig() { carburettor.enabled = true; }

    /** Air crossing one carburettor, from what the cylinder swallows. */
    [[nodiscard]] double airFlowKgPerSecond(double rpm, double deliveryRatio) const {
        return displacementPerCylinderM3 * deliveryRatio * (rpm / 60.0)
            * airDensityKgPerM3;
    }

    [[nodiscard]] CarburettorMetering run(CarburettorState& state,
                                          double airFlowKgPerSecond,
                                          double crankcaseKpa,
                                          double throttleFraction,
                                          double dtSeconds) const {
        return CarburettorModel::meter(carburettor, fuel, state, airFlowKgPerSecond,
            airDensityKgPerM3, 101.325, crankcaseKpa, throttleDiameterMm,
            throttleFraction, openAreaM2(throttleFraction), slideAreaM2(throttleFraction), dtSeconds);
    }

    // The bore as the simulator opens it: the slide on a 1.3 law, the idle
    // passages' 3 mm2 and the 0.26 mm2 leak beside it, at 0.72.
    static constexpr double dischargeCoefficient { 0.72 };
    [[nodiscard]] double slideAreaM2(double throttleFraction) const {
        const auto radiusM = throttleDiameterMm * 0.0005;
        return dischargeCoefficient * 3.14159265358979323846 * radiusM * radiusM
            * std::pow(std::clamp(throttleFraction, 0.0, 1.0), 1.3);
    }
    [[nodiscard]] double openAreaM2(double throttleFraction) const {
        return slideAreaM2(throttleFraction) + dischargeCoefficient * (3.0 + 0.26) * 1.0e-6;
    }
    /** Air an orifice of the bore's open area passes into a crankcase at
     *  `crankcaseKpa`. */
    [[nodiscard]] double orificeAirKgPerSecond(double throttleFraction, double crankcaseKpa) const {
        return openAreaM2(throttleFraction)
            * std::sqrt(2.0 * airDensityKgPerM3 * (101.325 - crankcaseKpa) * 1'000.0);
    }

    /** Air-fuel ratio from the fuel a settled carburettor delivers. */
    [[nodiscard]] double settledAirFuelRatio(double airFlowKgPerSecond,
                                             double crankcaseKpa,
                                             double throttleFraction) const {
        CarburettorState state;
        constexpr double dt = 1.0e-4;
        auto fuelKgPerSecond = 0.0;
        const auto molarMassKg = fuel.molarMassGramsPerMole * 0.001;
        // Long enough for the wall film to stop taking a share.
        for (auto step = 0; step < 20'000; ++step) {
            const auto metering = run(state, airFlowKgPerSecond, crankcaseKpa,
                throttleFraction, dt);
            if (step >= 19'000)
                fuelKgPerSecond += metering.deliveredMoles * molarMassKg / dt;
        }
        fuelKgPerSecond /= 1'000.0;
        return fuelKgPerSecond > 0.0 ? airFlowKgPerSecond / fuelKgPerSecond : 1.0e9;
    }
};

void aJetPassesItsStampedNumber() {
    // A jet's number is cc/min of test fluid under one metre of head, and the
    // velocity a metre of head gives is sqrt(2 g h) whatever the fluid weighs.
    // Putting the modelled jet back under that head must return the number.
    constexpr double dischargeCoefficient = 0.80;
    for (const auto flowNumber : { 20.0, 35.0, 180.0, 280.0, 420.0 }) {
        const auto areaM2 = CarburettorModel::jetAreaM2(flowNumber, dischargeCoefficient);
        const auto velocityMps = std::sqrt(2.0 * 9.80665 * 1.0);
        const auto volumeFlowCcPerMinute =
            dischargeCoefficient * areaM2 * velocityMps * 1.0e6 * 60.0;
        require(std::abs(volumeFlowCcPerMinute - flowNumber) < 1.0e-9 * flowNumber,
            "a jet under one metre of head passes its stamped number");
    }
    require(CarburettorModel::jetAreaM2(0.0, 0.8) == 0.0,
        "an absent jet has no area");
}

void theTwoCircuitsHandOverWithoutBeingBlended() {
    const CarburettorRig rig;
    CarburettorState idleState;
    // Idle: the slide is shut, the crankcase is pumping well below ambient.
    const auto idleAir = rig.airFlowKgPerSecond(1'300.0, 0.35);
    const auto idle = rig.run(idleState, idleAir, 80.0, 0.0, 1.0e-4);
    require(idle.mainMoles == 0.0,
        "the main circuit passes nothing at idle: the venturi cannot lift the fuel");
    require(idle.pilotMoles > 0.0, "the pilot circuit carries the idle");

    CarburettorState wideState;
    // Full throttle: a two-stroke's crankcase pumps at about ambient, so the
    // pilot has no drop left to work with.
    const auto wideAir = rig.airFlowKgPerSecond(8'000.0, 0.9);
    const auto wide = rig.run(wideState, wideAir, 101.325, 1.0, 1.0e-4);
    require(wide.pilotMoles == 0.0,
        "the pilot circuit passes nothing at full throttle: its drop has gone");
    require(wide.mainMoles > 0.0, "the main circuit carries full throttle");
    require(wide.venturiDepressionKpa > 1.5 && wide.venturiDepressionKpa < 3.5,
        "the full-throttle venturi depression is the couple of kPa a 26 mm bore gives");
}

void theDefaultJetsGiveTheRealEngineItsMixture() {
    const CarburettorRig rig;
    // The one reference that is not the simulator's own output: a 280 main is
    // what the bike runs, and it has to come out at a usable full-load mixture.
    const auto wideOpenAfr = rig.settledAirFuelRatio(
        rig.airFlowKgPerSecond(8'000.0, 0.9), 101.325, 1.0);
    std::cout << "  full throttle, 8,000 rpm: AFR " << wideOpenAfr << '\n';
    require(wideOpenAfr > 11.5 && wideOpenAfr < 14.5,
        "the stock main jet gives a full-load mixture a two-stroke can run");
    // At idle the air is what the bike's idle path passes, not a share of
    // what the cylinder could swallow: its 3 mm2 per carburettor, at the idle
    // governor's neutral opening, plus the 26 mm slide's 0.26 mm2 leak, under
    // the crankcase's 21 kPa.
    const auto idleAirKgPerSecond = 0.72
        * (3.0 * carburettorPilotSizingIdleOpening + 0.26) * 1.0e-6
        * std::sqrt(2.0 * rig.airDensityKgPerM3 * (101.325 - 80.0) * 1'000.0);
    const auto idleAfr = rig.settledAirFuelRatio(idleAirKgPerSecond, 80.0, 0.0);
    std::cout << "  idle, 1,300 rpm: AFR " << idleAfr << '\n';
    require(idleAfr > 11.0 && idleAfr < 17.0,
        "the stock pilot jet idles in the band a carburetted two-stroke idles in");
}

void aPlainJetRichensAsTheEngineBreathesHarder() {
    const CarburettorRig rig;
    // The lift of the jet above the bowl is a fixed head the depression has to
    // beat, so it costs a larger share of a small depression than of a big
    // one. That is the plain-jet characteristic, and it is why a real
    // carburettor needs an emulsion tube at the top of the range.
    auto previousAfr = 0.0;
    for (const auto rpm : { 3'000.0, 4'500.0, 6'000.0, 8'000.0 }) {
        const auto afr = rig.settledAirFuelRatio(
            rig.airFlowKgPerSecond(rpm, 0.9), 101.325, 1.0);
        if (previousAfr > 0.0)
            require(afr < previousAfr,
                "a plain main jet richens as the air flow rises");
        previousAfr = afr;
    }
}

void theJetsAndTheScrewsDoWhatTheyAreFor() {
    CarburettorRig rig;
    const auto wideAir = rig.airFlowKgPerSecond(8'000.0, 0.9);
    const auto stockAfr = rig.settledAirFuelRatio(wideAir, 101.325, 1.0);
    // A jet's area goes with its number, and so does the fuel it passes.
    rig.carburettor.mainJetFlowNumber = 560.0;
    const auto doubledAfr = rig.settledAirFuelRatio(wideAir, 101.325, 1.0);
    require(doubledAfr < stockAfr * 0.55 && doubledAfr > stockAfr * 0.45,
        "doubling the main jet's number halves the air-fuel ratio");
    rig.carburettor.mainJetFlowNumber = 280.0;

    // The air screw bleeds air into the pilot circuit, which leans the idle.
    const auto idleAir = rig.airFlowKgPerSecond(1'300.0, 0.35);
    const auto nominalIdleAfr = rig.settledAirFuelRatio(idleAir, 80.0, 0.0);
    rig.carburettor.airScrewTurns = 3.0;
    const auto openIdleAfr = rig.settledAirFuelRatio(idleAir, 80.0, 0.0);
    require(openIdleAfr > nominalIdleAfr,
        "opening the air screw leans the idle");
    rig.carburettor.airScrewTurns = 0.75;
    const auto closedIdleAfr = rig.settledAirFuelRatio(idleAir, 80.0, 0.0);
    require(closedIdleAfr < nominalIdleAfr,
        "closing the air screw richens the idle");
}

void theNeedleClipMovesTheMiddleAndNotTheTop() {
    CarburettorConfig rich;
    CarburettorConfig lean;
    rich.needleClipPosition = 2.0;
    lean.needleClipPosition = 4.0;
    // The slide's gap at 40 % of the venturi's area: part throttle.
    const auto richMid = CarburettorModel::needleOpenFraction(rich, 0.4);
    const auto leanMid = CarburettorModel::needleOpenFraction(lean, 0.4);
    require(richMid > leanMid, "a lower clip holds the needle higher and richens mid-throttle");
    // Wide open the slide's gap is wider than the venturi (0.72 over 0.64).
    require(CarburettorModel::needleOpenFraction(rich, 1.125) == 1.0
        && CarburettorModel::needleOpenFraction(lean, 1.125) == 1.0,
        "the clip position does not touch full throttle, where the main jet meters");
    CarburettorConfig middle;
    require(CarburettorModel::needleOpenFraction(middle, 0.0) == 0.0,
        "the needle shuts the needle jet with the slide down");
    auto previous = -1.0;
    for (const auto ratio : { 0.0, 0.2, 0.4, 0.6, 0.8, 1.0, 1.2 }) {
        const auto open = CarburettorModel::needleOpenFraction(middle, ratio);
        require(open >= previous, "the needle jet opens monotonically with the slide");
        previous = open;
    }
}

void thePartThrottleMixtureHoldsWhatFullThrottleGives() {
    // The slide part-way down is the throat, and the needle jet sits in its
    // gap. Read off the whole venturi instead, the main circuit drew a few
    // tens of pascals at 10 % -- under the jet's lift -- and a designed
    // two-stroke stalled lean at 1, 10 and 20 % (lambda 2-7; journal
    // 2026-11-09). The crankcase stands at 95 kPa so the pilot barely draws:
    // this is the main circuit's mixture.
    const CarburettorRig rig;
    const auto wideOpenAfr = rig.settledAirFuelRatio(
        rig.airFlowKgPerSecond(8'000.0, 0.9), 101.325, 1.0);
    for (const auto throttle : { 0.10, 0.20, 0.40, 0.60 }) {
        const auto afr = rig.settledAirFuelRatio(rig.orificeAirKgPerSecond(throttle, 95.0), 95.0, throttle);
        std::cout << "  " << throttle * 100.0 << " % throttle, 95 kPa crankcase: AFR " << afr
                  << " (full throttle " << wideOpenAfr << ")\n";
        require(afr > 0.75 * wideOpenAfr && afr < 1.25 * wideOpenAfr,
            "the main circuit holds the full-throttle mixture at part throttle");
    }
}

void theWallFilmKeepsEveryMoleItTakes() {
    const CarburettorRig rig;
    const auto wideAir = rig.airFlowKgPerSecond(8'000.0, 0.9);
    CarburettorState state;
    auto metered = 0.0;
    auto delivered = 0.0;
    constexpr double dt = 1.0e-4;
    for (auto step = 0; step < 2'000; ++step) {
        const auto metering = rig.run(state, wideAir, 101.325, 1.0, dt);
        metered += metering.meteredMoles;
        delivered += metering.deliveredMoles;
    }
    const auto accounted = delivered + state.wallFilmMoles;
    require(std::abs(accounted - metered) < 1.0e-12 * std::max(1.0, metered),
        "every mole the jets passed is in the charge or still on the wall");

    // The stumble: the first charge after a tip-in is short of what the jets
    // metered, because the bore is being wetted before it is fed.
    CarburettorState fresh;
    const auto first = rig.run(fresh, wideAir, 101.325, 1.0, dt);
    require(first.deliveredMoles < first.meteredMoles,
        "a dry bore keeps part of the first fuel it is given");
    require(fresh.wallFilmMoles > 0.0, "that fuel is on the wall, not lost");

    // Metering is an amount per step, so the solver's rate cannot change it.
    CarburettorState coarse;
    CarburettorState fine;
    auto coarseMetered = 0.0;
    auto fineMetered = 0.0;
    for (auto step = 0; step < 100; ++step)
        coarseMetered += rig.run(coarse, wideAir, 101.325, 1.0, 1.0e-4).meteredMoles;
    for (auto step = 0; step < 400; ++step)
        fineMetered += rig.run(fine, wideAir, 101.325, 1.0, 0.25e-4).meteredMoles;
    require(std::abs(fineMetered - coarseMetered) < 1.0e-12 * coarseMetered,
        "four times the substeps meter the same fuel: this is not a rate gain");
}

} // namespace

/** From two cylinders up, with a crankcase each, a two-stroke's cylinder pass
 *  and publish run on the worker pool; a run must not move by one bit with
 *  it (from eight up, the four-strokes' pass). Cranked, idled (its misfires draw the PRNG) and
 *  opened wide, against the same engine with no pool (journal 2026-11-20). */
void theWorkersLeaveARunBitIdentical() {
    EngineSpec spec;
    spec.name = "Designed V4 two-stroke";
    spec.cycle = EngineCycle::twoStroke;
    spec.use = EngineUse::roadMotorcycle;
    spec.layout = EngineLayout::vLayout;
    spec.cylinderCount = 4U;
    spec.bankAngleDegrees = 90.0;
    spec.boreMm = 54.0;
    spec.strokeMm = 54.0;
    const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value(), "a V4 two-stroke designs: " + designed.error);
    // Both pistons together, so their sparks fall in one sub-step: the one
    // case where the PRNG's draw order could race.
    auto bigBang = catalogueTwoStroke();
    bigBang.name += " (both cylinders together)";
    bigBang.cylinders[1].crankOffsetDegrees = bigBang.cylinders[0].crankOffsetDegrees;
    normaliseEngineConfig(bigBang);
    require(!validateEngineConfig(bigBang), "a twin firing both cylinders together is valid");
    // From eight cylinders up the pass is the four-strokes' (a PRNG each).
    spec.name = "Designed V8 two-stroke";
    spec.cylinderCount = 8U;
    const auto designedEight = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designedEight.config.has_value(), "a V8 two-stroke designs: " + designedEight.error);
    for (const auto& config : { catalogueTwoStroke(), bigBang, *designed.config, *designedEight.config }) {
        EngineSimulatorOptions serialOptions;
        serialOptions.intakeWorkerCount = 0;
        EngineSimulatorOptions pooledOptions;
        pooledOptions.intakeWorkerCount = 3;
        const auto serial = std::make_unique<Rig>(config, serialOptions);
        const auto pooled = std::make_unique<Rig>(config, pooledOptions);
        require(serial->simulator->intakeWorkerCount() == 0
                && pooled->simulator->intakeWorkerCount() > 0,
            config.name + ": the comparison needs one serial and one pooled simulator");
        auto identical = true;
        // Cranked shut until it runs, as the designer's probe cranks it.
        auto caught = false;
        for (auto frame = 0; frame < 9 * 240 && identical; ++frame) {
            const auto t = frame * frameSeconds;
            caught = caught || serial->simulator->state().rpm > 1'000.0;
            EngineControls controls;
            controls.ignitionEnabled = true;
            controls.starterEngaged = !caught && t < 5.0;
            controls.throttle = t > 6.5 ? 1.0 : 0.0;
            const auto& a = serial->simulator->step(frameSeconds, controls).state;
            const auto& b = pooled->simulator->step(frameSeconds, controls).state;
            identical = std::bit_cast<std::uint64_t>(a.angularVelocityRadPerSecond)
                    == std::bit_cast<std::uint64_t>(b.angularVelocityRadPerSecond)
                && std::bit_cast<std::uint64_t>(a.manifoldPressureKpa)
                    == std::bit_cast<std::uint64_t>(b.manifoldPressureKpa)
                && std::bit_cast<std::uint64_t>(a.exhaustBackPressureKpa)
                    == std::bit_cast<std::uint64_t>(b.exhaustBackPressureKpa)
                && std::bit_cast<std::uint64_t>(a.netTorqueNm)
                    == std::bit_cast<std::uint64_t>(b.netTorqueNm)
                && std::bit_cast<std::uint64_t>(a.gasInternalEnergyJoules)
                    == std::bit_cast<std::uint64_t>(b.gasInternalEnergyJoules)
                && a.commandedSparkEventCount == b.commandedSparkEventCount
                && a.misfireEventCount == b.misfireEventCount;
        }
        const auto& state = serial->simulator->state();
        std::cout << config.name << ": " << state.rpm << " rpm, " << state.misfireEventCount
                  << " misfires of " << state.commandedSparkEventCount << " sparks\n";
        require(identical, config.name + ": the worker pool leaves a fired run bit-identical");
        require(state.misfireEventCount > 0 && state.rpm > 1'500.0,
            config.name + ": the comparison ran, misfired at idle and opened up");
    }
}

int main(int argc, char** argv) {
    if (argc >= 3 && std::string_view(argv[1]) == "--trace") {
        auto single = false;
        auto exhaustCellM = 0.0;
        auto cylinderPortBtdc = 0.0;
        for (auto index = 3; index < argc; ++index) {
            if (std::string_view(argv[index]) == "--single") single = true;
            if (std::string_view(argv[index]) == "--exhaust-cell" && index + 1 < argc)
                exhaustCellM = std::stod(argv[++index]);
            else if (std::string_view(argv[index]) == "--cylinder-port" && index + 1 < argc)
                cylinderPortBtdc = std::stod(argv[++index]);
        }
        return trace(std::stod(argv[2]), single, exhaustCellM, cylinderPortBtdc);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--nitrogen") {
        theResidualZoneGivesTheClassicalLaws();
        blairsScavengingCurveIsTraced();
        theScavengedCylinderKeepsItsNitrogenBalance();
        theExpelledResidualLeavesAtTheCylindersState();
        return EXIT_SUCCESS;
    }
    portsFollowThePiston();
    configurationIsChecked();
    missingCrankOffsetsFollowTheCycle();
    thePowerValveLowersThePortAtLowSpeed();
    everyTwoStrokeFieldSurvivesAFile();
    aCylinderPortOnlyBreathesAroundTopDeadCentre();
    loadIsTheDeliveredCharge();
    catalogueTwinIdles();
    catalogueTwinMakesItsTorque();
    scavengingIsCoupledFinely();
    theScavengingLoopIsASwitch();
    portDurationIsNotTheOpeningAngle();
    scavengingLawBracketsTheClassicalBounds();
    theResidualZoneGivesTheClassicalLaws();
    blairsScavengingCurveIsTraced();
    theScavengedCylinderKeepsItsNitrogenBalance();
    theExpelledResidualLeavesAtTheCylindersState();
    aJetPassesItsStampedNumber();
    theTwoCircuitsHandOverWithoutBeingBlended();
    theDefaultJetsGiveTheRealEngineItsMixture();
    aPlainJetRichensAsTheEngineBreathesHarder();
    theJetsAndTheScrewsDoWhatTheyAreFor();
    theNeedleClipMovesTheMiddleAndNotTheTop();
    thePartThrottleMixtureHoldsWhatFullThrottleGives();
    theWallFilmKeepsEveryMoleItTakes();
    theWorkersLeaveARunBitIdentical();
    std::cout << "two-stroke: ok\n";
    return EXIT_SUCCESS;
}
