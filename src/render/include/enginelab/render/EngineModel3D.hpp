#pragma once

#include <enginelab/foundation/EngineTypes.hpp>
#include <enginelab/physics/MechanicalKinematics.hpp>
#include <enginelab/render/DuctLayout3D.hpp>
#include <enginelab/render/Mesh.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace enginelab::render {

/** Surface families the renderer knows how to shade. */
enum class SceneMaterial : std::uint8_t {
    steel,
    forged,
    piston,
    intakeValve,
    exhaustValve,
    blockShell,
    headShell,
    intakeFlow,
    exhaustPipe,
    flame,
    /** Turbine and compressor housings: translucent in X-ray, so the wheels show. */
    turboHousing,
    /** An injector's fuel spray, the nitrous kit's: translucent. */
    spray,
    /** A spark plug's insulator: white porcelain. */
    ceramic,
    /** A scooter's drive belt. */
    rubber,
    /** Painted covers over the cams: a shell, like the head. */
    coverShell,
    /** Ribs, fins, flanges and bolts cast or fixed on the shells: drawn in the
        solid view only, where they would hide the mechanism in X-ray. */
    castDetail,
    /** A silencer's or a resonator's shell: brushed stainless. */
    silencer,
    /** A catalyst's shell, darkened by its heat. */
    catalyst,
    /** Flanges, welds and seams of the exhaust: hidden in the gas-flow layer,
        which colours the pipes under them. */
    exhaustDetail,
};
inline constexpr std::size_t sceneMaterialCount = 19;

/** Bits for the view layers (All / Combustion / Mechanical / Gas flow). */
enum SceneLayer : std::uint8_t {
    layerStructure = 1U << 0U,
    layerMechanism = 1U << 1U,
    layerValves = 1U << 2U,
    layerCombustion = 1U << 3U,
    layerIntake = 1U << 4U,
    layerExhaust = 1U << 5U,
};

/** One draw: a mesh with a material, drawn once per frame with a transform. */
struct ScenePart final {
    Mesh mesh;
    SceneMaterial material { SceneMaterial::steel };
    std::uint8_t layers { layerMechanism };
    /** For a duct, where each vertex sits along its centreline: 0 at the
        inlet, 1 at the outlet. Empty for every other part. */
    std::vector<float> stations {};
};

struct SceneInstance final {
    std::uint16_t part {};
    Mat4 transform;
    /** Flame strength or flow glow, 0..1; 1 for plain parts. */
    float intensity { 1.0F };
};

/** 32 ones: the default of a per-cylinder multiplier. */
[[nodiscard]] constexpr std::array<float, 32> unitPerCylinder() noexcept {
    std::array<float, 32> ones {};
    for (auto& one : ones) one = 1.0F;
    return ones;
}

struct ScenePoseInput final {
    /** Primary crank angle over the 720-degree domain, as the simulator reports it. */
    double crankAngleDegrees {};
    /** Strength of each cylinder's current burn, 0..1 (0 = misfire or cut). */
    std::array<float, 32> combustion {};
    /** Engine speed and throttle. */
    double rpm {};
    double throttle {};
    /** VTEC: bit i set while cylinder i runs its high cam (EngineState). */
    std::uint32_t vtecHighCylinderMask {};
    /** Strength of the flame at the exhaust outlets, 0..1 (afterfire). */
    float afterfire {};
    /** Each outlet flame's own strength, 0..1, in outletFlameDucts() order;
        a negative entry, or a flame past the array, takes `afterfire`. */
    std::array<float, 16> outletAfterfire { -1.0F, -1.0F, -1.0F, -1.0F, -1.0F, -1.0F, -1.0F, -1.0F,
                                            -1.0F, -1.0F, -1.0F, -1.0F, -1.0F, -1.0F, -1.0F, -1.0F };
    /** Turbocharger shaft angle, degrees. */
    double turboShaftDegrees {};
    /** Gearbox input shaft angle, degrees, never wrapped: each output gear
        turns at its own ratio of it. */
    double gearboxInputDegrees {};
    /** The engaged gear: 0 for first, -1 for neutral, -2 for reverse. */
    int engagedGear { -1 };
    /** The gear left, and how far the change to `engagedGear` is, 0..1. */
    int previousGear { -1 };
    float shiftBlend { 1.0F };
    /** How shut the clutch is, 0 open to 1 (EngineState::clutchPressure). */
    float clutchEngagement { 1.0F };
    /** A belt variator's ratio, input over output; 0 takes its lowest gear. */
    double variatorRatio {};
    /** Its driven pulley's angle, what stands after its clutch (a scooter's
        drum) and its belt's run, degrees and mm, never wrapped: integrated,
        for the ratio moves. */
    double drivenPulleyDegrees {};
    double gearboxOutputDegrees {};
    double beltTravelMm {};
    /** A two-stroke's power valve, 0 shut to 1 open. */
    double powerValveOpening { 1.0 };
    /** How many cylinders the engine brake holds (EngineState): the first
        ones, their exhaust valve cracked open around firing TDC. */
    std::uint32_t engineBrakeCylinders { 0 };
    /** The picture is strobed (slowed down or frozen): what happens once a
        cycle (the injector's spray, the spark) is drawn only then, so
        nothing flickers in the live view. */
    bool cycleDetail { false };
    /** The ECU's spark advance, degrees before firing top dead centre
        (EngineState): where each cylinder's flame kernel starts (with its
        ignition offset) and, strobed, where its plug sparks. For a diesel,
        the start of injection. */
    double ignitionAdvanceDegrees { 15.0 };
    /** The ECU fires the plugs (spark enabled, no cut). */
    bool sparkEnabled { false };
    /** Each cylinder's injector open time over its cycle (CylinderState). */
    std::array<float, 32> injectorDuty {};
    /** Each cylinder's variable cam timing (CylinderState): crank degrees its
        intake and exhaust lobes are advanced, and its lift multiplier. */
    std::array<float, 32> intakeCamAdvanceDegrees {};
    std::array<float, 32> exhaustCamAdvanceDegrees {};
    std::array<float, 32> valveLiftMultiplier { unitPerCylinder() };
    /** The turbochargers' common wastegate, 0 shut to 1 open, and the flow
        through their blow-off valve, kg/s (EngineState). */
    double wastegateOpening {};
    double blowOffMassFlowKgPerSecond {};
    /** The active exhaust valves' butterfly stroke, 0 shut to 1 open. */
    double exhaustValveStroke { 1.0 };
    /** The nitrous kit's flow, kg/s of liquid nitrous (0 while it does not spray). */
    double nitrousMassFlowKgPerSecond {};
};

struct SceneBounds final {
    Vec3 minimum;
    Vec3 maximum;

    [[nodiscard]] Vec3 centre() const noexcept { return (minimum + maximum) * 0.5F; }
    [[nodiscard]] float diagonal() const noexcept { return length(maximum - minimum); }
};

/** A laid-out intake or exhaust duct and the part that draws it. */
struct SceneDuct final {
    DuctKind kind { DuctKind::exhaustComponent };
    std::uint32_t pathId {};
    std::uint32_t elementId {};
    ExhaustComponentType componentType { ExhaustComponentType::pipe };
    std::uint16_t part {};
    std::vector<Vec3> centreline;
    float authoredLengthMm {};
    /** Outer radius at each centreline point; empty for boxes. */
    std::vector<float> radii;
    /** DuctPiece::opensToAtmosphere, openEnd and openAxis. */
    bool opensToAtmosphere {};
    Vec3 openEnd;
    Vec3 openAxis { 0.0F, 1.0F, 0.0F };
    /** DuctPiece::foldedMm: how much shorter than authored it is drawn. */
    float foldedMm {};
    /** DuctPiece::bores: a throttle body's plates or slides. */
    std::vector<ThrottleBore> bores {};
    /** DuctPiece::detail as a part of its own; 0xFFFF without any. */
    std::uint16_t detailPart { 0xFFFFU };
};

/** What a part is, for the part inspector. */
enum class PartRole : std::uint8_t {
    block,
    head,
    liner,
    crankshaft,
    piston,
    rod,
    intakeValve,
    exhaustValve,
    combustion,
    intakePorts,
    exhaustPorts,
    duct,
    afterfire,
    turbo,
    supercharger,
    /** A cylinder's fuel injector: in its intake port, or in the head for
        direct injection. */
    injector,
    /** The gearbox: case, shafts, gear pairs and selector. */
    gearbox,
    /** A two-stroke's power valve, the blade in its exhaust port's roof. */
    powerValve,
    /** A camshaft with its lobes and sprocket, the timing chain, a VTEC pin. */
    camshaft,
    /** The spark plugs. */
    sparkPlug,
    /** A throttle plate, or a slide carburettor's slide and needle. */
    throttlePlate,
    /** The nitrous kit: bottle, line, plate and its spray. */
    nitrous,
};

struct PartIdentity final {
    PartRole role { PartRole::block };
    /** Index in the configuration's cylinders; -1 when not one cylinder's. */
    int cylinder { -1 };
    /** Index in EngineModel3D::ducts(); -1 when not a duct. */
    int duct { -1 };
    /** Index in EngineModel3D::turbos(); -1 when not a turbocharger. */
    int turbo { -1 };
    /** A camshaft's: true for the exhaust cam. */
    bool exhaust {};
};

/**
 * 3-D engine geometry built from an EngineConfig, in millimetres.
 *
 * World axes: +Y up, +Z along the crankshaft. The simulator resolves the crank
 * mechanism in its own XY plane with Y pointing down the cylinder; the world
 * plane is that plane turned by 180 degrees, so the geometry is not mirrored.
 * Every moving part is placed with evaluateCylinderKinematics(), the same
 * function the simulator uses, so the picture matches the physics for every
 * layout (inline, V, flat, radial, articulated rods).
 */
class EngineModel3D final {
public:
    explicit EngineModel3D(EngineConfig config);

    [[nodiscard]] const std::vector<ScenePart>& parts() const noexcept { return parts_; }
    /** The engine with its ports, runners, plenum and primaries: what the
        engine camera views frame. */
    [[nodiscard]] const SceneBounds& bounds() const noexcept { return bounds_; }
    /** Everything, down to the last exhaust outlet and the air intake mouth. */
    [[nodiscard]] const SceneBounds& systemBounds() const noexcept { return systemBounds_; }
    /** systemBounds() without the turbo's charge pipes: what the exhaust view
        frames. The microphones stand at the camera, so a pipe that is only
        drawn must not move it (up to 1 dB). */
    [[nodiscard]] const SceneBounds& exhaustViewBounds() const noexcept { return exhaustViewBounds_; }
    [[nodiscard]] const std::vector<SceneDuct>& ducts() const noexcept { return ducts_; }
    /** The duct (ducts() index) each outlet flame stands at, in flame order. */
    [[nodiscard]] const std::vector<std::size_t>& outletFlameDucts() const noexcept { return outletFlameDucts_; }
    /** The part of each outlet flame, in the same order. */
    [[nodiscard]] const std::vector<std::uint16_t>& outletFlameParts() const noexcept { return outletFlameParts_; }
    [[nodiscard]] std::size_t cylinderCount() const noexcept { return cylinders_.size(); }
    [[nodiscard]] const EngineConfig& config() const noexcept { return config_; }
    [[nodiscard]] const std::vector<PortAnchor>& intakePorts() const noexcept { return intakePorts_; }
    [[nodiscard]] const std::vector<PortAnchor>& exhaustPorts() const noexcept { return exhaustPorts_; }
    /** Block, heads, crankcase, sump, liners, pulley, flywheel and gearbox, as simple
        solids the ducts must stay out of. */
    [[nodiscard]] const std::vector<EngineSolid>& solids() const noexcept { return solids_; }
    /** How many of solids(), from the first, are the engine's and its
        gearbox's: the turbochargers' and the supercharger's follow. */
    [[nodiscard]] std::size_t engineSolidCount() const noexcept { return engineSolids_; }
    /** The turbochargers as drawn, one per unit an exhaust path feeds. Their
        solids are at the end of solids(). */
    [[nodiscard]] const std::vector<TurboPlacement>& turbos() const noexcept { return turbos_; }
    /** The first turbocharger as drawn; `placed` is false without one. */
    [[nodiscard]] const TurboPlacement& turbo() const noexcept {
        static const TurboPlacement none {};
        return turbos_.empty() ? none : turbos_.front();
    }
    /** Cylinder `index`'s injector: its part, nozzle tip and spray direction. */
    /** Cylinder `index`'s power valve blade; 0xFFFF without one. */
    [[nodiscard]] std::uint16_t powerValvePart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].powerValvePart : std::uint16_t { 0xFFFFU };
    }
    /** Cylinder `index`'s combustion chamber (its flame); 0xFFFF past the end. */
    [[nodiscard]] std::uint16_t flamePart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].flamePart : std::uint16_t { 0xFFFFU };
    }
    /** Cylinder `index`'s exhaust valve; 0xFFFF past the end. */
    [[nodiscard]] std::uint16_t intakeValvePart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].intakeValvePart : std::uint16_t { 0xFFFFU };
    }
    [[nodiscard]] std::uint16_t exhaustValvePart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].exhaustValvePart : std::uint16_t { 0xFFFFU };
    }
    [[nodiscard]] std::uint16_t injectorPart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].injectorPart : std::uint16_t { 0xFFFFU };
    }
    [[nodiscard]] Vec3 injectorTip(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].injectorTip : Vec3 {};
    }
    [[nodiscard]] Vec3 injectorAim(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].injectorAim : Vec3 {};
    }
    /** The camshafts as drawn: an intake and an exhaust per bank of a
        poppet-valve four-stroke (none on a radial, a two-stroke or a rotary). */
    struct CamshaftPlacement final {
        std::uint16_t part {};
        /** A point on its axis (it runs along +Z), z = 0. */
        Vec3 centre;
        bool exhaust {};
        /** The bank's first cylinder: its cam timing turns the shaft. */
        std::size_t cylinder {};
    };
    [[nodiscard]] const std::vector<CamshaftPlacement>& camshafts() const noexcept { return camshafts_; }
    /** A cam's turn about its axis from where it is drawn, radians about +Z,
        at a crank angle and a crank-degree advance of its lobes: half the
        crank's turn, the same way round. */
    [[nodiscard]] float camshaftRadians(double crankAngleDegrees, double advanceDegrees) const noexcept;
    /** Cylinder `index`'s spark (a point at its plug's electrode) and its
        injector's spray; 0xFFFF without one. */
    [[nodiscard]] std::uint16_t sparkPart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].sparkPart : std::uint16_t { 0xFFFFU };
    }
    [[nodiscard]] std::uint16_t sprayPart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].sprayPart : std::uint16_t { 0xFFFFU };
    }
    /** Cylinder `index`'s VTEC lock pin; 0xFFFF without one. */
    [[nodiscard]] std::uint16_t vtecPinPart(std::size_t index) const noexcept {
        return index < cylinders_.size() ? cylinders_[index].vtecPinPart : std::uint16_t { 0xFFFFU };
    }
    /** A part one control turns or slides: a throttle plate or slide, an
        active exhaust valve's butterfly, a wastegate flap, a blow-off
        valve's piston, the nitrous spray. */
    struct ControlPart final {
        enum class Kind : std::uint8_t { throttlePlate, throttleSlide, exhaustValve, wastegate, blowOff, nitrousSpray };
        Kind kind { Kind::throttlePlate };
        std::uint16_t part {};
        /** What holds it and does not move (an exhaust valve's band and
            actuator, a runner's throttle body, a wastegate's canister, a
            blow-off valve's body); 0xFFFF without one. */
        std::uint16_t body { 0xFFFFU };
        /** Index in ducts() (a throttle body, a runner, an exhaust part); -1
            otherwise. */
        int duct { -1 };
        /** Index in turbos() for a wastegate or a blow-off valve; -1 otherwise. */
        int turbo { -1 };
        /** A plate: its centre, the unit flow direction and its spindle.
            A flap: its hinge, the face's normal and the hinge axis, `size`
            its radius. A slide, a piston or a spray: where it sits shut
            (`centre`) and the unit way it opens (`normal`), `size` its travel
            or reach. */
        Vec3 centre;
        Vec3 normal { 0.0F, 1.0F, 0.0F };
        Vec3 hinge { 1.0F, 0.0F, 0.0F };
        float size {};
    };
    [[nodiscard]] const std::vector<ControlPart>& controlParts() const noexcept { return controlParts_; }
    /** Whether `part` is a control's: its moving part, its body or its link. */
    [[nodiscard]] bool controlPiece(std::uint16_t part) const noexcept {
        for (const auto& control : controlParts_)
            if (part == control.part || part == control.body) return true;
        for (const auto& link : links_)
            if (part == link.part) return true;
        return false;
    }
    /** A throttle plate's angle off shut, radians, at a throttle opening 0-1:
        a few degrees at rest (a plate is set off square so it cannot jam in
        its bore), 90 wide open. */
    [[nodiscard]] static float throttlePlateRadians(double throttle) noexcept;
    /** The turbos' charge pipes and cooler as drawn, empty without a turbo
        (or without a way for them), and their parts: what holds the charge,
        then the hoses and the cooler's core. */
    [[nodiscard]] const ChargePiping& chargePiping() const noexcept { return chargePiping_; }
    [[nodiscard]] const std::array<std::uint16_t, 2>& chargeParts() const noexcept { return chargeParts_; }
    /** The supercharger as drawn; `placed` is false without one. Its solid is
        in solids(), after the engine's. */
    [[nodiscard]] const SuperchargerPlacement& supercharger() const noexcept { return supercharger_; }
    /** The impeller's angle about its axis at a crank angle: the crank's
        times the drive ratio, degrees. */
    [[nodiscard]] double superchargerImpellerDegrees(double crankAngleDegrees) const noexcept;

    /** How the gearbox is built, from the shift style. A motorcycle's manual
        box is a drum's too: it has no other. */
    enum class GearboxKind : std::uint8_t {
        /** Synchronised pairs, a fork on a rail for each two, a gear lever. */
        synchromesh,
        /** The same, a hydraulic actuator on each rail and on the clutch. */
        robotised,
        /** Dogs, the forks moved by a drum's tracks, a one-step lever. */
        drum,
        /** Odd gears on a shaft inside the even gears', a clutch for each. */
        dualClutch,
        /** Two pairs of cones and a steel push belt. */
        beltVariator,
        /** A roller variator on the crank, a rubber belt, a spring and a
            centrifugal clutch in its drum at the rear wheel. */
        scooterVariator,
    };

    /** The gearbox as drawn; `placed` is false with fewer than two gears. */
    struct GearboxPlacement final {
        bool placed {};
        GearboxKind kind { GearboxKind::synchromesh };
        /** A point on each shaft axis (both run along +Z), z = 0. */
        Vec3 inputAxis;
        Vec3 outputAxis;
        /** Teeth of each pair, input then output, and where the pair sits on Z. */
        std::vector<int> inputTeeth;
        std::vector<int> outputTeeth;
        std::vector<float> pairZ;
        /** The collar each gear is locked by, where that collar rests in
            neutral, and which way along Z it slides to the gear. */
        std::vector<std::size_t> collarOf;
        std::vector<float> collarRestZ;
        std::vector<float> slide;
        /** Its parts, by what they do; `none` where the kind has no such part. */
        static constexpr std::uint16_t none { 0xFFFFU };
        std::uint16_t casePart { none };
        std::uint16_t inputShaftPart { none };
        /** A dual clutch's hollow shaft: the even gears'. */
        std::uint16_t evenShaftPart { none };
        std::uint16_t outputShaftPart { none };
        std::vector<std::uint16_t> outputGearParts;
        std::vector<std::uint16_t> collarParts;
        std::vector<std::uint16_t> forkParts;
        std::uint16_t drumPart { none };
        std::uint16_t drumTrackPart { none };
        std::uint16_t leverPart { none };
        /** A quickshifter's load cell, on the lever or its rod. */
        std::uint16_t sensorPart { none };
        /** What closes a clutch: one, or a dual clutch's odd and even. */
        std::vector<std::uint16_t> pressurePlateParts;
        /** A variator's half-pulleys, the fixed one then the sliding one. */
        std::array<std::uint16_t, 2> frontPulleyParts { none, none };
        std::array<std::uint16_t, 2> rearPulleyParts { none, none };
        std::vector<std::uint16_t> beltParts;
        std::vector<std::uint16_t> rollerParts;
        std::uint16_t springPart { none };
        std::uint16_t shoesPart { none };
        std::uint16_t clutchDrumPart { none };
        std::uint16_t wheelAxlePart { none };
            /** The rest: actuators, a blipper's motor. */
        std::vector<std::uint16_t> fixedParts;
    };
    /** The radii a variator's belt runs at, front then rear, at a ratio: their
        quotient is the ratio, and the belt keeps its length. Zeros without one. */
    [[nodiscard]] std::pair<float, float> beltRadii(double ratio) const noexcept;
    /** The gear a dual clutch holds ready on its open clutch: the next one up,
        the one below from the last; -1 with none. */
    [[nodiscard]] static int preselectedGear(int engaged, std::size_t gears) noexcept;
    [[nodiscard]] const GearboxPlacement& gearbox() const noexcept { return gearbox_; }
    /** The way the vehicle's rear lies from the engine, horizontal and unit:
        a car's in-line engine has its gearbox and its exhaust's run along +Z;
        a motorcycle's crank lies across the frame, the rear the side its
        gearbox stands on (+X or -X). The exhaust is laid out towards it. */
    [[nodiscard]] Vec3 rear() const noexcept { return rear_; }
    /** Output gear `pair`'s angle about its shaft, radians, for an input shaft
        angle: it turns the other way at the pair's tooth ratio. */
    [[nodiscard]] float outputGearRadians(std::size_t pair, double inputDegrees) const noexcept;

    /** Cycle phase of one cylinder: 0 = firing TDC, 360 = overlap TDC. */
    [[nodiscard]] double cyclePhaseDegrees(std::size_t cylinder, double crankAngleDegrees) const noexcept;

    /** Writes one instance per part. `out` is cleared, never shrunk, so a
        reserved vector does not allocate. */
    void pose(const ScenePoseInput&, std::vector<SceneInstance>& out) const;

    /** Positions used by tests: the wrist pin, crank pin and deck centre of a
        cylinder at a crank angle, in world millimetres. */
    struct CylinderProbe final {
        Vec3 wristPin;
        Vec3 bigEnd;
        Vec3 crownCentre;
        Vec3 deckCentre;
        Vec3 axis;
        float rodLengthMm {};
    };
    [[nodiscard]] CylinderProbe probe(std::size_t cylinder, double crankAngleDegrees) const noexcept;
    /** A main journal drawn on a crankshaft, along +Z (world mm): tests check
        that no rod's big end swings through one. */
    struct JournalSpan final {
        float zStart {};
        float zEnd {};
        float radius {};
    };
    [[nodiscard]] const std::vector<JournalSpan>& mainJournals() const noexcept { return mainJournals_; }

    [[nodiscard]] PartIdentity identify(std::uint16_t part) const noexcept;
    /** The camshafts that drive a cylinder's valves (its bank's, or the engine's). */
    [[nodiscard]] const CamshaftConfig& camshaftsOf(std::size_t cylinder) const noexcept {
        return *cylinders_[std::min(cylinder, cylinders_.size() - 1U)].cams;
    }

private:
    struct Cylinder final {
        Vec3 axis;
        Vec3 exhaustSide;
        float z {};
        float bore {};
        float compressionHeight {};
        Vec3 deckCentre;
        Vec3 chamberCentre;
        double crankOffsetDegrees {};
        const CamshaftConfig* cams {};
        Vec3 intakeValveAxis;
        Vec3 exhaustValveAxis;
        std::uint16_t pistonPart {};
        std::uint16_t rodPart {};
        std::uint16_t intakeValvePart {};
        std::uint16_t exhaustValvePart {};
        std::uint16_t flamePart {};
        std::uint16_t linerPart { 0xFFFFU };
        std::uint16_t runnerPart { 0xFFFFU };
        std::uint16_t injectorPart { 0xFFFFU };
        std::uint16_t sparkPart { 0xFFFFU };
        std::uint16_t sprayPart { 0xFFFFU };
        /** A VTEC lock pin, and how far it slides to lock the high lobe in. */
        std::uint16_t vtecPinPart { 0xFFFFU };
        Vec3 vtecPinSlide;
        /** Where the spark jumps: the plug's electrode, just inside the head. */
        Vec3 sparkPoint;
        /** The spray's reach from the injector tip with the injector open for
            its whole window. */
        float sprayReach {};
        /** A two-stroke's power valve blade, and how far it drops to shut. */
        std::uint16_t powerValvePart { 0xFFFFU };
        Vec3 powerValveDrop;
        /** A two-stroke's: its crank's centre, level with it, and the round
            crankcase, barrel and port windows the structure is drawn round. */
        Vec3 crankCentre;
        Vec3 exhaustWindowCentre;
        /** A two-stroke: the exhaust port's roof, on the cylinder axis. */
        Vec3 exhaustPortRoof;
        Vec3 intakeWindowCentre;
        Vec3 transferWindowCentre;
        Vec3 transferFacing;
        float barrelRadius {};
        float barrelBottom {};
        /** Where the injector sprays from, and the unit direction it sprays. */
        Vec3 injectorTip;
        Vec3 injectorAim;
        /** A rotary's ports, through its housing from the rotor's track:
            `inner` on the track, `mouth` outside, `out` the way it points. */
        struct HousingPort final {
            Vec3 inner;
            Vec3 mouth;
            Vec3 out;
        };
        HousingPort rotaryIntake;
        HousingPort rotaryExhaust;
    };
    struct Throw final {
        Vec3 origin;
        std::size_t referenceCylinder {};
        std::uint16_t part {};
    };

    [[nodiscard]] Vec3 world(double simX, double simY, float z) const noexcept;
    [[nodiscard]] float throwRotation(const Throw&, double crankAngleDegrees) const noexcept;
    std::uint16_t addPart(Mesh, SceneMaterial, std::uint8_t layers);
    void buildCylinders();
    /** A rotary's housings, rotors and eccentric shaft, in place of the
        cylinders, crank and block. */
    void buildRotary();
    void poseRotary(const ScenePoseInput&, std::vector<SceneInstance>&) const;
    void buildCrankshaft();
    void buildStructure();
    void buildTwoStrokeStructure();
    /** The shells of `heads` belong to the head when clicked. */
    void addHeadShell(Mesh, SceneMaterial);
    void buildDucts();
    void buildTurbo();
    /** The charge pipes, round everything laid out so far: `intakeBoxes` are
        the plenum's, the airbox's and the throttle bodies'. */
    void buildChargePiping(const std::vector<EngineSolid>& intakeBoxes);
    void buildSupercharger();
    /** Without `draw`, only its solids (before the ducts); with it, its parts. */
    void buildGearbox(bool draw);
    void drawGearedBox();
    void drawVariator();
    void drawGearboxCase();
    void poseGearbox(const ScenePoseInput&, std::vector<SceneInstance>&) const;
    void poseVariator(const ScenePoseInput&, std::vector<SceneInstance>&) const;
    std::uint16_t addGearboxPart(Mesh, SceneMaterial, std::uint8_t layers);
    /** What the cycle or a control moves, drawn after the layout (no solid
        of theirs moves a duct): cams and their drive, plugs and sparks,
        sprays, throttle plates, exhaust valves, turbo valves, nitrous. */
    void buildValvetrain();
    void buildIgnitionAndInjection();
    void buildControls();
    void buildNitrous();
    void poseCycleParts(const ScenePoseInput&, std::vector<SceneInstance>&) const;
    void poseControls(const ScenePoseInput&, std::vector<SceneInstance>&) const;
    /** A radial's cam ring, tappets, pushrods, rockers and rocker boxes. */
    void buildRadialValvetrain();
    /** A spark plug standing on `seat` along `axis`, its hex `hexAbove` mm
        over the seat (where the head's top is), sized for `boreMm`. */
    void appendSparkPlug(Mesh& steel, Mesh& ceramic, Vec3 seat, Vec3 axis, float hexAbove, float boreMm) const;
    /** A rod from a fixed `anchor` to a point that moves with a control part
        (a lever's end): drawn as a unit rod, scaled between them each frame. */
    void addLink(std::size_t control, Vec3 anchor, Vec3 leverLocal, float radius, std::uint8_t layers);
    void computeBounds();

    EngineConfig config_;
    EngineKinematicsReference reference_ {};
    std::vector<ScenePart> parts_;
    std::vector<Cylinder> cylinders_;
    std::vector<Throw> throws_;
    std::vector<EngineSolid> solids_;
    std::size_t engineSolids_ {};
    std::vector<std::uint16_t> rotatingParts_;
    std::vector<std::size_t> rotatingThrow_;
    std::vector<PortAnchor> intakePorts_;
    std::vector<PortAnchor> exhaustPorts_;
    std::vector<SceneDuct> ducts_;
    std::vector<TurboPlacement> turbos_;
    /** Per turbo: turbine housing, compressor housing, turbine wheel,
        compressor wheel. */
    std::vector<std::array<std::uint16_t, 4>> turboParts_;
    ChargePiping chargePiping_;
    std::array<std::uint16_t, 2> chargeParts_ { 0xFFFFU, 0xFFFFU };
    SuperchargerPlacement supercharger_;
    /** Housing (with the charge pipe) and impeller. */
    std::array<std::uint16_t, 2> superchargerParts_ { 0xFFFFU, 0xFFFFU };
    GearboxPlacement gearbox_;
    Vec3 rear_ { 0.0F, 0.0F, 1.0F };
    /** Every part of the gearbox, whatever its kind. */
    std::vector<std::uint16_t> gearboxParts_;
    /** Output gear phase that meshes its teeth with the input gear's. */
    std::vector<float> outputGearPhase_;
    /** What placing the gearbox decides for its drawing: its box from `low`
        to `high` along `toOutput` and `widest` each side of it, zStart to
        zEnd; `bore` is the unit its parts are sized in. */
    struct GearboxFrame final {
        float bore {}, centre {}, zStart {}, zEnd {}, inputReach {}, outputReach {}, low {}, high {}, widest {};
        /** Travel of a collar, and a selector drum's turn between two gears. */
        float collarTravel {}, drumStep {};
        Vec3 toOutput, side;
        bool motorcycle {};
        /** The lever's pivot; a motorcycle's turns about its shaft. */
        Vec3 leverPivot;
        /** A variator: the greatest running radius, the belt's length, half
            the groove's angle (tangent), which way along Z the front sliding
            half stands from its fixed one, and the two faces' apexes. */
        float beltRadius {}, beltLength {}, beltWidth {}, grooveSlope {}, slideSign {}, frontApex {}, rearApex {};
        float wheelTeethShare {}, wheelPhase {};
        Vec3 wheelAxle;
    };
    GearboxFrame gearboxFrame_;
    /** The forks' rails or drum: along `toOutput` and `side` from the input
        shaft, and which side of it (+1 or -1). */
    Vec3 selectorSpot_;
    /** A scooter variator's rollers' two ends, and its spring's far seat. */
    float rollerInner_ {}, rollerOuter_ {}, springCarrierZ_ {};
    /** +1 when the input shaft turns positively about +Z in the world. */
    float inputSense_ { 1.0F };
    /** Where the flywheel ends along +Z, its radius; set by buildCrankshaft(). */
    float flywheelEndZ_ { -1.0e9F };
    std::vector<JournalSpan> mainJournals_;
    /** A two-stroke's crankcase: round, just clear of the crank's webs. */
    float crankcaseRadius_ {};
    float flywheelRadius_ {};
    /** Flames at the exhaust outlets, lit by an afterfire. */
    std::vector<std::uint16_t> outletFlameParts_;
    std::vector<std::size_t> outletFlameDucts_;
    /** Parts left out of the engine framing (exhaust trunk, airbox, inlet duct). */
    std::vector<bool> farParts_;
    SceneBounds bounds_ {};
    SceneBounds systemBounds_ {};
    SceneBounds exhaustViewBounds_ {};
    float pitch_ {};
    bool radialLike_ {};
    /** A rotary's: each rotor's part, its station along the shaft and its
        eccentric's offset (shaft degrees, its first face's top dead centre). */
    struct Rotor final {
        std::uint16_t part {};
        float z {};
        double offsetDegrees {};
    };
    std::vector<Rotor> rotors_;
    std::uint16_t rotaryShaftPart_ { 0xFFFFU };
    std::vector<CamshaftPlacement> camshafts_;
    /** The timing chain and the crank's sprocket: camshaft roles. */
    std::vector<std::uint16_t> camDriveParts_;
    /** Covers and cast details that belong to the heads, not the block. */
    std::vector<std::uint16_t> headParts_;
    std::uint16_t sparkPlugPart_ { 0xFFFFU };
    std::uint16_t sparkInsulatorPart_ { 0xFFFFU };
    std::vector<ControlPart> controlParts_;
    /** The nitrous bottle, its line and its plate. */
    std::uint16_t nitrousPart_ { 0xFFFFU };
    /** A rocker turned by its valve's lift, and its pushrod, which follows
        the rocker's pushrod end. */
    struct Rocker final {
        std::uint16_t rocker {};
        std::uint16_t pushrod {};
        std::size_t cylinder {};
        bool exhaust {};
        Vec3 pivot;
        /** The rocker's turning axis (unit), and the arm from the pivot to the
            valve's tip, mm: a lift turns it by lift / arm. */
        Vec3 axis;
        float arm {};
        /** The pushrod's top at rest. */
        Vec3 pushrodTop;
    };
    std::vector<Rocker> rockers_;
    /** A radial's cam ring tracks: each turns against the crank at
        1 / (2 x lobes) of its speed, a lobe at its first cylinder's
        follower when that cylinder's valve peaks. */
    struct CamTrack final {
        std::uint16_t part {};
        bool exhaust {};
        float lobes { 1.0F };
        double phaseDegrees {};
    };
    std::vector<CamTrack> camTracks_;
    struct Link final {
        std::uint16_t part {};
        std::size_t control {};
        Vec3 anchor;
        Vec3 leverLocal;
    };
    std::vector<Link> links_;
    /** +1 when the crank turns positively about +Z in the world. */
    float crankSense_ { 1.0F };
};

struct PartHit final {
    std::uint16_t part {};
    /** Distance along the ray, millimetres. */
    float distance {};
};

/** The nearest part a ray meets, among the posed instances `pickable` accepts.
 *  A see-through intake duct (the gas flow's material) does not hide what it
 *  holds: a solid part the ray meets between the duct's near and far walls
 *  (a port injector in its runner) is picked rather than the duct. */
[[nodiscard]] std::optional<PartHit> pickPart(const EngineModel3D&, const std::vector<SceneInstance>&, Vec3 origin,
                                              Vec3 direction, const std::function<bool(std::uint16_t)>& pickable);

} // namespace enginelab::render
