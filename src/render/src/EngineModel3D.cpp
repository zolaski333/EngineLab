#include <enginelab/render/EngineModel3D.hpp>
#include <enginelab/foundation/TwoStrokePorts.hpp>
#include <enginelab/foundation/CylinderResize.hpp>
#include <enginelab/foundation/ValveSizing.hpp>

#include "GearboxLayout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <limits>
#include <utility>

namespace enginelab::render {
namespace {
constexpr float pi = std::numbers::pi_v<float>;
constexpr Vec3 xAxis { 1.0F, 0.0F, 0.0F };
constexpr Vec3 yAxis { 0.0F, 1.0F, 0.0F };
constexpr Vec3 zAxis { 0.0F, 0.0F, 1.0F };

/** Where each vertex of a duct sits along its centreline, 0..1: the arc length
    of its nearest centreline point over the whole length. */
[[nodiscard]] std::vector<float> stationsAlong(const Mesh& mesh, const std::vector<Vec3>& centreline) {
    if (centreline.size() < 2U) return {};
    std::vector<float> arc(centreline.size(), 0.0F);
    for (std::size_t i = 1; i < centreline.size(); ++i) arc[i] = arc[i - 1] + length(centreline[i] - centreline[i - 1]);
    const auto total = std::max(arc.back(), 1.0e-3F);
    std::vector<float> stations;
    stations.reserve(mesh.vertices.size());
    for (const auto& vertex : mesh.vertices) {
        auto best = 1.0e30F;
        auto station = 0.0F;
        for (std::size_t i = 1; i < centreline.size(); ++i) {
            const auto a = centreline[i - 1];
            const auto segment = centreline[i] - a;
            const auto span = dot(segment, segment);
            const auto t = span > 0.0F ? std::clamp(dot(vertex.position - a, segment) / span, 0.0F, 1.0F) : 0.0F;
            const auto offset = vertex.position - (a + segment * t);
            const auto distance = dot(offset, offset);
            if (distance < best) {
                best = distance;
                station = (arc[i - 1] + t * (arc[i] - arc[i - 1])) / total;
            }
        }
        stations.push_back(station);
    }
    return stations;
}

[[nodiscard]] const CylinderBankConfig* bankFor(const EngineConfig& config, const CylinderConfig& cylinder) noexcept {
    const auto bank = std::find_if(config.banks.begin(), config.banks.end(),
        [&cylinder](const CylinderBankConfig& item) {
            return item.id == cylinder.bankId
                || std::find(item.cylinderIds.begin(), item.cylinderIds.end(), cylinder.id) != item.cylinderIds.end();
        });
    return bank == config.banks.end() ? nullptr : &*bank;
}

/** Frame whose +Y runs along a cylinder axis (which always lies in the
    crank plane) and whose +Z is the crankshaft axis. */
[[nodiscard]] Mat4 cylinderFrame(Vec3 origin, Vec3 axis) noexcept {
    const auto x = normalise(cross(axis, zAxis));
    return Mat4::basis(x, axis, cross(x, axis), origin);
}

/** Cylinder along the crankshaft (+Z) from `zStart` over `length`. */
/** A box solid of full `size` along the orthonormal axes x, y, z. */
[[nodiscard]] EngineSolid boxSolid(Vec3 x, Vec3 y, Vec3 z, Vec3 centre, Vec3 size) noexcept {
    EngineSolid solid;
    solid.centre = centre;
    solid.axes[0] = x;
    solid.axes[1] = y;
    solid.axes[2] = z;
    solid.half = size * 0.5F;
    return solid;
}

/** A cylinder solid from `base` along the unit `axis`. */
[[nodiscard]] EngineSolid cylinderSolid(Vec3 base, Vec3 axis, float radius, float height) noexcept {
    EngineSolid solid;
    solid.shape = EngineSolid::Shape::cylinder;
    solid.centre = base + axis * (0.5F * height);
    solid.axes[1] = axis;
    solid.half = { radius, 0.5F * height, 0.0F };
    return solid;
}

/** A turn by `radians` about the unit `axis` through `centre`. */
[[nodiscard]] Mat4 rotationAbout(Vec3 axis, float radians, Vec3 centre) noexcept {
    const auto c = std::cos(radians), s = std::sin(radians);
    const auto turn = [&](Vec3 v) { return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0F - c)); };
    return Mat4::basis(turn(xAxis), turn(yAxis), turn(zAxis), centre - turn(centre));
}

void appendShaft(Mesh& mesh, Vec3 centreXY, float zStart, float length, float radius, int segments) {
    appendCylinder(mesh, Mat4::translation({ centreXY.x, centreXY.y, zStart }) * Mat4::rotationX(pi * 0.5F),
                   radius, radius, length, segments);
}

/** Visible flame strength over the cycle: a kernel from the spark,
    `sparkFromTdcDegrees` (negative before firing TDC), growing to a quarter
    by TDC, then a fast rise and an exponential burn-out through 75 degrees.
    A spark after TDC (a retarded map) starts the rise there. */
[[nodiscard]] float burnEnvelope(double phaseDegrees, double cycleDegrees, double sparkFromTdcDegrees) noexcept {
    auto p = static_cast<float>(phaseDegrees);
    if (p > 0.5F * static_cast<float>(cycleDegrees)) p -= static_cast<float>(cycleDegrees);
    const auto spark = std::clamp(static_cast<float>(sparkFromTdcDegrees), -0.25F * static_cast<float>(cycleDegrees), 60.0F);
    if (p < spark) return 0.0F;
    if (p < 0.0F) return 0.25F * (p - spark) / std::max(1.0e-3F, -spark);
    const auto q = p - std::max(0.0F, spark);
    if (q >= 75.0F) return 0.0F;
    return std::exp(-q / 24.0F) * std::min(1.0F, q / 5.0F + 0.25F);
}

/** Whether `phase` lies in the window from `start` to `end`, wrapping. */
[[nodiscard]] bool insideWindow(double phase, double start, double end, double cycle) noexcept {
    const auto span = std::fmod(std::fmod(end - start, cycle) + cycle, cycle);
    return std::fmod(std::fmod(phase - start, cycle) + cycle, cycle) <= span;
}

/** A frame whose +Y is `axis`, its other two axes perpendicular. */
[[nodiscard]] std::array<Vec3, 3> axesAlong(Vec3 axis) noexcept {
    const auto frame = Mat4::frameAlongY({}, axis);
    return { Vec3 { frame.at(0, 0), frame.at(1, 0), frame.at(2, 0) }, axis,
             Vec3 { frame.at(0, 2), frame.at(1, 2), frame.at(2, 2) } };
}

/** A unit vector perpendicular to `axis`, the world's `preferred` where it can. */
[[nodiscard]] Vec3 perpendicularTo(Vec3 axis, Vec3 preferred) noexcept {
    auto across = cross(axis, preferred);
    if (length(across) < 1.0e-3F) across = cross(axis, Vec3 { 1.0F, 0.0F, 0.0F });
    if (length(across) < 1.0e-3F) across = cross(axis, Vec3 { 0.0F, 0.0F, 1.0F });
    return normalise(across);
}

/** 2-D convex hull, counter-clockwise (Andrew's monotone chain). */
[[nodiscard]] std::vector<Vec2> hull2(std::vector<Vec2> points) {
    std::sort(points.begin(), points.end(), [](Vec2 a, Vec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    const auto turn = [](Vec2 o, Vec2 a, Vec2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    std::vector<Vec2> hull;
    for (int pass = 0; pass < 2; ++pass) {
        const auto start = hull.size();
        for (std::size_t k = 0; k < points.size(); ++k) {
            const auto p = pass == 0 ? points[k] : points[points.size() - 1U - k];
            while (hull.size() >= start + 2U && turn(hull[hull.size() - 2U], hull.back(), p) <= 0.0F) hull.pop_back();
            hull.push_back(p);
        }
        hull.pop_back();
    }
    return hull;
}

/** Where one side's valve heads sit on the deck: `out` from the bore's axis
 *  towards that side, `along` the crank, in mm. One or two a side keep their
 *  row, 0.22 bore out and 0.42 bore apart. Three or four do not fit in a
 *  row at the simulator's diameters (four 0.28-bore intakes span 1.13 bores):
 *  they stand on an arc just inside the bore, each head 1 % of the bore from
 *  the wall and from its neighbours, as on a five-valve head. Up to four, all
 *  an engine file allows. */
struct ValveSeat final {
    float out {};
    float along {};
};
[[nodiscard]] std::vector<ValveSeat> valveSeats(std::uint32_t count, float bore, float diameter) {
    const auto n = std::clamp<std::uint32_t>(count, 1U, 4U);
    if (n == 1U) return { { 0.22F * bore, 0.0F } };
    if (n == 2U) return { { 0.22F * bore, -0.21F * bore }, { 0.22F * bore, 0.21F * bore } };
    const auto radius = 0.5F * diameter;
    const auto ring = std::max(0.5F * bore - radius - 0.01F * bore, radius);
    const auto half = std::asin(std::min(1.0F, (radius + 0.005F * bore) / ring));
    std::vector<ValveSeat> arc;
    for (std::uint32_t k = 0; k < n; ++k) {
        const auto angle = (static_cast<float>(k) - 0.5F * static_cast<float>(n - 1U)) * 2.0F * half;
        arc.push_back({ ring * std::cos(angle), ring * std::sin(angle) });
    }
    return arc;
}

/** The valve diameter a cylinder runs, as the simulator does. */
[[nodiscard]] float valveDiameterMm(const CylinderConfig& cylinder, bool intake) {
    return static_cast<float>(intake ? intakeValveDiameterMm(cylinder) : exhaustValveDiameterMm(cylinder));
}

/** A port's anchor, its members set by name: the two-stroke ones keep their
    defaults (GCC's -Wmissing-field-initializers rejects a short brace list). */
[[nodiscard]] PortAnchor portAnchor(std::uint32_t cylinderId, Vec3 position, Vec3 direction,
                                    float diameterMm, Vec3 inner) {
    PortAnchor anchor;
    anchor.cylinderId = cylinderId;
    anchor.position = position;
    anchor.direction = direction;
    anchor.diameterMm = diameterMm;
    anchor.inner = inner;
    return anchor;
}
} // namespace

EngineModel3D::EngineModel3D(EngineConfig config) : config_(std::move(config)) {
    normaliseEngineConfig(config_);
    if (const auto error = validateEngineConfig(config_)) throw std::invalid_argument(*error);
    if (config_.cylinders.empty() || config_.cylinders.size() > 32U)
        throw std::invalid_argument("the 3D view supports 1 to 32 cylinders");
    reference_ = buildEngineKinematicsReference(config_);
    radialLike_ = config_.layout == EngineLayout::radial;
    float bore = 0.0F;
    for (const auto& cylinder : config_.cylinders) bore = std::max(bore, static_cast<float>(cylinder.boreMm));
    // A two-stroke's barrels stand apart: its transfers are cast in their flanks.
    pitch_ = bore * (config_.cycle == EngineCycle::twoStroke && !radialLike_ ? 1.5F : 1.25F);
    if (config_.cycle == EngineCycle::rotary) {
        buildRotary();
    } else {
        buildCylinders();
        buildCrankshaft();
        buildStructure();
    }
    // The gearbox is placed first: the ducts are laid out round it.
    buildGearbox(false);
    engineSolids_ = solids_.size();
    // A motorcycle's crank lies across the frame, its gearbox towards the
    // rear wheel; a car's in-line engine drives back along its crank.
    if (config_.vehicle.massKg < 500.0 && length(gearbox_.outputAxis - gearbox_.inputAxis) > 0.0F) {
        const auto origin = throws_.empty() ? Vec3 {} : throws_.front().origin;
        // A scooter's first pulley is on the crank: its belt leads to the wheel.
        const auto onCrank = length(gearbox_.inputAxis - Vec3 { origin.x, origin.y, 0.0F }) < 1.0F;
        const auto back = (onCrank ? gearbox_.outputAxis : gearbox_.inputAxis) - Vec3 { origin.x, origin.y, 0.0F };
        if (std::abs(back.x) > 0.3F * length(back)) rear_ = { back.x > 0.0F ? 1.0F : -1.0F, 0.0F, 0.0F };
    }
    buildDucts();
    buildGearbox(true);
    if (!throws_.empty())
        crankSense_ = std::remainder(throwRotation(throws_.front(), 10.0) - throwRotation(throws_.front(), 0.0), 2.0F * pi)
                >= 0.0F ? 1.0F : -1.0F;
    buildValvetrain();
    buildRadialValvetrain();
    buildIgnitionAndInjection();
    buildControls();
    buildNitrous();
    farParts_.resize(parts_.size(), false);
    computeBounds();
}

Vec3 EngineModel3D::world(double simX, double simY, float z) const noexcept {
    return { -static_cast<float>(simX), -static_cast<float>(simY), z };
}

std::uint16_t EngineModel3D::addPart(Mesh mesh, SceneMaterial material, std::uint8_t layers) {
    parts_.push_back({ std::move(mesh), material, layers });
    return static_cast<std::uint16_t>(parts_.size() - 1U);
}

double EngineModel3D::cyclePhaseDegrees(std::size_t cylinder, double crankAngleDegrees) const noexcept {
    if (cylinder >= cylinders_.size()) return 0.0;
    const auto cycle = cycleDegreesOf(config_.cycle);
    return std::fmod(std::fmod(crankAngleDegrees - cylinders_[cylinder].crankOffsetDegrees, cycle) + cycle, cycle);
}

namespace {
/** A rotor's centre and turn at shaft angle `psi` (radians from its first
    face's firing top dead centre): the centre orbits at e, the rotor turns a
    third as fast, so each apex runs on the epitrochoid e u(3t) + R u(t). At
    psi = 0 the first face's flank is at the housing's waist below the shaft,
    the plugs' side, the rotor pushed against it. */
[[nodiscard]] Vec2 rotorCentre(float e, float psi) noexcept {
    return { e * std::cos(psi - 0.5F * pi), e * std::sin(psi - 0.5F * pi) };
}
[[nodiscard]] float rotorTurn(float psi) noexcept { return (psi - 0.5F * pi) / 3.0F - 2.0F * pi / 3.0F; }
/** The flank of face `face` (0-2) is the rotor's flank (3 - face) % 3: the
    next to reach the waist as the rotor turns. */
[[nodiscard]] int flankOfFace(std::size_t face) noexcept { return static_cast<int>((3U - face % 3U) % 3U); }
} // namespace

void EngineModel3D::buildRotary() {
    const auto& rotary = config_.rotary;
    const auto radius = static_cast<float>(rotary.generatingRadiusMm);
    const auto e = static_cast<float>(rotary.eccentricityMm);
    const auto width = static_cast<float>(rotary.rotorWidthMm);
    const auto rotorCount = std::max<std::size_t>(1U, config_.cylinders.size() / 3U);
    pitch_ = 1.7F * width;
    const auto housingWidth = 1.3F * width;
    // How far a flank bulges past its chord: three quarters of the room the
    // waist leaves it at top dead centre (R - e against e + R / 2).
    const auto bulge = 0.75F * std::max(0.0F, 0.5F * radius - 2.0F * e);
    Mesh housings, details;
    Mesh running;
    float zMin = 1.0e9F, zMax = -1.0e9F;
    for (std::size_t i = 0; i < config_.cylinders.size(); ++i) {
        const auto& config = config_.cylinders[i];
        const auto rotorIndex = i / 3U;
        Cylinder face;
        face.bore = static_cast<float>(config.boreMm);
        face.z = (static_cast<float>(rotorIndex) - 0.5F * static_cast<float>(rotorCount - 1U)) * pitch_;
        face.axis = yAxis;
        face.exhaustSide = xAxis;
        // The ports, by the waist opposite the plugs: the rotor turns from
        // the plugs (below) past +X, so it uncovers the exhaust on that side
        // of the top waist, then the intake on the other. Each is a hole
        // through the housing from the track, its mouth past the shell.
        const auto port = [&](float portSide, float rise) {
            constexpr float from = pi / 6.0F;
            Cylinder::HousingPort result;
            result.inner = { portSide * (e * std::cos(3.0F * from) + radius * std::cos(from)),
                             e * std::sin(3.0F * from) + radius * std::sin(from), face.z };
            result.out = normalise(Vec3 { portSide, rise, 0.0F });
            const auto reach = (1.18F * (radius + e) - std::abs(result.inner.x)) / std::abs(result.out.x);
            result.mouth = result.inner + result.out * reach;
            return result;
        };
        face.rotaryExhaust = port(1.0F, -0.35F);
        face.rotaryIntake = port(-1.0F, 0.35F);
        face.deckCentre = { 0.0F, 1.12F * (radius - e) + 0.1F * radius, face.z };
        face.chamberCentre = face.deckCentre;
        face.crankOffsetDegrees = config.crankOffsetDegrees;
        face.cams = &config_.camshafts;
        face.intakeValveAxis = yAxis;
        face.exhaustValveAxis = yAxis;
        face.pistonPart = face.rodPart = face.intakeValvePart = face.exhaustValvePart = 0xFFFFU;
        Mesh flame;
        appendSphere(flame, Mat4::identity(), 0.28F * radius, 18, 10);
        face.flamePart = addPart(std::move(flame), SceneMaterial::flame, layerCombustion);
        cylinders_.push_back(face);
        zMin = std::min(zMin, face.z);
        zMax = std::max(zMax, face.z);
        if (i % 3U != 0U) continue;

        // The rotor: three apexes R out, the flanks bulging between them,
        // its phasing gear's ring on the face, in its own frame.
        std::vector<Vec2> outline;
        for (int flank = 0; flank < 3; ++flank) {
            const auto a0 = 2.0F * pi * static_cast<float>(flank) / 3.0F;
            const auto a1 = a0 + 2.0F * pi / 3.0F;
            const Vec2 p0 { 0.985F * radius * std::cos(a0), 0.985F * radius * std::sin(a0) };
            const Vec2 p1 { 0.985F * radius * std::cos(a1), 0.985F * radius * std::sin(a1) };
            const Vec2 out { std::cos(a0 + pi / 3.0F), std::sin(a0 + pi / 3.0F) };
            for (int step = 0; step < 12; ++step) {
                const auto t = static_cast<float>(step) / 12.0F;
                const auto lift = bulge * std::sin(pi * t);
                outline.push_back({ p0.x + (p1.x - p0.x) * t + out.x * lift, p0.y + (p1.y - p0.y) * t + out.y * lift });
            }
        }
        Mesh rotor;
        appendConvexExtrusion(rotor, Mat4::identity(), outline, 0.96F * width);
        for (const auto side : { -1.0F, 1.0F })
            appendTorus(rotor, Mat4::translation({ 0, 0, side * 0.49F * width }) * Mat4::rotationX(pi * 0.5F),
                        0.34F * radius, 0.025F * radius, 40, 6);
        rotors_.push_back({ addPart(std::move(rotor), SceneMaterial::piston, layerMechanism), face.z,
                            config.crankOffsetDegrees });

        // The housing round it: the epitrochoid it runs on, drawn on both
        // side faces, inside a shell over its hull.
        std::vector<Vec3> trochoid;
        std::vector<Vec2> hull;
        for (int step = 0; step <= 96; ++step) {
            const auto t = 2.0F * pi * static_cast<float>(step) / 96.0F;
            const Vec2 p { e * std::cos(3.0F * t) + radius * std::cos(t), e * std::sin(3.0F * t) + radius * std::sin(t) };
            hull.push_back({ 1.14F * p.x, 1.14F * p.y });
            trochoid.push_back({ p.x, p.y, 0.0F });
        }
        for (const auto side : { -0.5F, 0.5F }) {
            auto loop = trochoid;
            for (auto& p : loop) p.z = face.z + side * width;
            appendTube(running, loop, { 0.012F * radius }, 6);
        }
        // The rotor housing between its two side plates, a groove at each
        // joint, and the tension bolts through all of them.
        const auto shell = hull2(std::move(hull));
        appendRoundedExtrusion(housings, Mat4::translation({ 0, 0, face.z }), roundedOutline(shell, 0.1F * radius),
                               housingWidth, 0.05F * radius);
        for (const auto rib : { -0.32F, -0.11F, 0.11F, 0.32F }) {
            auto grown = shell;
            for (auto& p : grown) p = { 1.01F * p.x, 1.015F * p.y };
            appendRoundedExtrusion(details, Mat4::translation({ 0, 0, face.z + rib * width }),
                                   roundedOutline(grown, 0.1F * radius), 0.05F * width, 0.01F * width, 1);
        }
        for (int bolt = 0; bolt < 12; ++bolt) {
            const auto t = 2.0F * pi * (static_cast<float>(bolt) + 0.5F) / 12.0F;
            const Vec3 at { 1.07F * (e * std::cos(3.0F * t) + radius * std::cos(t)),
                            1.07F * (e * std::sin(3.0F * t) + radius * std::sin(t)), face.z - 0.5F * housingWidth };
            appendCylinder(details, Mat4::frameAlongY(at, zAxis * -1.0F), 0.035F * radius, 0.035F * radius, 0.03F * radius,
                           6, false, true);
        }
        solids_.push_back(boxSolid(xAxis, yAxis, zAxis, { 0, 0, face.z },
                                   { 2.3F * (radius + e), 2.3F * (radius - e) + 0.3F * radius, housingWidth }));
    }
    (void)addPart(std::move(housings), SceneMaterial::blockShell, layerStructure);
    (void)addPart(std::move(details), SceneMaterial::castDetail, layerStructure);
    (void)addPart(std::move(running), SceneMaterial::headShell, layerStructure);

    // The eccentric shaft: a journal per rotor e off its axis, the nose
    // pulley and the flywheel, in the shaft's frame.
    Mesh shaft;
    const auto start = zMin - 0.5F * pitch_, end = zMax + 0.5F * pitch_;
    appendShaft(shaft, {}, start, end - start, 0.17F * radius, 32);
    for (const auto& rotor : rotors_) {
        const auto lobe = rotorCentre(e, static_cast<float>(-rotor.offsetDegrees * pi / 180.0));
        appendShaft(shaft, { lobe.x, lobe.y, 0.0F }, rotor.z - 0.48F * width, 0.96F * width, 0.36F * radius, 40);
    }
    const auto pulleyLength = 0.25F * width;
    appendShaft(shaft, {}, start - pulleyLength, pulleyLength, 0.55F * radius, 40);
    appendBox(shaft, Mat4::translation({ 0, 0.45F * radius, start - pulleyLength - 0.01F * radius }),
              { 0.05F * radius, 0.18F * radius, 0.03F * radius });
    solids_.push_back(cylinderSolid(zAxis * (start - pulleyLength), zAxis, 0.55F * radius, pulleyLength));
    const auto flywheelRadius = 1.25F * radius;
    const auto flywheelThickness = 0.2F * width;
    appendShaft(shaft, {}, end, flywheelThickness, flywheelRadius, 64);
    appendBox(shaft, Mat4::translation({ 0, flywheelRadius * 0.82F, end + flywheelThickness + 0.01F * radius }),
              { 0.07F * radius, 0.2F * flywheelRadius, 0.03F * radius });
    solids_.push_back(cylinderSolid(zAxis * end, zAxis, flywheelRadius, flywheelThickness));
    flywheelEndZ_ = end + flywheelThickness;
    flywheelRadius_ = flywheelRadius;
    rotaryShaftPart_ = addPart(std::move(shaft), SceneMaterial::steel, layerMechanism);
}

void EngineModel3D::poseRotary(const ScenePoseInput& input, std::vector<SceneInstance>& out) const {
    const auto e = static_cast<float>(config_.rotary.eccentricityMm);
    const auto radius = static_cast<float>(config_.rotary.generatingRadiusMm);
    const auto angle = static_cast<float>(input.crankAngleDegrees * pi / 180.0);
    if (rotaryShaftPart_ < out.size()) out[rotaryShaftPart_].transform = Mat4::rotationZ(angle);
    for (const auto& rotor : rotors_) {
        const auto psi = angle - static_cast<float>(rotor.offsetDegrees * pi / 180.0);
        const auto centre = rotorCentre(e, psi);
        out[rotor.part].transform = Mat4::translation({ centre.x, centre.y, rotor.z }) * Mat4::rotationZ(rotorTurn(psi));
    }
    for (std::size_t i = 0; i < cylinders_.size() && i / 3U < rotors_.size(); ++i) {
        // A face's flame rides its flank, out from the rotor.
        const auto& rotor = rotors_[i / 3U];
        const auto psi = angle - static_cast<float>(rotor.offsetDegrees * pi / 180.0);
        const auto centre = rotorCentre(e, psi);
        const auto middle = rotorTurn(psi) + 2.0F * pi * static_cast<float>(flankOfFace(i)) / 3.0F + pi / 3.0F;
        const Vec3 at { centre.x + 0.62F * radius * std::cos(middle), centre.y + 0.62F * radius * std::sin(middle),
                        rotor.z };
        const auto phase = cyclePhaseDegrees(i, input.crankAngleDegrees);
        const auto burn = burnEnvelope(phase, cycleDegreesOf(config_.cycle),
                                       -input.ignitionAdvanceDegrees + config_.cylinders[i].ignitionOffsetDegrees)
            * std::clamp(input.combustion[i], 0.0F, 1.0F);
        const auto scale = 0.6F + 0.5F * burn;
        const Vec3 along { -std::sin(middle), std::cos(middle), 0.0F };
        const Vec3 outward { std::cos(middle), std::sin(middle), 0.0F };
        out[cylinders_[i].flamePart].transform = Mat4::basis(along * scale, outward * (0.35F * scale),
                                                              zAxis * (0.8F * scale), at);
        out[cylinders_[i].flamePart].intensity = burn;
        // The runner glows while a face draws from its port.
        const auto& cams = config_.camshafts;
        const auto lift = profiledValveLiftMm(phase, 540.0 + cams.intakeCenterlineDegrees, cams.intakeDurationDegrees,
            cams.intakeLiftMm, cams.intakeLiftProfile);
        if (cylinders_[i / 3U * 3U].runnerPart < out.size() && lift > 0.0)
            out[cylinders_[i / 3U * 3U].runnerPart].intensity = static_cast<float>(
                std::clamp(lift / std::max(0.1, cams.intakeLiftMm), 0.0, 1.0));
    }
}

void EngineModel3D::buildCylinders() {
    const auto count = config_.cylinders.size();
    std::vector<float> station(count), shift(count);
    float lastStation = 0.0F;
    // More than two banks (a W): banks next to each other in angle are only
    // 15-30 deg apart, so their cylinders interleave along the crank, half a
    // pitch apart, as a VR's do.
    std::vector<float> bankShift(config_.banks.size(), 0.0F);
    if (config_.banks.size() > 2U && !radialLike_) {
        std::vector<std::size_t> byAngle(config_.banks.size());
        std::iota(byAngle.begin(), byAngle.end(), std::size_t { 0 });
        std::sort(byAngle.begin(), byAngle.end(), [this](std::size_t a, std::size_t b) {
            return config_.banks[a].angleDegrees < config_.banks[b].angleDegrees;
        });
        for (std::size_t rank = 0; rank < byAngle.size(); ++rank)
            bankShift[byAngle[rank]] = (rank % 2U == 0U ? -0.25F : 0.25F) * pitch_;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& cylinder = config_.cylinders[i];
        const auto* bank = bankFor(config_, cylinder);
        auto position = static_cast<float>(i);
        std::size_t bankIndex = 0;
        if (bank != nullptr && !bank->cylinderIds.empty()) {
            const auto found = std::find(bank->cylinderIds.begin(), bank->cylinderIds.end(), cylinder.id);
            position = found == bank->cylinderIds.end() ? 0.0F
                : static_cast<float>(std::distance(bank->cylinderIds.begin(), found));
            bankIndex = static_cast<std::size_t>(bank - config_.banks.data());
            // A V's shorter bank (a V3's lone cylinder, a V5's two) stands
            // centred between the longer one's (owner 2026-11-22).
            if (config_.layout == EngineLayout::vLayout && config_.banks.size() == 2U) {
                const auto longest = std::max(config_.banks[0].cylinderIds.size(), config_.banks[1].cylinderIds.size());
                position += 0.5F * static_cast<float>(longest - bank->cylinderIds.size());
            }
        }
        station[i] = position;
        lastStation = std::max(lastStation, position);
        if (config_.banks.size() == 2U && !radialLike_)
            shift[i] = bankIndex == 0 ? -1.0F : 1.0F;  // scaled below
        else if (bank != nullptr && bankIndex < bankShift.size())
            shift[i] = bankShift[bankIndex];
    }
    // A V's two banks: rods side by side on one pin put the banks one rod
    // width apart (the big end below is 0.22 bore wide, plus a little side
    // clearance); rods on pins of their own, each throw's width (pin and two
    // webs); fork-and-blade or master-and-link rods share one plane, so the
    // banks line up.
    if (config_.banks.size() == 2U && !radialLike_) {
        bool aligned = false;
        bool sharedPins = true;
        // An odd V's banks stand half a pitch apart: no two rods share a
        // row, so its banks need no offset of their own.
        bool rowShared = false;
        for (std::size_t i = 0; i < count; ++i) {
            if (config_.cylinders[i].connectingRodType != ConnectingRodType::conventional) aligned = true;
            const auto k = evaluateCylinderKinematics(config_, reference_, i, 0.0, 0.0);
            for (std::size_t j = 0; j < count; ++j) {
                if (j == i || station[j] != station[i] || shift[j] == shift[i]) continue;
                rowShared = true;
                const auto other = evaluateCylinderKinematics(config_, reference_, j, 0.0, 0.0);
                const auto apart = std::hypot(k.crankPinXMm - other.crankPinXMm, k.crankPinYMm - other.crankPinYMm);
                if (k.crankshaftId != other.crankshaftId || apart >= 0.5) sharedPins = false;
            }
        }
        if (!rowShared && config_.layout == EngineLayout::vLayout && count > 1U
            && config_.banks[0].cylinderIds.size() != config_.banks[1].cylinderIds.size())
            aligned = true;
        const auto halfGap = aligned ? 0.0F : sharedPins ? 0.5F * (0.22F + 0.01F) : 0.5F * (0.28F + 0.2F + 0.01F);
        for (std::size_t i = 0; i < count; ++i)
            shift[i] *= halfGap * static_cast<float>(config_.cylinders[i].boreMm);
    }

    for (std::size_t i = 0; i < count; ++i) {
        const auto& config = config_.cylinders[i];
        Cylinder cylinder;
        cylinder.bore = static_cast<float>(config.boreMm);
        const auto b = cylinder.bore;
        cylinder.z = (station[i] - lastStation * 0.5F) * pitch_ + shift[i];
        const auto top = evaluateCylinderKinematics(config_, reference_, i, reference_.topDeadCentreAngleDegrees[i], 0.0);
        const auto bottom = evaluateCylinderKinematics(config_, reference_, i, reference_.bottomDeadCentreAngleDegrees[i], 0.0);
        const auto topWrist = world(top.wristPinXMm, top.wristPinYMm, cylinder.z);
        const auto bottomWrist = world(bottom.wristPinXMm, bottom.wristPinYMm, cylinder.z);
        cylinder.axis = length(topWrist - bottomWrist) > 1.0e-3F ? normalise(topWrist - bottomWrist) : Vec3 { 0, 1, 0 };
        const auto axis = cylinder.axis;
        cylinder.compressionHeight = config.compressionHeightMm > 0.0
            ? static_cast<float>(config.compressionHeightMm) : 0.42F * b;
        // The head stands above the crown at top dead centre by the clearance
        // volume over the bore's area, as the simulator counts it (swept /
        // (ratio - 1), MechanicalKinematics): a flat chamber of the real
        // volume, at real scale (owner 2026-11-14), so the compression ratio
        // moves the head. A real chamber's dome or bowl holds some of it.
        const auto stroke = length(topWrist - bottomWrist);
        const auto ratio = std::isfinite(config.compressionRatio) ? std::max(1.05, config.compressionRatio) : 10.5;
        const auto gap = std::max(0.5F, stroke / static_cast<float>(ratio - 1.0));
        cylinder.deckCentre = topWrist + axis * (cylinder.compressionHeight + gap);
        cylinder.chamberCentre = cylinder.deckCentre - axis * (0.5F * gap);
        cylinder.crankOffsetDegrees = config.crankOffsetDegrees;
        const auto* bank = bankFor(config_, config);
        cylinder.cams = bank != nullptr ? &bank->camshafts : &config_.camshafts;

        // Exhaust on the outside of a V or flat bank, on +X for an upright
        // inline engine; a radial breathes front to back.
        if (radialLike_) {
            cylinder.exhaustSide = zAxis;
        } else {
            auto side = normalise(cross(axis, zAxis));
            if (std::abs(axis.x) > 0.3F && std::abs(side.x) > 0.2F) {
                if (side.x * axis.x < 0.0F) side = -side;
            } else if (std::abs(axis.x) > 0.3F) {
                if (side.y > 0.0F) side = -side;
            } else if (side.x < 0.0F) {
                side = -side;
            }
            cylinder.exhaustSide = side;
        }
        const auto side = cylinder.exhaustSide;
        cylinder.intakeValveAxis = normalise(axis - side * 0.21F);
        cylinder.exhaustValveAxis = normalise(axis + side * 0.21F);
        const auto lateral = normalise(cross(axis, side));

        // Piston: crown, three rings and the wrist pin, in the cylinder frame
        // with the wrist pin at the origin.
        Mesh piston;
        const auto skirt = 0.32F * b;
        appendCylinder(piston, Mat4::translation({ 0, -skirt, 0 }), 0.49F * b, 0.49F * b,
                       skirt + cylinder.compressionHeight, 40);
        for (int ring = 0; ring < 3; ++ring)
            appendTorus(piston, Mat4::translation({ 0, cylinder.compressionHeight - (0.06F + 0.05F * static_cast<float>(ring)) * b, 0 }),
                        0.493F * b, 0.012F * b, 40, 6);
        appendCylinder(piston, Mat4::rotationX(pi * 0.5F) * Mat4::translation({ 0, -0.38F * b, 0 }),
                       0.12F * b, 0.12F * b, 0.76F * b, 16);
        cylinder.pistonPart = addPart(std::move(piston), SceneMaterial::piston, layerMechanism);

        // Connecting rod: big end at the origin, small end at +Y.
        const auto rodLength = static_cast<float>(config.connectingRodMm);
        const auto articulated = config.connectingRodType == ConnectingRodType::articulated;
        const auto bigEndRadius = (articulated ? 0.13F : 0.25F) * b;
        Mesh rod;
        appendCylinder(rod, Mat4::translation({ 0, bigEndRadius * 0.8F, 0 }), 0.075F * b, 0.06F * b,
                       std::max(1.0F, rodLength - bigEndRadius * 0.8F - 0.12F * b), 12);
        appendCylinder(rod, Mat4::rotationX(pi * 0.5F) * Mat4::translation({ 0, -0.11F * b, 0 }),
                       bigEndRadius, bigEndRadius, 0.22F * b, 28);
        appendCylinder(rod, Mat4::translation({ 0, rodLength, 0 }) * Mat4::rotationX(pi * 0.5F)
                                * Mat4::translation({ 0, -0.09F * b, 0 }),
                       0.14F * b, 0.14F * b, 0.18F * b, 20);
        cylinder.rodPart = addPart(std::move(rod), SceneMaterial::forged, layerMechanism);

        // Valves at rest, in world space: lifting only translates them.
        // The diameters are the simulator's, written or derived (ValveSizing).
        const auto valves = [&](std::uint32_t valveCount, float diameter, Vec3 valveAxis, float sideSign) {
            const auto n = std::clamp<std::uint32_t>(valveCount, 1U, 4U);
            Mesh mesh;
            for (const auto& at : valveSeats(n, b, diameter)) {
                const auto seat = cylinder.deckCentre + side * (sideSign * at.out) + lateral * at.along + axis * 0.6F;
                // A valve off the row leans so its stem ends under its cam
                // lobe, the row's 0.76 bore up its axis: a five-valve head's
                // fan. Lifting still moves the side's valves together, along
                // the row's axis.
                const auto row = cylinder.deckCentre + side * (sideSign * 0.22F * b) + lateral * at.along + axis * 0.6F;
                const auto tip = row + valveAxis * (0.76F * b) - seat;
                const auto stem = n <= 2U ? valveAxis : normalise(tip);
                const auto stretch = n <= 2U ? 1.0F : length(tip) / (0.76F * b);
                const auto frame = Mat4::frameAlongY(seat, stem);
                appendCylinder(mesh, frame, diameter * 0.5F, 0.06F * b, 0.07F * b, 24);
                appendCylinder(mesh, frame * Mat4::translation({ 0, 0.06F * b, 0 }), 0.028F * b, 0.028F * b,
                               0.7F * b * stretch, 8);
                appendCylinder(mesh, frame * Mat4::translation({ 0, 0.62F * b * stretch, 0 }), diameter * 0.3F,
                               diameter * 0.3F, 0.04F * b, 16);
            }
            return mesh;
        };
        // A two-stroke has no valves: its ports are windows in the cylinder
        // wall, each from where the piston uncovers it down to where it is
        // fully open. The exhaust faces the exhaust side; the transfers come
        // in a pair on the flanks, turned a little to the back, half their
        // width each; a cylinder intake port is on the back wall, uncovered by
        // the skirt's lower edge, its top where that edge stands at top dead
        // centre (TwoStrokePorts' intakePortOpenAreaMm2).
        const auto wristAt = [&](double fromTopDegrees) {
            const auto at = evaluateCylinderKinematics(config_, reference_, i,
                reference_.topDeadCentreAngleDegrees[i] + fromTopDegrees, 0.0);
            return world(at.wristPinXMm, at.wristPinYMm, cylinder.z);
        };
        const auto crownAt = [&](double fromTopDegrees) { return wristAt(fromTopDegrees) + axis * cylinder.compressionHeight; };
        const auto window = [&](Mesh& mesh, Vec3 facing, double widthMm, Vec3 upper, Vec3 lower) {
            const auto tangent = normalise(cross(axis, facing));
            const auto centre = (upper + lower) * 0.5F + facing * (0.52F * b);
            appendBox(mesh, Mat4::basis(tangent, facing, cross(tangent, facing), centre),
                      { std::clamp(static_cast<float>(widthMm), 1.0F, 0.9F * b), 0.05F * b,
                        std::max(1.0F, length(upper - lower)) });
            return (upper + lower) * 0.5F + facing * (0.5F * b);
        };
        const auto twoStrokeCycle = config_.cycle == EngineCycle::twoStroke;
        if (twoStrokeCycle) {
            const auto& ports = config_.twoStroke;
            const auto atBottom = crownAt(180.0);
            Mesh transfers, exhaust;
            // About 100 degrees round from the exhaust.
            cylinder.transferFacing = normalise(side * -0.17F + lateral * 0.98F);
            const auto transferWidth = 0.5 * transferPortWidthMm(ports, config);
            const auto transferTop = crownAt(ports.transferPortOpenDegrees);
            cylinder.transferWindowCentre = window(transfers, cylinder.transferFacing, transferWidth, transferTop, atBottom);
            (void)window(transfers, normalise(side * -0.17F - lateral * 0.98F), transferWidth, transferTop, atBottom);
            if (ports.intake == TwoStrokeIntake::cylinderPort)
                cylinder.intakeWindowCentre = window(transfers, -side, intakePortWidthMm(ports, config),
                    wristAt(0.0) - axis * skirt, wristAt(ports.intakePortOpenDegreesBtdc) - axis * skirt);
            const auto exhaustTop = crownAt(ports.exhaustPortOpenDegrees);
            const auto exhaustWidth = exhaustPortWidthMm(ports, config);
            cylinder.exhaustWindowCentre = window(exhaust, side, exhaustWidth, exhaustTop, atBottom);
            cylinder.exhaustPortRoof = exhaustTop;
            cylinder.intakeValvePart = addPart(std::move(transfers), SceneMaterial::intakeValve, layerValves);
            cylinder.exhaustValvePart = addPart(std::move(exhaust), SceneMaterial::exhaustValve, layerValves);
            if (hasPowerValve(ports)) {
                // A guillotine just outside the window, its lower edge on
                // the port's roof when open; shut, it drops to the roof the
                // valve gives, which opens the port later.
                const auto drop = crownAt(ports.exhaustPortOpenDegrees) - crownAt(ports.powerValveClosedExhaustPortOpenDegrees);
                const auto height = length(drop) + 0.16F * b;
                const auto tangent = normalise(cross(axis, side));
                Mesh blade;
                appendBox(blade, Mat4::basis(tangent, side, axis, exhaustTop + axis * (0.5F * height) + side * (0.58F * b)),
                          { std::clamp(static_cast<float>(exhaustWidth), 1.0F, 0.9F * b) * 1.04F, 0.04F * b, height });
                cylinder.powerValvePart = addPart(std::move(blade), SceneMaterial::steel, layerValves);
                cylinder.powerValveDrop = drop;
            }
            // The crank's centre level with this cylinder, and the crankcase
            // round it just clear of the webs (buildCrankshaft's counterweight).
            const auto k = evaluateCylinderKinematics(config_, reference_, i, 0.0, 0.0);
            const auto crankshaft = std::find_if(config_.crankshafts.begin(), config_.crankshafts.end(),
                [&k](const CrankshaftConfig& item) { return item.id == k.crankshaftId; });
            cylinder.crankCentre = crankshaft == config_.crankshafts.end() ? Vec3 { 0.0F, 0.0F, cylinder.z }
                : world(crankshaft->positionXMm, crankshaft->positionYMm, cylinder.z);
            const auto throwRadius = 0.5F * static_cast<float>(config.strokeMm);
            const auto counterweight = std::min(0.62F * b, (static_cast<float>(config.connectingRodMm) - throwRadius - 0.32F * b) * 0.9F);
            crankcaseRadius_ = std::max(crankcaseRadius_, std::max(counterweight, throwRadius + 0.27F * b) + 0.1F * b);
            cylinder.barrelRadius = 0.70F * b;
        } else {
            cylinder.intakeValvePart = addPart(valves(config.intakeValveCount, valveDiameterMm(config, true),
                cylinder.intakeValveAxis, -1.0F), SceneMaterial::intakeValve, layerValves);
            cylinder.exhaustValvePart = addPart(valves(config.exhaustValveCount, valveDiameterMm(config, false),
                cylinder.exhaustValveAxis, 1.0F), SceneMaterial::exhaustValve, layerValves);
        }

        Mesh flame;
        appendSphere(flame, Mat4::identity(), 0.42F * b, 24, 12);
        cylinder.flamePart = addPart(std::move(flame), SceneMaterial::flame, layerCombustion);

        // Liner, open at both ends: the X-ray view looks straight through it.
        Mesh liner;
        const auto linerBottom = bottomWrist - axis * (skirt + 0.1F * b);
        appendCylinder(liner, cylinderFrame(linerBottom, axis), 0.56F * b, 0.56F * b,
                       length(cylinder.deckCentre - linerBottom), 40, false, false);
        solids_.push_back(cylinderSolid(linerBottom, axis, 0.56F * b, length(cylinder.deckCentre - linerBottom)));
        cylinder.linerPart = addPart(std::move(liner), SceneMaterial::blockShell, layerStructure);

        cylinders_.push_back(cylinder);
    }
}

void EngineModel3D::buildCrankshaft() {
    struct Group final {
        std::uint32_t crankshaftId {};
        Vec3 pin;
        Vec3 origin;
        float zMin {};
        float zMax {};
        float bore {};
        float rodLength {};
        std::size_t reference {};
        std::uint32_t journalId {};
    };
    std::vector<Group> groups;
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto& config = config_.cylinders[i];
        if (config.connectingRodType == ConnectingRodType::articulated) continue;
        const auto k = evaluateCylinderKinematics(config_, reference_, i, 0.0, 0.0);
        const auto pin = world(k.crankPinXMm, k.crankPinYMm, 0.0F);
        const auto z = cylinders_[i].z;
        // Rods on one journal share its pin. A journal per cylinder pointing
        // the same way is shared too within a row (a V's banks sit 0.45 pitch
        // apart), not across rows (0.55 pitch): two neighbouring rows whose
        // pins point alike, as in a V12's middle, are two throws.
        const auto shared = std::find_if(groups.begin(), groups.end(), [&](const Group& group) {
            if (group.crankshaftId != k.crankshaftId || length(group.pin - pin) >= 0.5F) return false;
            if (group.journalId == config.crankJournalId) return true;
            return z - group.zMax < pitch_ * 0.5F && group.zMin - z < pitch_ * 0.5F;
        });
        if (shared != groups.end()) {
            shared->zMin = std::min(shared->zMin, z);
            shared->zMax = std::max(shared->zMax, z);
            continue;
        }
        const auto crankshaft = std::find_if(config_.crankshafts.begin(), config_.crankshafts.end(),
            [&k](const CrankshaftConfig& item) { return item.id == k.crankshaftId; });
        const auto origin = crankshaft == config_.crankshafts.end() ? Vec3 {}
            : world(crankshaft->positionXMm, crankshaft->positionYMm, 0.0F);
        groups.push_back({ k.crankshaftId, pin, origin, z, z, cylinders_[i].bore,
                           static_cast<float>(config.connectingRodMm), i, config.crankJournalId });
    }

    std::vector<std::uint32_t> crankshaftIds;
    for (const auto& group : groups) {
        const auto b = group.bore;
        const auto radius = length(group.pin - group.origin);
        const auto zCentre = 0.5F * (group.zMin + group.zMax);
        const auto pinHalf = 0.5F * (group.zMax - group.zMin) + 0.14F * b;
        const auto webThickness = 0.10F * b;
        // Keep the counterweight clear of the piston skirt at bottom dead centre.
        const auto counterweight = std::min(0.62F * b, (group.rodLength - radius - 0.32F * b) * 0.9F);
        Mesh mesh;
        appendShaft(mesh, { 0.0F, radius, 0.0F }, zCentre - pinHalf, 2.0F * pinHalf, 0.2F * b, 28);
        std::vector<Vec2> outline;
        for (int step = 0; step <= 14; ++step) {
            const auto a = pi * (200.0F + 10.0F * static_cast<float>(step)) / 180.0F;
            outline.push_back({ counterweight * std::cos(a), counterweight * std::sin(a) });
        }
        for (int step = 0; step < 20; ++step) {
            const auto a = 2.0F * pi * static_cast<float>(step) / 20.0F;
            outline.push_back({ 0.27F * b * std::cos(a), radius + 0.27F * b * std::sin(a) });
            outline.push_back({ 0.27F * b * std::cos(a), 0.27F * b * std::sin(a) });
        }
        for (const auto sideSign : { -1.0F, 1.0F })
            appendConvexExtrusion(mesh, Mat4::translation({ 0, 0, zCentre + sideSign * (pinHalf + webThickness * 0.5F) }),
                                  outline, webThickness);
        // Mesh is in the crankshaft frame: translate by the origin when posed.
        throws_.push_back({ group.origin, group.reference, addPart(std::move(mesh), SceneMaterial::forged, layerMechanism) });
        if (std::find(crankshaftIds.begin(), crankshaftIds.end(), group.crankshaftId) == crankshaftIds.end())
            crankshaftIds.push_back(group.crankshaftId);
    }

    // Main shaft, nose pulley and flywheel of each crankshaft.
    for (const auto id : crankshaftIds) {
        float zMin = 1.0e9F, zMax = -1.0e9F, b = 0.0F, radius = 0.0F;
        std::size_t firstThrow = 0;
        bool found = false;
        for (std::size_t t = 0; t < throws_.size(); ++t) {
            const auto& group = groups[t];
            if (group.crankshaftId != id) continue;
            if (!found) { firstThrow = t; found = true; }
            zMin = std::min(zMin, group.zMin);
            zMax = std::max(zMax, group.zMax);
            b = std::max(b, group.bore);
            radius = std::max(radius, length(group.pin - group.origin));
        }
        Mesh shaft;
        const auto start = zMin - pitch_ * 0.5F, end = zMax + pitch_ * 0.5F;
        // Main journals between the throws only: across a throw there is
        // nothing but its pin between the webs, which is where the rod's big
        // end swings (a shaft drawn through it put every rod through the
        // crank at bottom dead centre, owner 2026-11-14).
        std::vector<std::pair<float, float>> spans;
        for (std::size_t t = 0; t < throws_.size(); ++t) {
            const auto& group = groups[t];
            if (group.crankshaftId != id) continue;
            const auto halfWidth = 0.5F * (group.zMax - group.zMin) + 0.14F * group.bore + 0.10F * group.bore;
            const auto centre = 0.5F * (group.zMin + group.zMax);
            spans.emplace_back(centre - halfWidth, centre + halfWidth);
        }
        std::sort(spans.begin(), spans.end());
        auto journalFrom = start;
        for (const auto& [front, back] : spans) {
            // The web overlaps the journal a little, so the two read as one forging.
            if (front + 0.02F * b > journalFrom) {
                appendShaft(shaft, {}, journalFrom, front + 0.02F * b - journalFrom, 0.23F * b, 32);
                mainJournals_.push_back({ journalFrom, front + 0.02F * b, 0.23F * b });
            }
            journalFrom = std::max(journalFrom, back - 0.02F * b);
        }
        if (end > journalFrom) {
            appendShaft(shaft, {}, journalFrom, end - journalFrom, 0.23F * b, 32);
            mainJournals_.push_back({ journalFrom, end, 0.23F * b });
        }
        // Nose pulley with a timing mark, flywheel with a ring gear and bolts:
        // round parts, so the marks are what shows the rotation.
        const auto pulleyLength = 0.3F * b;
        appendShaft(shaft, {}, start - pulleyLength, pulleyLength, 0.6F * b, 40);
        const auto origin = throws_[firstThrow].origin;
        solids_.push_back(cylinderSolid(origin + zAxis * (start - pulleyLength), zAxis, 0.6F * b, pulleyLength));
        appendTorus(shaft, Mat4::translation({ 0, 0, start - pulleyLength * 0.5F }) * Mat4::rotationX(pi * 0.5F),
                    0.6F * b, 0.035F * b, 40, 6);
        appendBox(shaft, Mat4::translation({ 0, 0.5F * b, start - pulleyLength - 0.01F * b }),
                  { 0.06F * b, 0.2F * b, 0.03F * b });
        const auto flywheelRadius = std::max(radius + 0.8F * b, 1.15F * b);
        const auto flywheelThickness = 0.22F * b;
        flywheelEndZ_ = std::max(flywheelEndZ_, end + flywheelThickness);
        flywheelRadius_ = std::max(flywheelRadius_, flywheelRadius);
        appendShaft(shaft, {}, end, flywheelThickness, flywheelRadius, 64);
        solids_.push_back(cylinderSolid(origin + zAxis * end, zAxis, flywheelRadius, flywheelThickness));
        appendTorus(shaft, Mat4::translation({ 0, 0, end + flywheelThickness * 0.5F }) * Mat4::rotationX(pi * 0.5F),
                    flywheelRadius, 0.04F * b, 64, 6);
        for (int bolt = 0; bolt < 6; ++bolt) {
            const auto a = 2.0F * pi * static_cast<float>(bolt) / 6.0F;
            appendShaft(shaft, { 0.32F * flywheelRadius * std::cos(a), 0.32F * flywheelRadius * std::sin(a), 0 },
                        end + flywheelThickness, 0.05F * b, 0.06F * b, 12);
        }
        appendBox(shaft, Mat4::translation({ 0, flywheelRadius * 0.82F, end + flywheelThickness + 0.01F * b }),
                  { 0.08F * b, 0.22F * flywheelRadius, 0.03F * b });
        rotatingParts_.push_back(addPart(std::move(shaft), SceneMaterial::steel, layerMechanism));
        rotatingThrow_.push_back(firstThrow);
    }
}

void EngineModel3D::buildStructure() {
    if (config_.cycle == EngineCycle::twoStroke && !radialLike_) {
        buildTwoStrokeStructure();
        return;
    }
    // Group the cylinders of each bank; a radial gets one group per cylinder.
    std::vector<std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto* bank = bankFor(config_, config_.cylinders[i]);
        const auto key = radialLike_ || bank == nullptr ? (radialLike_ ? i : 0U)
            : static_cast<std::size_t>(bank - config_.banks.data());
        if (groups.size() <= key) groups.resize(key + 1U);
        groups[key].push_back(i);
    }
    const auto crankOrigin = throws_.empty() ? Vec3 {} : throws_.front().origin;
    float zMin = 1.0e9F, zMax = -1.0e9F, b = 0.0F, radius = 0.0F;
    for (const auto& c : cylinders_) { zMin = std::min(zMin, c.z); zMax = std::max(zMax, c.z); b = std::max(b, c.bore); }
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto k = evaluateCylinderKinematics(config_, reference_, i, 0.0, 0.0);
        radius = std::max(radius, length(world(k.crankPinXMm, k.crankPinYMm, 0.0F) - crankOrigin));
    }

    // The shapes stay inside the solids listed beside them: the ducts are
    // routed round those.
    const auto airCooled = !config_.thermal.liquidCooled;
    Mesh heads, block, headDetail, blockDetail;
    const auto hexHead = [](Mesh& mesh, Vec3 at, Vec3 out, float radius) {
        appendCylinder(mesh, Mat4::frameAlongY(at, out), radius, radius, 1.1F * radius, 6, false, true);
    };
    for (const auto& group : groups) {
        if (group.empty()) continue;
        const auto& first = cylinders_[group.front()];
        const auto axis = first.axis;
        const auto side = first.exhaustSide;
        const auto lateral = normalise(cross(side, axis));
        Vec3 deck {};
        float groupMin = 1.0e9F, groupMax = -1.0e9F;
        for (const auto index : group) {
            deck += cylinders_[index].deckCentre;
            groupMin = std::min(groupMin, cylinders_[index].z);
            groupMax = std::max(groupMax, cylinders_[index].z);
        }
        deck = deck * (1.0F / static_cast<float>(group.size()));
        const auto span = radialLike_ ? 1.2F * b : groupMax - groupMin + pitch_ * 0.92F;
        // The head: one casting a bank, or one finned head a cylinder when air
        // cools it.
        const auto headAt = [&](Vec3 centre) { return Mat4::basis(side, axis, lateral, centre + axis * (0.31F * b)); };
        if (airCooled) {
            const auto length = radialLike_ ? span : std::min(1.25F * b, 0.96F * pitch_);
            for (const auto index : group) {
                const auto centre = cylinders_[index].deckCentre;
                appendRoundedBox(heads, headAt(centre), { 1.22F * b, 0.62F * b, 0.88F * length }, 0.1F * b);
                constexpr int fins = 6;
                for (int k = 0; k < fins; ++k)
                    appendRoundedBox(headDetail,
                                     Mat4::basis(side, lateral, axis * -1.0F,
                                                 centre + axis * ((0.04F + 0.1F * static_cast<float>(k)) * b)),
                                     { 1.4F * b, length, 0.03F * b }, 0.014F * b, 1);
            }
        } else {
            appendRoundedBox(heads, headAt(deck), { 1.36F * b, 0.62F * b, span }, 0.07F * b);
            // The joint face it is bolted down on.
            appendRoundedBox(headDetail, Mat4::basis(side, axis, lateral, deck + axis * (0.035F * b)),
                             { 1.4F * b, 0.07F * b, span }, 0.03F * b, 2);
        }
        solids_.push_back(boxSolid(side, axis, lateral, deck + axis * (0.31F * b), { 1.4F * b, 0.62F * b, span }));
        if (!radialLike_) {
            const auto deckDistance = dot(deck - crankOrigin, axis);
            const auto height = std::max(0.2F * b, deckDistance - 0.25F * b);
            const auto centre = Vec3 { crankOrigin.x, crankOrigin.y, deck.z } + axis * (0.25F * b + height * 0.5F);
            if (airCooled) {
                // A barrel a cylinder, its fins from the crankcase to the head.
                const auto fins = std::max(3, static_cast<int>(height / (0.1F * b)));
                for (const auto index : group) {
                    const Vec3 foot = Vec3 { crankOrigin.x, crankOrigin.y, cylinders_[index].z } + axis * (0.25F * b);
                    appendCylinder(block, cylinderFrame(foot, axis), 0.57F * b, 0.57F * b, height, 40, false, false);
                    for (int k = 0; k < fins; ++k)
                        appendCylinder(blockDetail,
                                       cylinderFrame(foot + axis * (height * (static_cast<float>(k) + 0.4F)
                                                                    / static_cast<float>(fins)), axis),
                                       0.625F * b, 0.625F * b, 0.025F * b, 36);
                }
            } else {
                // The water jackets: one wall round the bank, bulging round
                // each cylinder.
                std::vector<Vec2> wall;
                const auto side0 = 0.565F * b, bulge = 0.625F * b;
                const auto notch = std::sqrt(bulge * bulge - side0 * side0);
                auto ordered = group;
                std::sort(ordered.begin(), ordered.end(), [&](std::size_t i, std::size_t j) {
                    return dot(cylinders_[i].deckCentre - deck, lateral) < dot(cylinders_[j].deckCentre - deck, lateral);
                });
                wall.push_back({ -0.5F * span, side0 });
                for (const auto index : ordered) {
                    const auto at = dot(cylinders_[index].deckCentre - deck, lateral);
                    for (int k = -4; k <= 4; ++k) {
                        const auto x = notch * static_cast<float>(k) / 4.0F;
                        if (std::abs(at + x) < 0.5F * span - 0.02F * b && at + x > wall.back().x + 0.01F * b)
                            wall.push_back({ at + x, std::sqrt(bulge * bulge - x * x) });
                    }
                }
                wall.push_back({ 0.5F * span, side0 });
                const auto half = wall.size();
                for (std::size_t k = 0; k < half; ++k) wall.push_back({ wall[half - 1U - k].x, -wall[half - 1U - k].y });
                appendRoundedExtrusion(block, Mat4::basis(lateral, side, axis, centre), roundedOutline(wall, 0.05F * b),
                                       height, 0.02F * b, 1);
                // Stiffening ribs between the cylinders, and the deck's edge.
                for (std::size_t k = 0; k + 1U < ordered.size(); ++k) {
                    const auto at = 0.5F * (dot(cylinders_[ordered[k]].deckCentre - deck, lateral)
                                            + dot(cylinders_[ordered[k + 1U]].deckCentre - deck, lateral));
                    appendRoundedBox(blockDetail, Mat4::basis(side, axis, lateral, centre + lateral * at),
                                     { 1.25F * b, 0.98F * height, 0.06F * b }, 0.02F * b, 1);
                }
                appendRoundedBox(blockDetail, Mat4::basis(side, axis, lateral, centre + axis * (0.5F * height - 0.05F * b)),
                                 { 1.25F * b, 0.1F * b, span }, 0.03F * b, 2);
            }
            solids_.push_back(boxSolid(side, axis, lateral, centre, { 1.25F * b, height, span }));
        }
    }
    const auto length = zMax - zMin + pitch_;
    if (radialLike_) {
        std::vector<Vec2> round;
        const auto drum = radius + 0.7F * b;
        for (int k = 0; k < 48; ++k) {
            const auto a = 2.0F * pi * static_cast<float>(k) / 48.0F;
            round.push_back({ drum * std::cos(a), drum * std::sin(a) });
        }
        const auto drumLength = 1.5F * b + (zMax - zMin);
        appendRoundedExtrusion(block, Mat4::translation({ crankOrigin.x, crankOrigin.y, 0.5F * (zMin + zMax) }),
                               roundedOutline(round, 0.2F * b), drumLength, 0.16F * b);
        // A fin tube a cylinder between the drum and its head, and the case's
        // through bolts.
        for (const auto& c : cylinders_) {
            const auto foot = Vec3 { crankOrigin.x, crankOrigin.y, c.z } + c.axis * drum;
            const auto run = dot(c.deckCentre - foot, c.axis);
            const auto fins = std::max(2, static_cast<int>(run / (0.075F * b)));
            for (int k = 0; airCooled && run > 0.1F * b && k < fins; ++k)
                appendCylinder(blockDetail,
                               cylinderFrame(foot + c.axis * (run * (static_cast<float>(k) + 0.4F) / static_cast<float>(fins)),
                                             c.axis), 0.66F * b, 0.66F * b, 0.022F * b, 40);
            const auto between = normalise(c.axis + normalise(cross(zAxis, c.axis)) * 0.7F);
            hexHead(blockDetail, Vec3 { crankOrigin.x, crankOrigin.y, zMin - 0.75F * b } + between * (0.82F * drum),
                    zAxis * -1.0F, 0.05F * b);
        }
        solids_.push_back(cylinderSolid(Vec3 { crankOrigin.x, crankOrigin.y, zMin - 0.75F * b }, zAxis, radius + 0.7F * b,
                                        1.5F * b + (zMax - zMin)));
    } else {
        const auto halfWidth = radius + 0.7F * b;
        const auto top = crankOrigin.y + 0.3F * b;
        const auto bottom = crankOrigin.y - (radius + 0.68F * b);
        const auto zCentre = 0.5F * (zMin + zMax);
        // The crankcase: sloping shoulders, full width at the crank, drawn in
        // a little to the sump's rail. A rib over each main bearing.
        const auto caseLength = length + pitch_ * 0.1F;
        const auto section = [&](float in) {
            const auto w = halfWidth - in;
            const auto low = bottom + in, high = top - in;
            return roundedOutline({ { -w, low + 0.3F * (high - low) }, { -0.92F * w, low }, { 0.92F * w, low },
                                    { w, low + 0.3F * (high - low) }, { w, low + 0.68F * (high - low) },
                                    { 0.72F * w, high }, { -0.72F * w, high }, { -w, low + 0.68F * (high - low) } },
                                  0.14F * b);
        };
        const auto place = Mat4::translation({ crankOrigin.x, 0.0F, zCentre });
        appendRoundedExtrusion(block, place, section(0.05F * b), caseLength, 0.07F * b);
        std::vector<float> bearings { zMin - 0.5F * pitch_, zMax + 0.5F * pitch_ };
        std::vector<float> rows;
        for (const auto& c : cylinders_) rows.push_back(c.z);
        std::sort(rows.begin(), rows.end());
        for (std::size_t k = 0; k + 1U < rows.size(); ++k)
            if (rows[k + 1U] - rows[k] > 0.3F * pitch_) bearings.push_back(0.5F * (rows[k] + rows[k + 1U]));
        for (const auto z : bearings)
            appendRoundedExtrusion(blockDetail, Mat4::translation({ crankOrigin.x, 0.0F, z }), section(0.0F), 0.07F * b,
                                   0.02F * b, 1);
        // The sump: its rail bolted under the crankcase, a shallow run and
        // the well the pickup sits in, towards the flywheel. A short engine's
        // is all well.
        const auto sumpWidth = 1.7F * halfWidth, sumpDepth = 0.56F * b, sumpHalf = 0.46F * length;
        std::vector<Vec2> profile { { -sumpHalf, bottom + 0.02F * b }, { -sumpHalf, bottom - 0.8F * sumpDepth },
                                    { -0.9F * sumpHalf, bottom - sumpDepth }, { 0.9F * sumpHalf, bottom - sumpDepth },
                                    { sumpHalf, bottom - 0.8F * sumpDepth }, { sumpHalf, bottom + 0.02F * b } };
        if (length > 2.2F * b)
            profile = { { -sumpHalf, bottom + 0.02F * b },        { -sumpHalf, bottom - 0.45F * sumpDepth },
                        { -0.15F * sumpHalf, bottom - 0.5F * sumpDepth }, { 0.1F * sumpHalf, bottom - sumpDepth },
                        { 0.9F * sumpHalf, bottom - sumpDepth },  { sumpHalf, bottom - 0.75F * sumpDepth },
                        { sumpHalf, bottom + 0.02F * b } };
        appendRoundedExtrusion(block, Mat4::basis(zAxis, yAxis, xAxis * -1.0F, { crankOrigin.x, 0.0F, zCentre }),
                               roundedOutline(profile, 0.1F * b), sumpWidth, 0.09F * b);
        appendRoundedBox(blockDetail, Mat4::translation({ crankOrigin.x, bottom - 0.03F * b, zCentre }),
                         { 1.84F * halfWidth, 0.06F * b, length * 0.97F }, 0.025F * b, 1);
        const auto boltCount = std::max(3, static_cast<int>(std::lround(2.0F * length / pitch_)) + 1);
        for (int k = 0; k < boltCount; ++k)
            for (const auto sign : { -1.0F, 1.0F })
                hexHead(blockDetail,
                        { crankOrigin.x + sign * 0.885F * halfWidth, bottom - 0.06F * b,
                          zCentre + (static_cast<float>(k) / static_cast<float>(boltCount - 1) - 0.5F) * 0.9F * length },
                        yAxis * -1.0F, 0.035F * b);
        hexHead(blockDetail, { crankOrigin.x, bottom - sumpDepth, zCentre + 0.6F * sumpHalf }, yAxis * -1.0F, 0.07F * b);
        solids_.push_back(boxSolid(xAxis, yAxis, zAxis, { crankOrigin.x, 0.5F * (top + bottom), zCentre },
                                   { 2.0F * halfWidth, top - bottom, length + pitch_ * 0.1F }));
        solids_.push_back(boxSolid(xAxis, yAxis, zAxis, { crankOrigin.x, bottom - 0.28F * b, zCentre },
                                   { 1.7F * halfWidth, 0.56F * b, length * 0.92F }));
    }
    (void)addPart(std::move(block), SceneMaterial::blockShell, layerStructure);
    (void)addPart(std::move(blockDetail), SceneMaterial::castDetail, layerStructure);
    (void)addPart(std::move(heads), SceneMaterial::headShell, layerStructure);
    addHeadShell(std::move(headDetail), SceneMaterial::castDetail);
}

void EngineModel3D::addHeadShell(Mesh mesh, SceneMaterial material) {
    if (mesh.empty()) return;
    headParts_.push_back(addPart(std::move(mesh), material, layerStructure));
}

void EngineModel3D::buildTwoStrokeStructure() {
    // A two-stroke is a round crankcase with no sump (the crankcase is its
    // charge pump, the oil comes with the fuel), a separate barrel on it for
    // each cylinder with the transfers cast in its flanks, and a thin head
    // over each with only its plug in it.
    Mesh heads, block, headDetail;
    const auto disc = [](float radius) {
        std::vector<Vec2> round;
        for (int k = 0; k < 40; ++k) {
            const auto a = 2.0F * pi * static_cast<float>(k) / 40.0F;
            round.push_back({ radius * std::cos(a), radius * std::sin(a) });
        }
        return roundedOutline(round, radius);
    };
    std::vector<std::vector<std::size_t>> cranks;
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto centre = cylinders_[i].crankCentre;
        const auto same = std::find_if(cranks.begin(), cranks.end(), [&](const std::vector<std::size_t>& group) {
            const auto other = cylinders_[group.front()].crankCentre;
            return std::abs(other.x - centre.x) < 0.5F && std::abs(other.y - centre.y) < 0.5F;
        });
        if (same == cranks.end()) cranks.push_back({ i });
        else same->push_back(i);
    }
    const auto radius = crankcaseRadius_;
    for (const auto& group : cranks) {
        float zMin = 1.0e9F, zMax = -1.0e9F, b = 0.0F;
        for (const auto index : group) {
            zMin = std::min(zMin, cylinders_[index].z);
            zMax = std::max(zMax, cylinders_[index].z);
            b = std::max(b, cylinders_[index].bore);
        }
        // To just short of the main shaft's ends, where the pulley and the
        // flywheel stand outside it.
        const auto start = zMin - 0.45F * pitch_;
        const auto span = zMax - zMin + 0.9F * pitch_;
        const auto centre = cylinders_[group.front()].crankCentre;
        const auto base = Vec3 { centre.x, centre.y, start };
        appendRoundedExtrusion(block, Mat4::translation(base + zAxis * (0.5F * span)), disc(radius), span, 0.1F * b);
        solids_.push_back(cylinderSolid(base, zAxis, radius, span));
    }
    for (auto& c : cylinders_) {
        const auto b = c.bore;
        const auto axis = c.axis;
        const auto side = c.exhaustSide;
        const auto tangent = normalise(cross(axis, side));
        // Standing in the crankcase's top, so the two read as one casting.
        c.barrelBottom = 0.8F * radius;
        const auto bottom = c.crankCentre + axis * c.barrelBottom;
        const auto height = std::max(0.2F * b, dot(c.deckCentre - bottom, axis));
        appendCylinder(block, cylinderFrame(bottom, axis), c.barrelRadius, c.barrelRadius, height, 40, false, false);
        solids_.push_back(cylinderSolid(bottom, axis, c.barrelRadius, height));
        // The base flange it is bolted down by.
        const auto flange = bottom + axis * (0.2F * radius + 0.03F * b);
        appendRoundedBox(block, Mat4::basis(side, axis, normalise(cross(side, axis)), flange),
                         { 1.55F * b, 0.06F * b, 1.4F * b }, 0.028F * b, 2);
        if (c.powerValvePart != 0xFFFFU) {
            // The valve's housing, cast with the barrel just above the
            // exhaust port's roof (its blade slides in the wall there), and
            // the actuator's round cover on its end. It stood 0.58 bore out
            // from the barrel, a grey box floating over the pipe (owner
            // 2026-11-14).
            const auto inner = c.barrelRadius - 0.08F * b;
            const auto outer = c.barrelRadius + 0.22F * b;
            const auto housing = c.exhaustPortRoof + axis * (0.14F * b) + side * (0.5F * (inner + outer));
            const Vec3 size { 0.9F * b, outer - inner, 0.22F * b };
            appendBox(block, Mat4::basis(tangent, side, axis, housing), size);
            solids_.push_back(boxSolid(tangent, side, axis, housing, size));
            const auto cover = housing + tangent * (0.45F * b);
            appendCylinder(block, Mat4::frameAlongY(cover, tangent), 0.11F * b, 0.11F * b, 0.10F * b, 24);
            solids_.push_back(cylinderSolid(cover, tangent, 0.11F * b, 0.10F * b));
        }
        constexpr float headHeight = 0.26F;
        // A dome on the barrel, its stud nuts round it.
        const auto across = normalise(cross(side, axis));
        appendRoundedExtrusion(heads, Mat4::basis(across, side, axis, c.deckCentre + axis * (0.5F * headHeight * b)),
                               disc(0.72F * b), headHeight * b, 0.12F * b, 4);
        for (int k = 0; k < 6; ++k) {
            const auto a = pi / 6.0F + pi * static_cast<float>(k) / 3.0F;
            appendCylinder(headDetail,
                           cylinderFrame(c.deckCentre + axis * (0.2F * b) + (side * std::cos(a) + across * std::sin(a)) * (0.6F * b),
                                         axis), 0.06F * b, 0.06F * b, 0.09F * b, 6, false, true);
        }
        appendCylinder(heads, cylinderFrame(c.deckCentre + axis * (headHeight * b), axis), 0.09F * b, 0.09F * b,
                       0.16F * b, 12);
        solids_.push_back(cylinderSolid(c.deckCentre, axis, 0.72F * b, headHeight * b));
    }
    (void)addPart(std::move(block), SceneMaterial::blockShell, layerStructure);
    (void)addPart(std::move(heads), SceneMaterial::headShell, layerStructure);
    addHeadShell(std::move(headDetail), SceneMaterial::castDetail);
}

void EngineModel3D::buildDucts() {
    Mesh exhaust;
    float bore = 0.0F;
    // A two-stroke V's carburettors stand in the valley between its banks,
    // pointing out of it, as on every V-twin and V4 two-stroke built.
    std::optional<Vec3> valley;
    if (config_.cycle == EngineCycle::twoStroke && !radialLike_) {
        std::vector<Vec3> bankAxes;
        for (const auto& c : cylinders_) {
            const auto axis = normalise(Vec3 { c.axis.x, c.axis.y, 0.0F });
            if (std::none_of(bankAxes.begin(), bankAxes.end(), [&](Vec3 seen) { return dot(seen, axis) > 0.999F; }))
                bankAxes.push_back(axis);
        }
        if (bankAxes.size() == 2U && dot(bankAxes[0], bankAxes[1]) > -0.95F)
            valley = normalise(bankAxes[0] + bankAxes[1]);
    }
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto& cylinder = cylinders_[i];
        const auto& config = config_.cylinders[i];
        const auto b = cylinder.bore;
        bore = std::max(bore, b);
        // A rotor's three faces open onto its one pair of ports.
        if (config_.cycle == EngineCycle::rotary && i % 3U != 0U) continue;
        const auto axis = cylinder.axis;
        const auto side = cylinder.exhaustSide;

        // Intake port: behind the intake valves, out of the head; the runner
        // itself is laid out from the intake path.
        const auto intakeDiameter = config.intakeRunnerDiameterMm > 0.0
            ? static_cast<float>(config.intakeRunnerDiameterMm) : 0.36F * b;
        auto intakePort = cylinder.deckCentre + axis * (0.42F * b) - side * (0.70F * b);
        auto intakeOut = radialLike_ ? -side : normalise(axis * 0.35F - side);
        const auto rotary = config_.cycle == EngineCycle::rotary;
        if (rotary) {
            intakePort = cylinder.rotaryIntake.mouth;
            intakeOut = cylinder.rotaryIntake.out;
        }
        const auto twoStrokeBarrel = config_.cycle == EngineCycle::twoStroke && !radialLike_;
        if (twoStrokeBarrel) {
            // The transfer duct, in gas-flow order: out of the crankcase's
            // top into the barrel's flank, up its wall and in at the window;
            // its twin is the mirror image on the other flank.
            const auto facing = cylinder.transferFacing;
            const auto wall = 0.5F * (0.56F * b + cylinder.barrelRadius) + 0.04F * b;
            const auto base = cylinder.crankCentre + axis * (0.55F * crankcaseRadius_) + facing * wall;
            const auto window = cylinder.transferWindowCentre;
            const auto belowWindow = window + facing * (wall - 0.5F * b) - axis * (0.30F * b);
            const auto startOfRise = cylinder.crankCentre + axis * (cylinder.barrelBottom + 0.10F * b) + facing * wall;
            const auto lateral = normalise(cross(axis, side));
            if (config_.twoStroke.intake == TwoStrokeIntake::cylinderPort) {
                // Through the back wall of the barrel, under the transfers;
                // the carburettor on its spigot, a reed in it if fitted.
                intakeOut = valley ? normalise(*valley - side * 0.5F) : -side;
                intakePort = cylinder.intakeWindowCentre - side * (cylinder.barrelRadius - 0.5F * b + 0.04F * b);
            } else {
                // A reed block on the crankcase's back, under the barrel,
                // the carburettor behind it pointing back and up; in a V's
                // valley, out of the valley clear of both barrels.
                intakeOut = valley ? *valley : normalise(-side + axis * 0.5F);
                auto reach = crankcaseRadius_;
                if (valley) {
                    const auto sine = std::sqrt(std::max(0.05F, 1.0F - dot(*valley, axis) * dot(*valley, axis)));
                    reach = std::max(reach, (cylinder.barrelRadius + 0.6F * intakeDiameter) / sine);
                    // The reed block on the port and the carburettor's lip
                    // are wider than the port (0.68 and 0.72 of the
                    // throttle): they clear the barrels too (a V4's clipped
                    // them by 3 mm).
                    auto throttle = static_cast<float>(config_.intake.throttleDiameterMm);
                    for (const auto& path : config_.intakePaths)
                        if (std::find(path.cylinderIds.begin(), path.cylinderIds.end(), config.id) != path.cylinderIds.end())
                            throttle = static_cast<float>(path.geometry.throttleDiameterMm);
                    reach = std::max(reach, (cylinder.barrelRadius + 0.72F * std::max(5.0F, throttle) + 3.0F) / sine);
                }
                intakePort = cylinder.crankCentre + intakeOut * reach;
            }
            auto anchor = portAnchor(config.id, intakePort, intakeOut, intakeDiameter, window);
            anchor.transferDuct = { base, startOfRise, belowWindow, window };
            anchor.transferMirrorPoint = cylinder.crankCentre;
            anchor.transferMirrorNormal = lateral;
            // Upright in a valley, a slide rises along the crank.
            anchor.carburettorUp = valley ? zAxis : yAxis;
            intakePorts_.push_back(std::move(anchor));
        } else {
            intakePorts_.push_back(portAnchor(config.id, intakePort, intakeOut, intakeDiameter,
                                               rotary ? cylinder.rotaryIntake.inner
                                                      : cylinder.deckCentre + axis * (0.12F * b) - side * (0.22F * b)));
        }

        if (twoStrokeBarrel) {
            // Exhaust port: out of its window through the barrel's wall to the
            // spigot the pipe is clamped on, sloping a little down. As wide
            // as the round hole of the windows' full area (owner 2026-11-30:
            // drawn at 0.45 bore whatever the window), held to the barrel.
            const auto exhaustDiameter = std::clamp(
                static_cast<float>(std::sqrt(4.0 * exhaustPortsGeometricAreaMm2(config_.twoStroke, config)
                    / std::numbers::pi)),
                0.2F * b, 0.8F * b);
            const auto exhaustInner = cylinder.exhaustWindowCentre;
            const auto spigot = exhaustInner + side * (cylinder.barrelRadius - 0.5F * b + 0.06F * b);
            const auto exhaustOut = normalise(side - axis * 0.2F);
            const auto exhaustEnd = spigot + exhaustOut * (0.35F * b);
            appendTube(exhaust, catmullRom({ exhaustInner, spigot, exhaustEnd }, 10), { exhaustDiameter * 0.5F }, 18);
            exhaustPorts_.push_back(portAnchor(config.id, exhaustEnd, exhaustOut, exhaustDiameter, exhaustInner));
        } else {
            // Exhaust port stub: out of the head on the exhaust side, as wide
            // as the port the engine flows (all its valves' effective area
            // in one round stub, the diameter the port editor shows; owner
            // 2026-11-27: a new port size moved nothing). A production
            // four-valve port draws within 1 % of the 0.34 bore it was drawn
            // at before. A rotary's ports run as valves: drawn the same way
            // (owner 2026-11-30: drawn at 0.34 bore whatever was set).
            const auto exhaustDiameter = static_cast<float>(
                cylinderExhaustPortDiameterMm(camshaftOfCylinder(config_, config), config));
            const auto exhaustInner = rotary ? cylinder.rotaryExhaust.inner
                                             : cylinder.deckCentre + axis * (0.1F * b) + side * (0.22F * b);
            const auto exhaustOut = rotary ? cylinder.rotaryExhaust.out : normalise(side - axis * 0.25F);
            const auto exhaustPort = rotary ? (cylinder.rotaryExhaust.inner + cylinder.rotaryExhaust.mouth) * 0.5F
                                            : cylinder.deckCentre + axis * (0.3F * b) + side * (0.70F * b);
            const auto exhaustEnd = rotary ? cylinder.rotaryExhaust.mouth : exhaustPort + exhaustOut * (0.6F * b);
            appendTube(exhaust, catmullRom({ exhaustInner, exhaustPort, exhaustEnd }, 10), { exhaustDiameter * 0.5F }, 18);
            exhaustPorts_.push_back(portAnchor(config.id, exhaustEnd, exhaustOut, exhaustDiameter, exhaustInner));
        }

        // The injector. A port injector sits in the runner just out of the
        // head, above it, spraying at the back of the intake valves; a direct
        // injector sits in the head on the intake side, under the valves,
        // spraying across the chamber. A cylinder fed by a carburettor has
        // none: its fuel comes with the air.
        const auto carburetted = std::any_of(config_.intakePaths.begin(), config_.intakePaths.end(),
            [&config](const IntakePathConfig& path) {
                return path.geometry.carburettor.enabled
                    && std::find(path.cylinderIds.begin(), path.cylinderIds.end(), config.id) != path.cylinderIds.end();
            });
        if (carburetted) continue;
        const auto direct = config_.injection.mode == InjectionMode::direct;
        // A ported two-stroke's sprays from its reed manifold through the reeds.
        const auto reeds = !direct && !intakePorts_.back().transferDuct.empty();
        auto& drawn = cylinders_[i];
        drawn.injectorTip = direct ? cylinder.deckCentre + axis * (0.10F * b) - side * (0.42F * b)
            : reeds ? intakePort + intakeOut * (0.45F * b) + intakePorts_.back().carburettorUp * (0.30F * b)
                    : intakePort + intakeOut * (0.30F * b) + axis * (0.22F * b);
        const auto target = direct ? cylinder.deckCentre - axis * (0.35F * b) + side * (0.10F * b)
            : reeds ? intakePort
                    : intakePorts_.back().inner;
        drawn.injectorAim = normalise(target - drawn.injectorTip);
        Mesh injector;
        const auto nozzle = 0.10F * b;
        const auto bodyLength = 0.34F * b;
        const auto back = drawn.injectorTip - drawn.injectorAim * (nozzle + bodyLength + 0.12F * b);
        const auto frame = Mat4::frameAlongY(back, drawn.injectorAim);
        // Connector, body, then the nozzle ending at the tip.
        appendCylinder(injector, frame, 0.07F * b, 0.07F * b, 0.12F * b, 12);
        appendCylinder(injector, frame * Mat4::translation({ 0.0F, 0.12F * b, 0.0F }), 0.085F * b, 0.07F * b,
                       bodyLength, 16);
        appendCylinder(injector, frame * Mat4::translation({ 0.0F, 0.12F * b + bodyLength, 0.0F }), 0.04F * b,
                       0.025F * b, nozzle, 12);
        drawn.injectorPart = addPart(std::move(injector), SceneMaterial::steel, direct ? layerCombustion : layerIntake);
    }
    (void)addPart(std::move(exhaust), SceneMaterial::exhaustPipe, layerExhaust);

    const auto add = [this](std::vector<DuctPiece> pieces) {
        for (auto& piece : pieces) {
            if (piece.mesh.empty()) continue;
            const auto intake = piece.kind != DuctKind::exhaustComponent && piece.kind != DuctKind::exhaustFeeder;
            const auto shell = piece.kind == DuctKind::exhaustComponent
                    && (piece.componentType == ExhaustComponentType::muffler
                        || piece.componentType == ExhaustComponentType::resonator)
                ? SceneMaterial::silencer
                : piece.kind == DuctKind::exhaustComponent && piece.componentType == ExhaustComponentType::catalyst
                ? SceneMaterial::catalyst : SceneMaterial::exhaustPipe;
            const auto material = !intake ? shell
                : piece.kind == DuctKind::intakeThrottle ? SceneMaterial::forged : SceneMaterial::intakeFlow;
            const auto part = addPart(std::move(piece.mesh), material, intake ? layerIntake : layerExhaust);
            parts_[part].stations = stationsAlong(parts_[part].mesh, piece.centreline);
            if (farParts_.size() < parts_.size()) farParts_.resize(parts_.size(), false);
            farParts_[part] = !piece.nearEngine;
            std::uint16_t detail = 0xFFFFU;
            if (!piece.detail.empty()) {
                detail = addPart(std::move(piece.detail), intake ? SceneMaterial::castDetail : SceneMaterial::exhaustDetail,
                                 intake ? layerIntake : layerExhaust);
                farParts_.resize(parts_.size(), !piece.nearEngine);
            }
            ducts_.push_back({ piece.kind, piece.pathId, piece.elementId, piece.componentType, part,
                               std::move(piece.centreline), piece.authoredLengthMm, std::move(piece.radii),
                               piece.opensToAtmosphere, piece.openEnd, piece.openAxis, piece.foldedMm,
                               std::move(piece.bores), detail });
            if (piece.kind == DuctKind::intakeRunner)
                for (std::size_t i = 0; i < cylinders_.size(); ++i)
                    if (config_.cylinders[i].id == piece.elementId) cylinders_[i].runnerPart = part;
        }
    };
    add(layoutIntake(config_, intakePorts_, bore, radialLike_, solids_, &supercharger_));
    buildSupercharger();
    // The exhaust is routed round the intake: its tubes, and its boxes
    // (plenum, throttle bodies, airbox) as solids.
    std::vector<RouteTube> intakeTubes;
    auto avoid = solids_;
    std::vector<EngineSolid> intakeBoxes;
    for (const auto& duct : ducts_) {
        if (duct.radii.size() == duct.centreline.size() && duct.centreline.size() >= 2U) {
            intakeTubes.push_back({ duct.centreline, duct.radii });
            continue;
        }
        const auto& mesh = parts_[duct.part].mesh;
        if (mesh.vertices.empty()) continue;
        auto low = mesh.vertices.front().position, high = low;
        for (const auto& vertex : mesh.vertices) {
            const auto p = vertex.position;
            low = { std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z) };
            high = { std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z) };
        }
        avoid.push_back(boxBetween(low, high));
        intakeBoxes.push_back(avoid.back());
    }
    add(layoutExhaust(config_, exhaustPorts_, bore, intakeTubes, avoid, &turbos_,
                      ExhaustFrame { rear_, engineSolids_, radialLike_ }));
    buildTurbo();
    buildChargePiping(intakeBoxes);

    // A plume at every outlet, lit only by an afterfire.
    const auto ductCount = ducts_.size();
    for (std::size_t d = 0; d < ductCount; ++d) {
        const auto& duct = ducts_[d];
        if (duct.kind != DuctKind::exhaustComponent || duct.componentType != ExhaustComponentType::outlet
            || duct.centreline.size() < 2U)
            continue;
        const auto tip = duct.centreline.back();
        const auto axis = normalise(tip - duct.centreline[duct.centreline.size() - 2U]);
        float radius = 0.0F;
        const auto& part = parts_[duct.part];
        for (std::size_t v = 0; v < part.mesh.vertices.size(); ++v)
            if (part.stations[v] > 0.98F) {
                const auto offset = part.mesh.vertices[v].position - tip;
                radius = std::max(radius, length(offset - axis * dot(offset, axis)));
            }
        radius = std::max(radius, 0.15F * bore);
        Mesh plume;
        appendCylinder(plume, Mat4::frameAlongY(tip, axis), 0.85F * radius, 1.7F * radius, 5.0F * radius, 20, false, false);
        appendSphere(plume, Mat4::translation(tip + axis * (1.2F * radius)), 0.95F * radius, 16, 10);
        outletFlameParts_.push_back(addPart(std::move(plume), SceneMaterial::flame, layerExhaust));
        outletFlameDucts_.push_back(d);
    }
    farParts_.resize(parts_.size(), false);
}

void EngineModel3D::buildTurbo() {
    // A unit the layout found no collector for is not drawn.
    std::erase_if(turbos_, [](const TurboPlacement& turbo) { return !turbo.placed; });
    turboParts_.clear();
    const auto& forced = config_.forcedInduction;
    // Without a blade count, a typical wheel: it is only drawn.
    const auto turbineBlades = forced.turbineBladeCount > 0U ? static_cast<int>(forced.turbineBladeCount) : 10;
    const auto compressorBlades = forced.compressorBladeCount > 0U ? static_cast<int>(forced.compressorBladeCount) : 7;
    for (const auto& turbo : turbos_) {
        Mesh turbineHousing, compressorHousing, turbineWheel, compressorWheel;
        appendTurboHousings(turbineHousing, compressorHousing, turbo);
        appendTurboWheel(turbineWheel, turbo.turbineWheelRadius, 0.8F * turbo.turbineWidth, turbineBlades, 1.0F);
        appendTurboWheel(compressorWheel, turbo.compressorWheelRadius, 0.7F * turbo.compressorWidth,
            compressorBlades, -1.0F);
        turboParts_.push_back({ addPart(std::move(turbineHousing), SceneMaterial::turboHousing, layerExhaust),
            addPart(std::move(compressorHousing), SceneMaterial::turboHousing, layerIntake),
            addPart(std::move(turbineWheel), SceneMaterial::forged, layerExhaust),
            addPart(std::move(compressorWheel), SceneMaterial::steel, layerIntake) });
        for (const auto& solid : turboSolids(turbo)) solids_.push_back(solid);
    }
}

void EngineModel3D::buildChargePiping(const std::vector<EngineSolid>& intakeBoxes) {
    chargePiping_ = {};
    chargeParts_ = { 0xFFFFU, 0xFFFFU };
    if (turbos_.empty()) return;
    std::vector<ChargeMouth> mouths;
    std::vector<RouteTube> tubes;
    float bore = 0.0F;
    for (const auto& cylinder : cylinders_) bore = std::max(bore, cylinder.bore);
    for (const auto& duct : ducts_) {
        const auto tube = duct.radii.size() == duct.centreline.size() && duct.centreline.size() >= 2U;
        if (tube) tubes.push_back({ duct.centreline, duct.radii });
        if (!duct.opensToAtmosphere || duct.kind == DuctKind::exhaustComponent) continue;
        // Several bare throttles have no one mouth to join.
        if (duct.kind == DuctKind::intakeThrottle && duct.bores.size() != 1U) continue;
        auto radius = 0.5F * static_cast<float>(config_.intake.throttleDiameterMm);
        if (tube) radius = duct.radii.front();
        else if (!duct.bores.empty()) radius = 0.62F * duct.bores.front().diameterMm;
        mouths.push_back({ duct.openEnd, duct.openAxis, std::max(5.0F, radius) });
    }
    auto solids = solids_;
    solids.insert(solids.end(), intakeBoxes.begin(), intakeBoxes.end());
    const auto cooled = config_.forcedInduction.intercoolerEffectiveness > 0.0;
    chargePiping_ = layoutChargePiping(turbos_, mouths, cooled, rear_, bore, solids, tubes);
    // No way through a cooler ahead of it (a motorcycle's intake can be on
    // the far side of its pipes): straight to the intake.
    if (cooled && chargePiping_.pipes.empty())
        chargePiping_ = layoutChargePiping(turbos_, mouths, false, rear_, bore, solids, tubes);
    if (chargePiping_.pipes.empty()) return;
    Mesh air, fittings;
    appendChargePiping(air, fittings, chargePiping_);
    farParts_.resize(parts_.size(), false);
    chargeParts_ = { addPart(std::move(air), SceneMaterial::intakeFlow, layerIntake),
                     addPart(std::move(fittings), SceneMaterial::forged, layerIntake) };
    // Out of the engine framing, as the exhaust's far end is.
    farParts_.resize(parts_.size(), true);
}

void EngineModel3D::buildSupercharger() {
    if (!supercharger_.placed) return;
    Mesh housing, impeller;
    appendSuperchargerHousing(housing, supercharger_);
    // Without a blade count, a typical impeller: it is only drawn.
    const auto blades = config_.forcedInduction.compressorBladeCount > 0U
        ? static_cast<int>(config_.forcedInduction.compressorBladeCount) : 12;
    appendTurboWheel(impeller, supercharger_.wheelRadius, 0.7F * supercharger_.width, blades, 1.0F);
    superchargerParts_[0] = addPart(std::move(housing), SceneMaterial::turboHousing, layerIntake);
    superchargerParts_[1] = addPart(std::move(impeller), SceneMaterial::steel, layerIntake);
    for (const auto& solid : superchargerSolids(supercharger_)) solids_.push_back(solid);
}

void EngineModel3D::buildGearbox(bool draw) {
    const auto& ratios = config_.transmission.gearRatios;
    if (ratios.size() < 2U || (throws_.empty() && rotors_.empty()) || flywheelRadius_ <= 0.0F) return;
    float b = 0.0F, zMin = 1.0e9F, zMax = -1.0e9F;
    for (const auto& c : cylinders_) {
        b = std::max(b, c.bore);
        zMin = std::min(zMin, c.z);
        zMax = std::max(zMax, c.z);
    }
    // A rotary's eccentric shaft is its crank: on the Z axis, turning with
    // the crank angle (poseRotary).
    const auto origin = throws_.empty() ? Vec3 {} : throws_.front().origin;
    const auto pairCount = ratios.size();
    // Shaft centre distance, gear face width and pair pitch, in bores: an
    // MT-07 box runs about 70 mm between its shafts for an 80 mm bore.
    const auto motorcycle = config_.vehicle.massKg < 500.0;
    const auto kind = gearboxKindOf(config_.transmission, motorcycle);
    const auto scooter = kind == GearboxKind::scooterVariator;
    const auto belt = scooter || kind == GearboxKind::beltVariator;
    // A variator's pulleys stand further apart: about 165 mm in a car, and
    // from the crank to the rear wheel on a scooter.
    const auto centre = (scooter ? 3.4F : belt ? 1.9F : 0.95F) * b;
    const auto stations = gearboxStations(kind, motorcycle, pairCount, b);
    const auto span = scooter ? 1.95F * b : belt ? 1.35F * b : stations.span;
    const auto turn = throws_.empty() ? 1.0F
        : std::remainder(throwRotation(throws_.front(), 10.0) - throwRotation(throws_.front(), 0.0), 2.0F * pi);
    const auto crankSense = turn >= 0.0F ? 1.0F : -1.0F;
    const auto beltRadius = (scooter ? 0.95F : 0.87F) * b;
    const auto beltReach = beltRadius + 0.1F * b;
    float zStart = 0.0F;
    if (scooter) {
        // The variator is on the crank's end, the belt case beside the engine
        // out to the wheel, away from the exhaust.
        auto back = cylinders_.front().exhaustSide * -1.0F;
        back = Vec3 { back.x, back.y, 0.0F };
        back = Vec3 { back.x >= 0.0F && length(back) > 1.0e-3F ? 1.0F : -1.0F, -0.35F, 0.0F };
        gearbox_.inputAxis = Vec3 { origin.x, origin.y, 0.0F };
        gearbox_.outputAxis = gearbox_.inputAxis + normalise(back) * centre;
        zStart = flywheelEndZ_ + 0.1F * b;
        inputSense_ = crankSense;
    } else if (motorcycle) {
        // Stacked behind the crank, away from the exhaust, driven by a
        // primary gear: the input shaft turns against the crank.
        auto back = cylinders_.front().exhaustSide * -1.0F;
        back = Vec3 { back.x, back.y, 0.0F };
        back = length(back) > 1.0e-3F ? normalise(back) : Vec3 { -1.0F, 0.0F, 0.0F };
        // Behind a V's front bank stands its rear bank: the box turns about
        // the crank, the least it can, until its case clears every barrel
        // (a V-twin's or a V4's sits under the rear cylinders).
        float smallestRatio = 1.0e9F, largestRatio = 0.0F, stroke = 0.0F;
        for (const auto ratio : ratios) {
            smallestRatio = std::min(smallestRatio, static_cast<float>(std::max(0.05, ratio)));
            largestRatio = std::max(largestRatio, static_cast<float>(std::max(0.05, ratio)));
        }
        for (const auto& cylinder : config_.cylinders) stroke = std::max(stroke, static_cast<float>(cylinder.strokeMm));
        const auto reachMargin = 0.12F * b / pi + 0.12F * b;
        const auto inputReachEstimate = belt ? beltReach : centre / (1.0F + smallestRatio) + reachMargin;
        const auto outputReachEstimate = belt ? beltReach
            : centre * largestRatio / (1.0F + largestRatio) + reachMargin;
        // A two-stroke's carburettor stands behind its crankcase or barrel,
        // over the gearbox on every bike built: its way out is kept clear as
        // a barrel is (owner 2026-11-18, an RD350's carburettors were in
        // its case). The same directions as buildDucts gives the ports.
        struct Reach final {
            Vec3 start;
            Vec3 end;
            float radius {};
        };
        std::vector<Reach> ways;
        auto throttle = static_cast<float>(config_.intake.throttleDiameterMm);
        for (const auto& path : config_.intakePaths)
            throttle = std::max(throttle, static_cast<float>(path.geometry.throttleDiameterMm));
        if (throttle < 5.0F) throttle = 0.5F * b;
        if (config_.cycle == EngineCycle::twoStroke && !radialLike_) {
            std::vector<Vec3> bankAxes;
            for (const auto& c : cylinders_) {
                const auto axis = normalise(Vec3 { c.axis.x, c.axis.y, 0.0F });
                if (std::none_of(bankAxes.begin(), bankAxes.end(), [&](Vec3 seen) { return dot(seen, axis) > 0.999F; }))
                    bankAxes.push_back(axis);
            }
            std::optional<Vec3> valley;
            if (bankAxes.size() == 2U && dot(bankAxes[0], bankAxes[1]) > -0.95F)
                valley = normalise(bankAxes[0] + bankAxes[1]);
            for (const auto& c : cylinders_) {
                Vec3 port, out;
                if (config_.twoStroke.intake == TwoStrokeIntake::cylinderPort) {
                    out = valley ? normalise(*valley - c.exhaustSide * 0.5F) : -c.exhaustSide;
                    port = c.intakeWindowCentre - c.exhaustSide * (c.barrelRadius - 0.5F * c.bore + 0.04F * c.bore);
                } else {
                    out = valley ? *valley : normalise(-c.exhaustSide + c.axis * 0.5F);
                    port = c.crankCentre + out * crankcaseRadius_;
                }
                port = Vec3 { port.x, port.y, 0.0F };
                out = normalise(Vec3 { out.x, out.y, 0.0F });
                // The reed block and manifold (about 45 mm), the carburettor,
                // its boot; as wide as its slide tower and float bowl.
                ways.push_back({ port, port + out * (45.0F + 1.6F * throttle), 1.2F * throttle });
            }
        }
        // Every exhaust port's way out too, as buildDucts draws it, for a
        // header's diameter and bend: a V4 two-stroke's rear headers left
        // their ports into the case.
        for (const auto& c : cylinders_) {
            const auto twoStroke = config_.cycle == EngineCycle::twoStroke && !radialLike_;
            const auto rotary = config_.cycle == EngineCycle::rotary;
            const auto out = rotary ? c.rotaryExhaust.out
                                    : normalise(c.exhaustSide - c.axis * (twoStroke ? 0.2F : 0.25F));
            const auto port = rotary ? c.rotaryExhaust.mouth : twoStroke
                ? c.exhaustWindowCentre + c.exhaustSide * (c.barrelRadius - 0.5F * c.bore + 0.06F * c.bore) + out * (0.35F * c.bore)
                : c.deckCentre + c.axis * (0.3F * c.bore) + c.exhaustSide * (0.70F * c.bore) + out * (0.6F * c.bore);
            const Vec3 flat { out.x, out.y, 0.0F };
            if (length(flat) < 0.3F) continue;
            const Vec3 start { port.x, port.y, 0.0F };
            ways.push_back({ start, start + normalise(flat) * (0.6F * c.bore), 0.3F * c.bore });
        }
        const auto axesFor = [&](Vec3 direction) {
            const auto input = Vec3 { origin.x, origin.y, 0.0F } + direction * (flywheelRadius_ + 0.45F * b)
                - yAxis * (0.1F * b);
            return std::pair { input, input + normalise(direction * 0.55F - yAxis * 0.85F) * centre };
        };
        // Least distance in the crank's plane from the case to a barrel
        // (from above the crank's sweep to the deck), less the barrel's radius.
        const auto clearance = [&](Vec3 direction) {
            const auto [input, output] = axesFor(direction);
            const auto along = normalise(output - input);
            const auto across = Vec3 { -along.y, along.x, 0.0F };
            const auto low = -inputReachEstimate, high = centre + outputReachEstimate;
            const auto middle = input + along * (0.5F * (low + high));
            const auto halfAlong = 0.5F * (high - low);
            const auto halfAcross = std::max(inputReachEstimate, outputReachEstimate);
            auto least = 1.0e9F;
            for (const auto& c : cylinders_) {
                const auto axis = normalise(Vec3 { c.axis.x, c.axis.y, 0.0F });
                const auto start = Vec3 { origin.x, origin.y, 0.0F } + axis * (0.5F * stroke + 0.25F * c.bore);
                const auto end = Vec3 { c.deckCentre.x, c.deckCentre.y, 0.0F };
                for (int k = 0; k <= 16; ++k) {
                    const auto point = start + (end - start) * (static_cast<float>(k) / 16.0F) - middle;
                    const auto u = std::max(0.0F, std::abs(dot(point, along)) - halfAlong);
                    const auto v = std::max(0.0F, std::abs(dot(point, across)) - halfAcross);
                    least = std::min(least, std::sqrt(u * u + v * v) - 0.6F * c.bore);
                }
            }
            for (const auto& way : ways)
                for (int k = 0; k <= 16; ++k) {
                    const auto spot = way.start + (way.end - way.start) * (static_cast<float>(k) / 16.0F);
                    const auto point = spot - middle;
                    const auto u = std::max(0.0F, std::abs(dot(point, along)) - halfAlong);
                    const auto v = std::max(0.0F, std::abs(dot(point, across)) - halfAcross);
                    least = std::min(least, std::sqrt(u * u + v * v) - way.radius);
                    // The clutch drum round the input shaft, at the case's end.
                    least = std::min(least, length(spot - input) - 0.7F * b - way.radius);
                }
            return least;
        };
        const auto turned = [](Vec3 direction, float radians) {
            const auto cosine = std::cos(radians), sine = std::sin(radians);
            return Vec3 { cosine * direction.x - sine * direction.y, sine * direction.x + cosine * direction.y, 0.0F };
        };
        auto chosen = back;
        if (clearance(back) < 0.0F) {
            auto best = clearance(back);
            bool clear = false;
            for (int step = 1; step <= 36 && !clear; ++step) {
                const auto angle = static_cast<float>(step) * (5.0F * pi / 180.0F);
                // Either way round, downwards first at the same angle.
                auto first = turned(back, angle), second = turned(back, -angle);
                if (second.y < first.y) std::swap(first, second);
                for (const auto candidate : { first, second }) {
                    const auto room = clearance(candidate);
                    if (room >= 0.0F) {
                        chosen = candidate;
                        clear = true;
                        break;
                    }
                    if (room > best) {
                        best = room;
                        chosen = candidate;
                    }
                }
            }
        }
        std::tie(gearbox_.inputAxis, gearbox_.outputAxis) = axesFor(chosen);
        zStart = 0.5F * (zMin + zMax) - 0.5F * span;
        inputSense_ = -crankSense;
    } else {
        // In line behind the flywheel and clutch, the layshaft below.
        gearbox_.inputAxis = Vec3 { origin.x, origin.y, 0.0F };
        // A variator's second pulley stands beside the first, away from the
        // exhaust: below it, it would hang under the car.
        const auto away = cylinders_.front().exhaustSide.x > 0.0F ? -1.0F : 1.0F;
        gearbox_.outputAxis = gearbox_.inputAxis
            + (belt ? normalise(Vec3 { 0.8F * away, -0.6F, 0.0F }) : -yAxis) * centre;
        zStart = flywheelEndZ_ + 0.35F * b;
        inputSense_ = crankSense;
    }
    const auto toOutput = normalise(gearbox_.outputAxis - gearbox_.inputAxis);
    float inputReach = beltRadius, outputReach = beltRadius;
    if (!belt) inputReach = outputReach = 0.0F;
    const auto targetToothModule = 0.12F * b / pi;
    std::vector<int> inputTeethOf, outputTeethOf;
    for (std::size_t k = 0; k < pairCount && !belt; ++k) {
        // The configuration accepts ratios down to 0.05: a deep overdrive's
        // output gear keeps nine teeth and its input gear takes as many as the
        // ratio asks, finer, rather than drawing another ratio (audit RENDER-02).
        const auto ratio = static_cast<float>(std::max(0.05, ratios[k]));
        const auto inputTarget = centre / (1.0F + ratio);
        auto inputTeeth = std::max(9, static_cast<int>(std::lround(2.0F * inputTarget / targetToothModule)));
        if (static_cast<float>(inputTeeth) * ratio < 9.0F)
            inputTeeth = static_cast<int>(std::lround(9.0F / ratio));
        const auto outputTeeth = std::max(9, static_cast<int>(std::lround(static_cast<float>(inputTeeth) * ratio)));
        const auto toothModule = 2.0F * centre / static_cast<float>(inputTeeth + outputTeeth);
        inputReach = std::max(inputReach, 0.5F * toothModule * static_cast<float>(inputTeeth) + toothModule);
        outputReach = std::max(outputReach, 0.5F * toothModule * static_cast<float>(outputTeeth) + toothModule);
        inputTeethOf.push_back(inputTeeth);
        outputTeethOf.push_back(outputTeeth);
    }

    // The case: a box round both gear stacks, or both pulleys.
    const auto side = cross(zAxis, toOutput);
    const auto margin = (belt ? 0.1F : 0.12F) * b;
    const auto widest = std::max(inputReach, outputReach) + margin;
    const auto low = -(inputReach + margin), high = centre + outputReach + margin;
    if (!draw) {
        // Placed before the ducts, so that they are laid out round it (owner
        // 2026-11-18: an X12's collector sat inside the box): the case, and
        // what turns between it and the crank (a car's clutch in its bell
        // housing, a motorcycle's clutch pack on the input shaft).
        const auto middle = gearbox_.inputAxis + toOutput * (0.5F * (low + high)) + zAxis * (zStart + 0.5F * span);
        if (belt) {
            // A belt's case is round at both ends: a box's corners would push
            // away pipes that pass beside it.
            solids_.push_back(boxSolid(toOutput, side, zAxis, middle, { centre, 2.0F * widest, span }));
            for (const auto axis : { gearbox_.inputAxis, gearbox_.outputAxis })
                solids_.push_back(cylinderSolid(axis + zAxis * zStart, zAxis, widest, span));
        } else {
            solids_.push_back(boxSolid(toOutput, side, zAxis, middle, { high - low, 2.0F * widest, span }));
        }
        if (scooter) return;
        if (motorcycle)
            solids_.push_back(cylinderSolid(gearbox_.inputAxis + zAxis * (zStart + span + 0.1F * b), zAxis, 0.7F * b,
                                            0.3F * b));
        else
            solids_.push_back(cylinderSolid(gearbox_.inputAxis + zAxis * flywheelEndZ_, zAxis, flywheelRadius_,
                                            zStart - flywheelEndZ_));
        return;
    }
    gearbox_.kind = kind;
    gearbox_.inputTeeth = std::move(inputTeethOf);
    gearbox_.outputTeeth = std::move(outputTeethOf);
    if (!belt) {
        gearbox_.collarOf = stations.collarOf;
        gearbox_.slide = stations.slide;
        for (const auto z : stations.gearZ) gearbox_.pairZ.push_back(zStart + z);
        for (const auto z : stations.collarZ) gearbox_.collarRestZ.push_back(zStart + z);
    }
    auto& frame = gearboxFrame_;
    frame = {};
    frame.bore = b;
    frame.centre = centre;
    frame.zStart = zStart;
    frame.zEnd = zStart + span;
    frame.inputReach = inputReach;
    frame.outputReach = outputReach;
    frame.low = low;
    frame.high = high;
    frame.widest = widest;
    frame.toOutput = toOutput;
    frame.side = side;
    frame.motorcycle = motorcycle;
    frame.beltRadius = beltRadius;
    drawGearboxCase();
    if (belt) drawVariator();
    else drawGearedBox();
    // Out of the engine framing: the camera views keep framing the engine.
    farParts_.resize(parts_.size(), true);
    gearbox_.placed = true;
}

double EngineModel3D::superchargerImpellerDegrees(double crankAngleDegrees) const noexcept {
    return std::fmod(crankAngleDegrees * config_.forcedInduction.superchargerDriveRatio, 360.0);
}

float EngineModel3D::throwRotation(const Throw& item, double crankAngleDegrees) const noexcept {
    const auto k = evaluateCylinderKinematics(config_, reference_, item.referenceCylinder, crankAngleDegrees, 0.0);
    const auto pin = world(k.crankPinXMm, k.crankPinYMm, 0.0F) - item.origin;
    // Throw meshes are built with their pin on +Y.
    return std::atan2(pin.y, pin.x) - pi * 0.5F;
}

EngineModel3D::CylinderProbe EngineModel3D::probe(std::size_t index, double crankAngleDegrees) const noexcept {
    if (index >= cylinders_.size()) return {};
    const auto& cylinder = cylinders_[index];
    const auto k = evaluateCylinderKinematics(config_, reference_, index, crankAngleDegrees, 0.0);
    const auto wrist = world(k.wristPinXMm, k.wristPinYMm, cylinder.z);
    return { wrist, world(k.crankPinXMm, k.crankPinYMm, cylinder.z), wrist + cylinder.axis * cylinder.compressionHeight,
             cylinder.deckCentre, cylinder.axis, static_cast<float>(config_.cylinders[index].connectingRodMm) };
}

void EngineModel3D::pose(const ScenePoseInput& input, std::vector<SceneInstance>& out) const {
    out.clear();
    for (std::size_t part = 0; part < parts_.size(); ++part)
        out.push_back({ static_cast<std::uint16_t>(part), Mat4::identity(), 1.0F });
    const auto angle = input.crankAngleDegrees;

    std::size_t throwIndex = 0;
    std::array<Mat4, 64> throwTransforms {};
    for (const auto& item : throws_) {
        const auto transform = Mat4::translation(item.origin) * Mat4::rotationZ(throwRotation(item, angle));
        if (throwIndex < throwTransforms.size()) throwTransforms[throwIndex] = transform;
        out[item.part].transform = transform;
        ++throwIndex;
    }
    for (std::size_t k = 0; k < rotatingParts_.size(); ++k)
        if (rotatingThrow_[k] < throwTransforms.size()) out[rotatingParts_[k]].transform = throwTransforms[rotatingThrow_[k]];

    if (config_.cycle == EngineCycle::rotary) poseRotary(input, out);
    for (std::size_t i = 0; i < cylinders_.size() && config_.cycle != EngineCycle::rotary; ++i) {
        const auto& cylinder = cylinders_[i];
        const auto k = evaluateCylinderKinematics(config_, reference_, i, angle, 0.0);
        const auto wrist = world(k.wristPinXMm, k.wristPinYMm, cylinder.z);
        const auto bigEnd = world(k.crankPinXMm, k.crankPinYMm, cylinder.z);
        out[cylinder.pistonPart].transform = cylinderFrame(wrist, cylinder.axis);
        const auto rodAxis = normalise(wrist - bigEnd);
        const auto rodX = normalise(cross(rodAxis, zAxis));
        out[cylinder.rodPart].transform = Mat4::basis(rodX, rodAxis, cross(rodX, rodAxis), bigEnd);

        const auto phase = cyclePhaseDegrees(i, angle);
        const auto& cams = *cylinder.cams;
        const auto high = i < 32U && ((input.vtecHighCylinderMask >> i) & 1U) != 0U;
        // A two-stroke's ports are in the cylinder wall: its valves stay shut.
        const auto valves = config_.cycle != EngineCycle::twoStroke;
        // The variable cam timing advances the lobes and scales their lift,
        // as the simulator's valve train does (ValveTrainModel).
        const auto liftScale = std::max(0.0, static_cast<double>(input.valveLiftMultiplier[i]));
        const auto intakeLift = !valves ? 0.0 : liftScale * profiledValveLiftMm(phase,
            360.0 + cams.intakeCenterlineDegrees - input.intakeCamAdvanceDegrees[i],
            high ? cams.highIntakeDurationDegrees : cams.intakeDurationDegrees,
            high ? cams.highIntakeLiftMm : cams.intakeLiftMm,
            high && !cams.highIntakeLiftProfile.empty() ? cams.highIntakeLiftProfile : cams.intakeLiftProfile);
        const auto camExhaustLift = !valves ? 0.0 : liftScale * profiledValveLiftMm(phase,
            360.0 - cams.exhaustCenterlineDegrees - input.exhaustCamAdvanceDegrees[i],
            high ? cams.highExhaustDurationDegrees : cams.exhaustDurationDegrees,
            high ? cams.highExhaustLiftMm : cams.exhaustLiftMm,
            high && !cams.highExhaustLiftProfile.empty() ? cams.highExhaustLiftProfile : cams.exhaustLiftProfile);
        // The engine brake cracks the valve open around firing TDC, as the
        // simulator does (EngineSimulator): the drawn valve is the one it
        // opens, so its full lift.
        const auto braking = valves && i < input.engineBrakeCylinders && config_.engineBrake.fitted;
        const auto exhaustLift = braking
            ? std::max(camExhaustLift, engineBrakeLiftMm(config_.engineBrake, phase, 1U)) : camExhaustLift;
        out[cylinder.intakeValvePart].transform = Mat4::translation(cylinder.intakeValveAxis * -static_cast<float>(intakeLift));
        out[cylinder.exhaustValvePart].transform = Mat4::translation(cylinder.exhaustValveAxis * -static_cast<float>(exhaustLift));
        // A radial's rockers tip about their pivots, the pushrods rise with them.
        for (const auto& rocker : rockers_) {
            if (rocker.cylinder != i) continue;
            const auto lift = static_cast<float>(rocker.exhaust ? exhaustLift : intakeLift);
            out[rocker.rocker].transform = rotationAbout(rocker.axis, lift / rocker.arm, rocker.pivot);
            out[rocker.pushrod].transform = Mat4::translation(
                out[rocker.rocker].transform.transformPoint(rocker.pushrodTop) - rocker.pushrodTop);
        }

        const auto burn = burnEnvelope(phase, cycleDegreesOf(config_.cycle),
                                       -input.ignitionAdvanceDegrees + config_.cylinders[i].ignitionOffsetDegrees)
            * std::clamp(input.combustion[i], 0.0F, 1.0F);
        const auto scale = 0.6F + 0.5F * burn;
        const auto x = normalise(cross(cylinder.axis, zAxis));
        out[cylinder.flamePart].transform = Mat4::basis(x * scale, cylinder.axis * (scale * 0.45F), zAxis * scale,
                                                         cylinder.chamberCentre);
        out[cylinder.flamePart].intensity = burn;
        const auto maximumLift = std::max(0.1, high ? cams.highIntakeLiftMm : cams.intakeLiftMm);
        auto opening = std::clamp(intakeLift / maximumLift, 0.0, 1.0);
        if (!valves) {
            // A two-stroke's transfer duct glows as far as its window is open.
            const auto& config = config_.cylinders[i];
            const auto open = config_.twoStroke.transferPortOpenDegrees;
            const auto fromTop = std::fmod(std::fmod(angle - reference_.topDeadCentreAngleDegrees[i], 360.0) + 360.0, 360.0);
            opening = std::clamp(portOpenAreaMm2(config, open, 1.0, 1.0, fromTop)
                / std::max(1.0e-6, portOpenAreaMm2(config, open, 1.0, 1.0, 180.0)), 0.0, 1.0);
        }
        if (cylinder.runnerPart < out.size()) out[cylinder.runnerPart].intensity = static_cast<float>(opening);
        if (cylinder.powerValvePart < out.size())
            out[cylinder.powerValvePart].transform = Mat4::translation(cylinder.powerValveDrop
                * -static_cast<float>(1.0 - std::clamp(input.powerValveOpening, 0.0, 1.0)));
    }
    // Each outlet burns the gas that leaves by it (GasFieldView).
    for (std::size_t flame = 0; flame < outletFlameParts_.size(); ++flame) {
        const auto own = flame < input.outletAfterfire.size() ? input.outletAfterfire[flame] : -1.0F;
        out[outletFlameParts_[flame]].intensity = std::clamp(own < 0.0F ? input.afterfire : own, 0.0F, 1.0F);
    }
    poseCycleParts(input, out);
    poseControls(input, out);
    for (std::size_t index = 0; index < turbos_.size(); ++index) {
        // Both wheels turn with the shaft, about its axis; each unit a little
        // out of phase with the next, so a pair does not look geared together.
        const auto& turbo = turbos_[index];
        const auto shaft = static_cast<float>(std::fmod(input.turboShaftDegrees + 47.0 * static_cast<double>(turbo.unit),
            360.0) * (pi / 180.0F));
        const auto axis = turbo.axis;
        const auto x = turbo.radial * std::cos(shaft) + cross(axis, turbo.radial) * std::sin(shaft);
        const auto z = cross(x, axis);
        out[turboParts_[index][2]].transform = Mat4::basis(x, axis, z, turbo.turbineCentre);
        out[turboParts_[index][3]].transform = Mat4::basis(x, axis, z, turbo.compressorCentre);
    }
    if (supercharger_.placed) {
        // Geared to the crank.
        const auto impeller = static_cast<float>(superchargerImpellerDegrees(input.crankAngleDegrees) * (pi / 180.0F));
        const auto axis = supercharger_.axis;
        const auto x = supercharger_.radial * std::cos(impeller) + cross(axis, supercharger_.radial) * std::sin(impeller);
        out[superchargerParts_[1]].transform = Mat4::basis(x, axis, cross(x, axis), supercharger_.centre);
    }
    if (gearbox_.placed) poseGearbox(input, out);
    // Plenum, airbox and inlet duct glow with the mean draw of their runners.
    for (const auto& duct : ducts_) {
        if (duct.kind != DuctKind::intakePlenum && duct.kind != DuctKind::intakeAirbox
            && duct.kind != DuctKind::intakeInletDuct)
            continue;
        float draw = 0.0F;
        int runners = 0;
        // A two-stroke's airbox is every crankcase's.
        const auto shared = duct.kind == DuctKind::intakeAirbox && config_.cycle == EngineCycle::twoStroke;
        for (const auto& other : ducts_)
            if (other.kind == DuctKind::intakeRunner && (shared || other.pathId == duct.pathId)) {
                draw += out[other.part].intensity;
                ++runners;
            }
        const auto share = duct.kind == DuctKind::intakePlenum ? 0.5F : 0.3F;
        out[duct.part].intensity = runners > 0 ? share * draw / static_cast<float>(runners) : 0.0F;
    }
}

PartIdentity EngineModel3D::identify(std::uint16_t part) const noexcept {
    for (std::size_t r = 0; r < rotors_.size(); ++r)
        if (part == rotors_[r].part) return { PartRole::piston, static_cast<int>(3U * r), -1 };
    for (const auto& cam : camshafts_)
        if (part == cam.part) return { PartRole::camshaft, static_cast<int>(cam.cylinder), -1, -1, cam.exhaust };
    for (const auto& track : camTracks_)
        if (part == track.part) return { PartRole::camshaft, -1, -1, -1, track.exhaust };
    for (const auto& rocker : rockers_)
        if (part == rocker.rocker || part == rocker.pushrod)
            return { PartRole::camshaft, static_cast<int>(rocker.cylinder), -1, -1, rocker.exhaust };
    if (std::find(camDriveParts_.begin(), camDriveParts_.end(), part) != camDriveParts_.end())
        return { PartRole::camshaft, -1, -1 };
    if ((part == sparkPlugPart_ || part == sparkInsulatorPart_) && part != 0xFFFFU)
        return { PartRole::sparkPlug, -1, -1 };
    if (part == nitrousPart_ && part != 0xFFFFU) return { PartRole::nitrous, -1, -1 };
    for (const auto& link : links_)
        if (part == link.part) part = controlParts_[link.control].part;
    for (const auto& control : controlParts_) {
        if (part != control.part && part != control.body) continue;
        switch (control.kind) {
        case ControlPart::Kind::throttlePlate:
        case ControlPart::Kind::throttleSlide: return { PartRole::throttlePlate, -1, control.duct };
        case ControlPart::Kind::exhaustValve: return { PartRole::duct, -1, control.duct };
        case ControlPart::Kind::wastegate:
        case ControlPart::Kind::blowOff: return { PartRole::turbo, -1, -1, control.turbo };
        case ControlPart::Kind::nitrousSpray: return { PartRole::nitrous, -1, -1 };
        }
    }
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto& c = cylinders_[i];
        const auto cylinder = static_cast<int>(i);
        if (part == c.pistonPart) return { PartRole::piston, cylinder, -1 };
        if (part == c.rodPart) return { PartRole::rod, cylinder, -1 };
        if (part == c.intakeValvePart) return { PartRole::intakeValve, cylinder, -1 };
        if (part == c.exhaustValvePart) return { PartRole::exhaustValve, cylinder, -1 };
        if (part == c.flamePart) return { PartRole::combustion, cylinder, -1 };
        if (part == c.linerPart) return { PartRole::liner, cylinder, -1 };
        if (part == c.injectorPart) return { PartRole::injector, cylinder, -1 };
        if (part == c.powerValvePart) return { PartRole::powerValve, cylinder, -1 };
        if (part == c.sprayPart) return { PartRole::injector, cylinder, -1 };
        if (part == c.sparkPart) return { PartRole::sparkPlug, cylinder, -1 };
        if (part == c.vtecPinPart) return { PartRole::camshaft, cylinder, -1 };
    }
    for (std::size_t d = 0; d < ducts_.size(); ++d)
        if (ducts_[d].part == part || (ducts_[d].detailPart == part && part != 0xFFFFU)) {
            int cylinder = -1;
            if (ducts_[d].kind == DuctKind::intakeRunner)
                for (std::size_t i = 0; i < config_.cylinders.size(); ++i)
                    if (config_.cylinders[i].id == ducts_[d].elementId) cylinder = static_cast<int>(i);
            return { PartRole::duct, cylinder, static_cast<int>(d) };
        }
    if (std::find(outletFlameParts_.begin(), outletFlameParts_.end(), part) != outletFlameParts_.end())
        return { PartRole::afterfire, -1, -1 };
    for (std::size_t index = 0; index < turboParts_.size(); ++index)
        if (std::find(turboParts_[index].begin(), turboParts_[index].end(), part) != turboParts_[index].end())
            return { PartRole::turbo, -1, -1, static_cast<int>(index) };
    if (part != 0xFFFFU && (part == chargeParts_[0] || part == chargeParts_[1])) return { PartRole::turbo, -1, -1, 0 };
    if (std::find(superchargerParts_.begin(), superchargerParts_.end(), part) != superchargerParts_.end())
        return { PartRole::supercharger, -1, -1 };
    if (std::find(gearboxParts_.begin(), gearboxParts_.end(), part) != gearboxParts_.end())
        return { PartRole::gearbox, -1, -1 };
    if (part >= parts_.size()) return {};
    if (std::find(headParts_.begin(), headParts_.end(), part) != headParts_.end()) return { PartRole::head, -1, -1 };
    switch (parts_[part].material) {
    case SceneMaterial::headShell: return { PartRole::head, -1, -1 };
    case SceneMaterial::exhaustPipe: return { PartRole::exhaustPorts, -1, -1 };
    case SceneMaterial::intakeFlow: return { PartRole::intakePorts, -1, -1 };
    case SceneMaterial::steel:
    case SceneMaterial::forged: return { PartRole::crankshaft, -1, -1 };
    default: return { PartRole::block, -1, -1 };
    }
}

std::optional<PartHit> pickPart(const EngineModel3D& model, const std::vector<SceneInstance>& instances, Vec3 origin,
                                Vec3 direction, const std::function<bool(std::uint16_t)>& pickable) {
    std::optional<PartHit> best;
    // Each see-through duct's near and far wall along the ray, and the
    // nearest solid hit.
    struct Span final {
        float near { std::numeric_limits<float>::max() };
        float far { -1.0F };
    };
    std::vector<std::pair<std::uint16_t, Span>> ducts;
    std::optional<PartHit> solid;
    for (const auto& instance : instances) {
        if (instance.part >= model.parts().size() || !pickable(instance.part)) continue;
        const auto seeThrough = model.parts()[instance.part].material == SceneMaterial::intakeFlow;
        Span span;
        const auto& mesh = model.parts()[instance.part].mesh;
        for (std::size_t i = 0; i + 2U < mesh.indices.size(); i += 3U) {
            // Moller-Trumbore, both faces.
            const auto a = instance.transform.transformPoint(mesh.vertices[mesh.indices[i]].position);
            const auto e1 = instance.transform.transformPoint(mesh.vertices[mesh.indices[i + 1U]].position) - a;
            const auto e2 = instance.transform.transformPoint(mesh.vertices[mesh.indices[i + 2U]].position) - a;
            const auto p = cross(direction, e2);
            const auto determinant = dot(e1, p);
            if (std::abs(determinant) < 1.0e-9F) continue;
            const auto inverse = 1.0F / determinant;
            const auto t = origin - a;
            const auto u = dot(t, p) * inverse;
            if (u < 0.0F || u > 1.0F) continue;
            const auto q = cross(t, e1);
            const auto v = dot(direction, q) * inverse;
            if (v < 0.0F || u + v > 1.0F) continue;
            const auto distance = dot(e2, q) * inverse;
            if (!(distance > 0.0F)) continue;
            if (!best || distance < best->distance) best = PartHit { instance.part, distance };
            if (seeThrough) {
                span.near = std::min(span.near, distance);
                span.far = std::max(span.far, distance);
            } else if (!solid || distance < solid->distance) {
                solid = PartHit { instance.part, distance };
            }
        }
        if (seeThrough && span.far >= 0.0F) ducts.emplace_back(instance.part, span);
    }
    // The nearest hit is a see-through duct's wall with a solid part inside
    // it, before its far wall: the part is what was aimed at.
    if (best && solid && best->part != solid->part)
        for (const auto& [part, span] : ducts)
            if (part == best->part && solid->distance > span.near && solid->distance < span.far) return solid;
    return best;
}

float EngineModel3D::camshaftRadians(double crankAngleDegrees, double advanceDegrees) const noexcept {
    // The cam turns once every two crank turns: wrapped over 720 degrees of
    // crank, its angle wraps over 360.
    const auto crank = std::fmod(crankAngleDegrees + advanceDegrees, 720.0);
    return crankSense_ * static_cast<float>(0.5 * crank * (std::numbers::pi / 180.0));
}

float EngineModel3D::throttlePlateRadians(double throttle) noexcept {
    // Set 7 degrees off square at rest, as production bodies are.
    constexpr auto rest = 7.0F * pi / 180.0F;
    return rest + static_cast<float>(std::clamp(throttle, 0.0, 1.0)) * (0.5F * pi - rest);
}

void EngineModel3D::buildRadialValvetrain() {
    // A four-stroke radial's valves: a cam ring at the front of the
    // crankcase, turning against the crank at 1 / (n - 1) of its speed with
    // (n - 1) / 2 lobes on each track, tappets on it, a pushrod in its tube
    // out to each head, a rocker in its box over each valve.
    if (config_.cycle != EngineCycle::fourStroke || !radialLike_ || cylinders_.empty() || throws_.empty()) return;
    const auto origin = throws_.front().origin;
    float bore = 0.0F, zFront = 1.0e9F, deckDistance = 1.0e9F;
    for (const auto& c : cylinders_) {
        bore = std::max(bore, c.bore);
        zFront = std::min(zFront, c.z);
        deckDistance = std::min(deckDistance, length(Vec3 { c.deckCentre.x - origin.x, c.deckCentre.y - origin.y, 0.0F }));
    }
    // The crankcase's radius, from its drum (buildStructure).
    float caseRadius = 0.5F * deckDistance;
    for (std::size_t k = 0; k < engineSolids_ && k < solids_.size(); ++k)
        if (solids_[k].shape == EngineSolid::Shape::cylinder && std::abs(solids_[k].axes[1].z) > 0.99F)
            caseRadius = std::max(caseRadius, solids_[k].half.x);
    const auto n = cylinders_.size();
    const auto lobes = std::max(1.0F, std::floor(0.5F * static_cast<float>(n - (n % 2U == 1U ? 1U : 0U))));
    const auto base = std::min(0.3F * deckDistance, caseRadius - 0.25F * bore);
    const auto rise = 0.06F * bore;
    const auto follower = base + rise + 0.03F * bore;
    const Vec3 front { 0.0F, 0.0F, rear_.z > 0.0F || std::abs(rear_.z) < 0.5F ? -1.0F : 1.0F };
    const auto faceZ = front.z < 0.0F ? zFront - 0.75F * bore : zFront + 0.75F * bore;
    const auto& first = cylinders_.front();
    const auto firstAngle = std::atan2(first.axis.y, first.axis.x);

    for (const auto exhaust : { false, true }) {
        const auto trackZ = faceZ - front.z * ((exhaust ? 0.38F : 0.24F) * bore);
        const auto& cams = *first.cams;
        const auto peak = exhaust ? 360.0 - cams.exhaustCenterlineDegrees : 360.0 + cams.intakeCenterlineDegrees;
        Mesh ring;
        appendShaft(ring, origin, trackZ - 0.05F * bore, 0.1F * bore, base, 48);
        appendShaft(ring, origin, trackZ - 0.08F * bore, 0.16F * bore, 0.3F * base, 24);
        for (int k = 0; k < static_cast<int>(lobes); ++k) {
            const auto at = firstAngle + 2.0F * pi * static_cast<float>(k) / lobes;
            std::vector<Vec2> outline;
            for (int j = -6; j <= 6; ++j) {
                const auto a = at + 0.42F * static_cast<float>(j) / 6.0F;
                outline.push_back({ origin.x + base * std::cos(a), origin.y + base * std::sin(a) });
            }
            for (int j = -4; j <= 4; ++j) {
                const auto a = at + 0.12F * static_cast<float>(j) / 4.0F;
                outline.push_back({ origin.x + (base + rise) * std::cos(a), origin.y + (base + rise) * std::sin(a) });
            }
            appendConvexExtrusion(ring, Mat4::translation({ 0.0F, 0.0F, trackZ }), outline, 0.1F * bore);
        }
        camTracks_.push_back({ addPart(std::move(ring), exhaust ? SceneMaterial::exhaustValve : SceneMaterial::steel,
                                       layerValves),
                               exhaust, lobes, first.crankOffsetDegrees + peak });
    }

    Mesh tubes, boxes;
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto& c = cylinders_[i];
        const auto b = c.bore;
        const auto a = c.axis;
        const auto lateral = normalise(cross(a, zAxis));
        for (const auto exhaust : { false, true }) {
            const auto sign = exhaust ? 1.0F : -1.0F;
            const auto valveAxis = exhaust ? c.exhaustValveAxis : c.intakeValveAxis;
            // The valves' tip (their middle when there are two) and the
            // pushrod's top in front of the head and to one side, clear of
            // the intake port that leaves it there; the rocker between them.
            const auto tip = c.deckCentre + c.exhaustSide * (sign * 0.22F * b) + a * 0.6F + valveAxis * (0.78F * b);
            const auto height = dot(tip - c.deckCentre, a);
            const auto top = c.deckCentre + a * (height + 0.1F * b) + front * (0.78F * b) + lateral * (sign * 0.45F * b);
            const auto pivot = (tip + top) * 0.5F + a * (0.12F * b);
            const auto arm = tip - pivot;
            const auto axis = normalise(cross(arm, a * -1.0F));
            const auto foot = Vec3 { origin.x, origin.y, faceZ - front.z * ((exhaust ? 0.38F : 0.24F) * b) }
                + a * follower;
            Mesh rocker;
            appendTube(rocker, { tip, pivot, top }, { 0.045F * b }, 8);
            appendCylinder(rocker, Mat4::frameAlongY(pivot - axis * (0.1F * b), axis), 0.07F * b, 0.07F * b, 0.2F * b, 12);
            appendSphere(rocker, Mat4::translation(tip), 0.06F * b, 10, 6);
            Mesh pushrod;
            appendTube(pushrod, { foot, top }, { 0.028F * b }, 8);
            appendSphere(pushrod, Mat4::translation(top), 0.05F * b, 10, 6);
            appendCylinder(pushrod, Mat4::frameAlongY(foot - a * (0.04F * b), a), 0.07F * b, 0.07F * b, 0.12F * b, 12);
            Rocker item;
            item.rocker = addPart(std::move(rocker), SceneMaterial::forged, layerValves);
            item.pushrod = addPart(std::move(pushrod), SceneMaterial::steel, layerValves);
            item.cylinder = i;
            item.exhaust = exhaust;
            item.pivot = pivot;
            item.axis = axis;
            item.arm = std::max(1.0F, length(arm));
            item.pushrodTop = top;
            rockers_.push_back(item);
            // Its tube from the crankcase to the rocker box, and the box: shells.
            const auto along = normalise(top - foot);
            const auto out = foot + along * std::max(0.0F, (caseRadius - follower) / std::max(0.2F, dot(along, a)));
            appendTube(tubes, { out, top - along * (0.12F * b) }, { 0.075F * b }, 12);
            appendRoundedBox(boxes, Mat4::basis(axis, a, normalise(cross(axis, a)), pivot - a * (0.02F * b)),
                             { 0.3F * b, 0.3F * b, length(top - tip) + 0.3F * b }, 0.1F * b);
        }
    }
    (void)addPart(std::move(tubes), SceneMaterial::headShell, layerStructure);
    (void)addPart(std::move(boxes), SceneMaterial::headShell, layerStructure);
}

void EngineModel3D::buildValvetrain() {
    // A poppet-valve four-stroke's overhead cams: one intake and one exhaust
    // shaft per bank, a lobe over each valve, turning at half the crank's
    // speed, driven from the crank's nose by one chain. A radial's pushrods
    // and a two-stroke's or a rotary's ports have none.
    if (config_.cycle != EngineCycle::fourStroke || radialLike_ || cylinders_.empty() || throws_.empty()) return;
    std::vector<std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        const auto* bank = bankFor(config_, config_.cylinders[i]);
        const auto key = bank == nullptr ? 0U : static_cast<std::size_t>(bank - config_.banks.data());
        if (groups.size() <= key) groups.resize(key + 1U);
        groups[key].push_back(i);
    }
    float zFront = 1.0e9F, bore = 0.0F;
    for (const auto& c : cylinders_) {
        zFront = std::min(zFront, c.z);
        bore = std::max(bore, c.bore);
    }
    // The chain runs in front of the first liner, inside the block's front,
    // on the crank's front main journal just behind the nose pulley.
    const auto driveZ = zFront - 0.5F * std::max(pitch_, 1.2F * bore) + 0.04F * bore;
    const auto vtec = vtecCamsFitted(config_);
    const auto origin = throws_.front().origin;
    std::vector<std::pair<Vec2, float>> wheels { { { origin.x, origin.y }, 0.30F * bore } };
    for (const auto& group : groups) {
        if (group.empty()) continue;
        const auto& first = cylinders_[group.front()];
        float b = 0.0F, zMax = -1.0e9F;
        for (const auto index : group) {
            b = std::max(b, cylinders_[index].bore);
            zMax = std::max(zMax, cylinders_[index].z);
        }
        const auto r0 = 0.16F * b;
        std::array<Vec3, 2> centres {};
        std::array<Mesh, 2> meshes {};
        for (const auto exhaust : { false, true }) {
            const auto sideSign = exhaust ? 1.0F : -1.0F;
            const auto valveAxis = exhaust ? first.exhaustValveAxis : first.intakeValveAxis;
            // Over the valve's stem tip (0.76 bore along its axis from the seat)
            // by the base circle: a bucket follower under each lobe.
            const auto seat = first.deckCentre + first.exhaustSide * (sideSign * 0.22F * b) + first.axis * 0.6F;
            auto centre = seat + valveAxis * (0.76F * b + r0 + 0.005F * b);
            centre.z = 0.0F;
            centres[exhaust ? 1U : 0U] = centre;
            auto& mesh = meshes[exhaust ? 1U : 0U];
            appendShaft(mesh, centre, driveZ - 0.03F * b, zMax + 0.40F * std::max(pitch_, 1.2F * bore) - driveZ + 0.03F * b, 0.07F * b, 16);
            const auto down = normalise(Vec3 { -valveAxis.x, -valveAxis.y, 0.0F });
            // A lobe of `liftMm` over its base circle, its flanks tangent to a
            // nose circle sized so that the lift lasts its duration (a cam
            // turns through a quarter of the crank's duration either side of
            // the nose), drawn where it points with the crank at 0.
            const auto lobe = [&](std::size_t cylinder, float z, double peakPhase, double duration, double liftMm,
                                  float width) {
                const auto turn = static_cast<float>(crankSense_ * 0.5
                    * (-cylinders_[cylinder].crankOffsetDegrees - peakPhase) * (std::numbers::pi / 180.0));
                const Vec3 nose { down.x * std::cos(turn) - down.y * std::sin(turn),
                                  down.x * std::sin(turn) + down.y * std::cos(turn), 0.0F };
                const auto lift = std::max(0.5F, static_cast<float>(liftMm));
                const auto half = std::clamp(static_cast<float>(duration) * 0.25F, 20.0F, 85.0F) * pi / 180.0F;
                const auto c = std::cos(half);
                const auto rn = std::clamp(r0 - c * lift / std::max(1.0e-3F, 1.0F - c), 0.15F * r0, r0);
                const auto reach = r0 + lift - rn;
                std::vector<Vec2> outline;
                for (int k = 0; k < 28; ++k) {
                    const auto a = 2.0F * pi * static_cast<float>(k) / 28.0F;
                    outline.push_back({ centre.x + r0 * std::cos(a), centre.y + r0 * std::sin(a) });
                    outline.push_back({ centre.x + nose.x * reach + rn * std::cos(a),
                                        centre.y + nose.y * reach + rn * std::sin(a) });
                }
                appendConvexExtrusion(mesh, Mat4::translation({ 0.0F, 0.0F, z }), outline, width);
            };
            for (const auto index : group) {
                const auto& c = cylinders_[index];
                if (c.cams == nullptr) continue;
                const auto& cams = *c.cams;
                const auto& cylinderConfig = config_.cylinders[index];
                const auto count = std::clamp<std::uint32_t>(
                    exhaust ? cylinderConfig.exhaustValveCount : cylinderConfig.intakeValveCount, 1U, 4U);
                const auto peak = exhaust ? 360.0 - cams.exhaustCenterlineDegrees : 360.0 + cams.intakeCenterlineDegrees;
                const auto lateral = normalise(cross(c.axis, c.exhaustSide));
                // A lobe over each valve's stem (valveSeats: the stems end in
                // the row, each at its valve's place along the crank).
                for (const auto& at : valveSeats(count, c.bore, valveDiameterMm(cylinderConfig, !exhaust)))
                    lobe(index, c.z + lateral.z * at.along, peak,
                         exhaust ? cams.exhaustDurationDegrees : cams.intakeDurationDegrees,
                         exhaust ? cams.exhaustLiftMm : cams.intakeLiftMm, 0.11F * c.bore);
                // VTEC: the high lobe between a pair of valves, its middle
                // follower locked to theirs by a pin when it engages.
                if (vtec && count == 2U)
                    lobe(index, c.z, peak, exhaust ? cams.highExhaustDurationDegrees : cams.highIntakeDurationDegrees,
                         exhaust ? cams.highExhaustLiftMm : cams.highIntakeLiftMm, 0.13F * c.bore);
            }
        }
        // The sprockets: as large as the two shafts leave room for, a
        // timing mark on each so their half speed reads.
        const auto sprocket = std::min(0.34F * b, 0.48F * length(centres[1] - centres[0]));
        for (std::size_t k = 0; k < 2U; ++k) {
            appendShaft(meshes[k], centres[k], driveZ - 0.03F * b, 0.06F * b, sprocket, 36);
            appendBox(meshes[k], Mat4::translation({ centres[k].x, centres[k].y + 0.75F * sprocket, driveZ - 0.035F * b }),
                      { 0.05F * b, 0.4F * sprocket, 0.02F * b });
            const auto part = addPart(std::move(meshes[k]), SceneMaterial::steel, layerValves);
            camshafts_.push_back({ part, centres[k], k == 1U, group.front() });
            wheels.push_back({ { centres[k].x, centres[k].y }, sprocket });
        }
        // The cam cover over both shafts, from the head's top (0.62 bore
        // over the deck) to clear the lobes, back from the sprockets: a
        // shell, so the cams show in X-ray and hide in the solid view, as on
        // an engine.
        {
            const auto side = first.exhaustSide;
            const auto axis = first.axis;
            const Vec3 deck { first.deckCentre.x, first.deckCentre.y, 0.0F };
            float lift = 0.0F;
            for (const auto index : group)
                if (const auto* cams = cylinders_[index].cams; cams != nullptr)
                    lift = std::max({ lift, static_cast<float>(cams->intakeLiftMm), static_cast<float>(cams->exhaustLiftMm),
                                      vtec ? static_cast<float>(cams->highIntakeLiftMm) : 0.0F,
                                      vtec ? static_cast<float>(cams->highExhaustLiftMm) : 0.0F });
            const auto reach = r0 + lift + 0.08F * b;
            float low = 1.0e9F, high = -1.0e9F, top = 0.0F;
            // Round each shaft at the clearance its lobes need, down to the
            // head: the hull of both.
            std::vector<Vec2> section;
            for (const auto& centre : centres) {
                const Vec2 at { dot(centre - deck, side), dot(centre - deck, axis) };
                low = std::min(low, at.x - reach);
                high = std::max(high, at.x + reach);
                top = std::max(top, at.y + reach);
                for (int k = 0; k <= 12; ++k) {
                    const auto a = pi * static_cast<float>(k) / 12.0F;
                    section.push_back({ at.x + reach * std::cos(a), at.y + reach * std::sin(a) });
                }
            }
            const auto bottom = 0.6F * b;
            const auto zStart = driveZ + 0.04F * b;
            const auto zEnd = zMax + 0.40F * std::max(pitch_, 1.2F * bore) + 0.04F * b;
            Mesh cover;
            const auto middle = deck + side * (0.5F * (low + high)) + axis * (0.5F * (bottom + top))
                + zAxis * (0.5F * (zStart + zEnd));
            section.push_back({ low, bottom });
            section.push_back({ high, bottom });
            const auto along = cross(side, axis);
            const Vec3 zMiddle = deck + zAxis * (0.5F * (zStart + zEnd));
            appendRoundedExtrusion(cover, Mat4::basis(side, axis, along, zMiddle),
                                   roundedOutline(hull2(section), 0.12F * b), zEnd - zStart, 0.1F * b);
            // Its rail on the head and the bolts that hold it, and a cap over
            // each plug between the shafts.
            Mesh detail;
            appendRoundedBox(detail, Mat4::basis(side, axis, along, zMiddle + side * (0.5F * (low + high))
                                                     + axis * (bottom + 0.035F * b)),
                             { high - low + 0.1F * b, 0.07F * b, zEnd - zStart }, 0.03F * b, 2);
            const auto bolts = std::max(2, static_cast<int>(std::lround((zEnd - zStart) / (0.8F * b))) + 1);
            for (int k = 0; k < bolts; ++k)
                for (const auto edge : { low - 0.01F * b, high + 0.01F * b })
                    appendCylinder(detail,
                                   cylinderFrame(deck + side * edge + axis * (bottom + 0.07F * b)
                                                     + zAxis * (zStart + (zEnd - zStart) * (0.06F + 0.88F * static_cast<float>(k)
                                                                                           / static_cast<float>(bolts - 1))),
                                                 axis), 0.035F * b, 0.035F * b, 0.04F * b, 6, false, true);
            if (centres.size() == 2U && config_.fuel != FuelType::diesel)
                for (const auto index : group)
                    appendCylinder(detail,
                                   cylinderFrame(deck + side * (0.5F * (low + high)) + axis * (top - 0.03F * b)
                                                     + zAxis * cylinders_[index].z, axis),
                                   0.15F * b, 0.13F * b, 0.08F * b, 24, false, true);
            addHeadShell(std::move(detail), SceneMaterial::castDetail);
            // The oil filler's cap on top.
            appendCylinder(cover, cylinderFrame(deck + side * (0.5F * (low + high)) + axis * top
                                                + zAxis * (zEnd - 0.12F * (zEnd - zStart)), axis),
                           0.16F * b, 0.16F * b, 0.07F * b, 20);
            addHeadShell(std::move(cover), SceneMaterial::coverShell);
        }
        // VTEC's lock pins, in line with the crank under the middle follower:
        // they slide across into the valves' followers when it engages.
        if (vtec)
            for (const auto index : group) {
                auto& c = cylinders_[index];
                if (config_.cylinders[index].intakeValveCount != 2U && config_.cylinders[index].exhaustValveCount != 2U)
                    continue;
                Mesh pins;
                for (const auto exhaust : { false, true }) {
                    const auto valveAxis = exhaust ? c.exhaustValveAxis : c.intakeValveAxis;
                    const auto tip = c.deckCentre + c.exhaustSide * ((exhaust ? 1.0F : -1.0F) * 0.22F * c.bore)
                        + c.axis * 0.6F + valveAxis * (0.72F * c.bore);
                    appendShaft(pins, { tip.x, tip.y, 0.0F }, c.z - 0.09F * c.bore, 0.18F * c.bore, 0.035F * c.bore, 12);
                }
                c.vtecPinPart = addPart(std::move(pins), SceneMaterial::intakeValve, layerValves);
                c.vtecPinSlide = zAxis * (0.12F * c.bore);
            }
    }
    // The crank's sprocket turns with the crank (its first throw's frame).
    Mesh crankSprocket;
    appendShaft(crankSprocket, {}, driveZ - 0.03F * bore, 0.06F * bore, 0.30F * bore, 32);
    appendBox(crankSprocket, Mat4::translation({ 0.0F, 0.22F * bore, driveZ - 0.035F * bore }),
              { 0.05F * bore, 0.12F * bore, 0.02F * bore });
    const auto crankPart = addPart(std::move(crankSprocket), SceneMaterial::steel, layerValves);
    rotatingParts_.push_back(crankPart);
    rotatingThrow_.push_back(0U);
    camDriveParts_.push_back(crankPart);
    // The chain: round every sprocket, the hull of their rims.
    std::vector<Vec2> rim;
    for (const auto& [wheel, radius] : wheels)
        for (int k = 0; k < 36; ++k) {
            const auto a = 2.0F * pi * static_cast<float>(k) / 36.0F;
            rim.push_back({ wheel.x + (radius + 0.02F * bore) * std::cos(a), wheel.y + (radius + 0.02F * bore) * std::sin(a) });
        }
    const auto loop = hull2(std::move(rim));
    if (loop.size() >= 3U) {
        std::vector<Vec3> chain;
        for (const auto point : loop) chain.push_back({ point.x, point.y, driveZ });
        chain.push_back(chain.front());
        Mesh mesh;
        appendTube(mesh, chain, { 0.022F * bore }, 8);
        camDriveParts_.push_back(addPart(std::move(mesh), SceneMaterial::forged, layerValves));
        // The timing cover over the chain, the sprockets inside it.
        std::vector<Vec2> outline;
        for (const auto& [wheel, radius] : wheels)
            for (int k = 0; k < 36; ++k) {
                const auto a = 2.0F * pi * static_cast<float>(k) / 36.0F;
                outline.push_back({ wheel.x + (radius + 0.1F * bore) * std::cos(a),
                                    wheel.y + (radius + 0.1F * bore) * std::sin(a) });
            }
        Mesh cover, detail;
        const auto edge = roundedOutline(hull2(std::move(outline)), 0.1F * bore);
        const auto faceZ = driveZ - 0.10F * bore;
        appendRoundedExtrusion(cover, Mat4::translation({ 0.0F, 0.0F, driveZ - 0.02F * bore }), edge, 0.16F * bore,
                               0.04F * bore);
        // Its flange against the block with the bolts round it, a raised boss
        // before each cam's sprocket and ribs from them down to the crank.
        appendRoundedExtrusion(detail, Mat4::translation({ 0.0F, 0.0F, driveZ + 0.045F * bore }), [&edge, bore] {
            auto grown = edge;
            for (std::size_t k = 0; k < grown.points.size(); ++k) {
                grown.points[k].x += 0.025F * bore * grown.normals[k].x;
                grown.points[k].y += 0.025F * bore * grown.normals[k].y;
            }
            return grown;
        }(), 0.03F * bore, 0.01F * bore, 1);
        for (std::size_t k = 1; k < wheels.size(); ++k) {
            const auto [centre, radius] = wheels[k];
            appendCylinder(detail, Mat4::frameAlongY({ centre.x, centre.y, faceZ + 0.01F * bore }, zAxis * -1.0F),
                           0.86F * radius, 0.80F * radius, 0.04F * bore, 36, false, true);
            const Vec3 from { centre.x, centre.y, 0.0F };
            const Vec3 to { wheels[0].first.x, wheels[0].first.y, 0.0F };
            const auto along = normalise(to - from);
            const auto run = length(to - from) - radius - wheels[0].second - 0.12F * bore;
            if (run > 0.2F * bore)
                appendRoundedBox(detail, Mat4::basis(along, cross(zAxis, along), zAxis,
                                                     from + along * (radius + 0.5F * run) + zAxis * (faceZ - 0.005F * bore)),
                                 { run, 0.06F * bore, 0.05F * bore }, 0.02F * bore, 1);
        }
        float walked = 0.0F, next = 0.0F;
        for (std::size_t k = 0; k < edge.points.size(); ++k) {
            const auto a = edge.points[k], c = edge.points[(k + 1U) % edge.points.size()];
            const auto side = std::hypot(c.x - a.x, c.y - a.y);
            for (; next < walked + side; next += 0.55F * bore) {
                const auto t = (next - walked) / side;
                const auto in = 0.055F * bore;
                const Vec3 at { a.x + (c.x - a.x) * t - edge.normals[k].x * in,
                                a.y + (c.y - a.y) * t - edge.normals[k].y * in, faceZ + 0.005F * bore };
                appendCylinder(detail, Mat4::frameAlongY(at, zAxis * -1.0F), 0.035F * bore, 0.035F * bore, 0.035F * bore,
                               6, false, true);
            }
            walked += side;
        }
        (void)addPart(std::move(detail), SceneMaterial::castDetail, layerStructure);
        (void)addPart(std::move(cover), SceneMaterial::blockShell, layerStructure);
    }
}

void EngineModel3D::appendSparkPlug(Mesh& steel, Mesh& ceramic, Vec3 seat, Vec3 axis, float hexAbove, float boreMm) const {
    // A real plug's proportions on a 10-14 mm thread (a 14 mm one is 0.16 of
    // an 86 mm bore), then growing with a bore past 117 mm: an 18 mm thread,
    // the largest sold, was lost on a ship's 374 mm (owner 2026-12-23). The threaded steel body in the head, its electrodes in
    // the chamber, the seat and the hex, then the long white ribbed
    // insulator and the terminal. `hexAbove` < 0: the four-stroke's reach.
    const auto p = std::clamp(0.16F * boreMm, 10.0F, std::max(14.0F, 0.12F * boreMm)) / 0.16F;
    const auto hex = hexAbove < 0.0F ? 0.30F * p : std::max(0.12F * p, hexAbove);
    const auto frame = [&](float along) { return cylinderFrame(seat + axis * along, axis); };
    appendCylinder(steel, frame(-0.035F * p), 0.008F * p, 0.008F * p, 0.035F * p, 6);
    appendBox(steel, frame(-0.005F * p) * Mat4::translation({ 0.045F * p, 0.0F, 0.0F }), { 0.014F * p, 0.025F * p, 0.022F * p });
    appendBox(steel, frame(-0.045F * p) * Mat4::translation({ 0.026F * p, 0.0F, 0.0F }), { 0.05F * p, 0.014F * p, 0.022F * p });
    appendCylinder(steel, frame(0.0F), 0.075F * p, 0.075F * p, hex, 16);
    for (auto at = 0.03F * p; at < hex - 0.01F * p; at += 0.04F * p)
        appendTorus(steel, frame(at), 0.075F * p, 0.007F * p, 16, 4);
    appendCylinder(steel, frame(hex), 0.09F * p, 0.09F * p, 0.015F * p, 16);
    appendCylinder(steel, frame(hex + 0.015F * p), 0.11F * p, 0.11F * p, 0.12F * p, 6);
    appendCylinder(steel, frame(hex + 0.135F * p), 0.08F * p, 0.07F * p, 0.025F * p, 16);
    appendCylinder(steel, frame(hex + 0.60F * p), 0.02F * p, 0.02F * p, 0.05F * p, 8);
    appendCylinder(steel, frame(hex + 0.65F * p), 0.032F * p, 0.032F * p, 0.035F * p, 12);
    appendCylinder(ceramic, frame(hex + 0.16F * p), 0.062F * p, 0.05F * p, 0.44F * p, 16);
    for (int rib = 0; rib < 5; ++rib)
        appendTorus(ceramic, frame(hex + (0.34F + 0.05F * static_cast<float>(rib)) * p), 0.056F * p, 0.01F * p, 16, 6);
}

void EngineModel3D::buildIgnitionAndInjection() {
    if (config_.cycle == EngineCycle::rotary) return;
    const auto diesel = config_.fuel == FuelType::diesel;
    Mesh plugs, insulators;
    for (std::size_t i = 0; i < cylinders_.size(); ++i) {
        auto& c = cylinders_[i];
        const auto b = c.bore;
        if (!diesel) {
            // The plug on the cylinder's axis, between the valves of a
            // four-stroke, in the middle of a two-stroke's head (its hex on
            // the head's top, 0.26 bore over the deck).
            c.sparkPoint = c.deckCentre - c.axis * (0.03F * b);
            const auto twoStroke = config_.cycle == EngineCycle::twoStroke;
            appendSparkPlug(plugs, insulators, c.deckCentre, c.axis, twoStroke ? 0.26F * b : -1.0F, b);
            Mesh spark;
            appendSphere(spark, Mat4::identity(), 0.07F * b, 12, 8);
            c.sparkPart = addPart(std::move(spark), SceneMaterial::flame, layerCombustion);
        }
        if (c.injectorPart == 0xFFFFU) continue;
        // The spray: from the nozzle to the back of the intake valve (port),
        // into the chamber (direct), at the reeds (a ported two-stroke).
        const auto direct = config_.injection.mode == InjectionMode::direct;
        const auto anchor = std::find_if(intakePorts_.begin(), intakePorts_.end(),
            [&](const PortAnchor& port) { return port.cylinderId == config_.cylinders[i].id; });
        auto reach = 0.55F * b;
        if (!direct && anchor != intakePorts_.end())
            reach = 0.9F * length((anchor->transferDuct.empty() ? anchor->inner : anchor->position) - c.injectorTip);
        c.sprayReach = std::max(0.2F * b, reach);
        Mesh spray;
        appendCylinder(spray, Mat4::identity(), 0.012F * b, (direct ? 0.5F : 0.18F) * c.sprayReach, c.sprayReach, 16,
                       false, true);
        c.sprayPart = addPart(std::move(spray), SceneMaterial::spray, direct ? layerCombustion : layerIntake);
    }
    if (!plugs.empty()) sparkPlugPart_ = addPart(std::move(plugs), SceneMaterial::steel, layerCombustion);
    if (!insulators.empty())
        sparkInsulatorPart_ = addPart(std::move(insulators), SceneMaterial::ceramic, layerCombustion);
}

void EngineModel3D::addLink(std::size_t control, Vec3 anchor, Vec3 leverLocal, float radius, std::uint8_t layers) {
    Mesh rod;
    appendCylinder(rod, Mat4::identity(), radius, radius, 1.0F, 8);
    links_.push_back({ addPart(std::move(rod), SceneMaterial::steel, layers), control, anchor, leverLocal });
}

namespace {
/** A butterfly in its local frame (+X its spindle, +Y the plate's normal):
    a plate of `radius` with its two screws, the spindle out to `reach` both
    ways and, on +X's end, a throttle's cable quadrant (`quadrant`) or a
    plain lever along +Z of `lever`. Returns the lever's (or the cable
    pin's) end. */
Vec3 appendButterfly(Mesh& mesh, float radius, float reach, bool quadrant, float lever) {
    const auto r = radius;
    appendCylinder(mesh, Mat4::translation({ 0.0F, -0.02F * r, 0.0F }), r, r, 0.04F * r, 32);
    appendCylinder(mesh, Mat4::frameAlongY({ -reach, 0.0F, 0.0F }, xAxis), 0.07F * r, 0.07F * r, 2.0F * reach, 10);
    appendBox(mesh, Mat4::identity(), { 1.9F * r, 0.09F * r, 0.16F * r });
    for (const auto x : { -0.4F * r, 0.4F * r })
        appendCylinder(mesh, Mat4::translation({ x, 0.04F * r, 0.0F }), 0.07F * r, 0.06F * r, 0.04F * r, 8);
    // In the spindle's end plane: u along +Y, v along +Z.
    const auto plane = Mat4::basis(yAxis, zAxis, xAxis, { reach + 0.03F * r, 0.0F, 0.0F });
    std::vector<Vec2> outline;
    const auto hub = 0.16F * r;
    for (int k = 0; k < 16; ++k) {
        const auto a = 2.0F * pi * static_cast<float>(k) / 16.0F;
        outline.push_back({ hub * std::cos(a), hub * std::sin(a) });
    }
    if (quadrant) {
        // A sector the cable wraps round, its pin at the far end.
        for (int k = 0; k <= 8; ++k) {
            const auto a = (-25.0F + 13.0F * static_cast<float>(k)) * pi / 180.0F;
            outline.push_back({ 0.75F * r * std::sin(a), 0.75F * r * std::cos(a) });
        }
        appendConvexExtrusion(mesh, plane, outline, 0.05F * r);
        const Vec3 pin { reach + 0.06F * r, 0.75F * r * std::sin(80.0F * pi / 180.0F), 0.75F * r * std::cos(80.0F * pi / 180.0F) };
        appendCylinder(mesh, Mat4::frameAlongY(pin - Vec3 { 0.03F * r, 0.0F, 0.0F }, xAxis), 0.05F * r, 0.05F * r, 0.08F * r, 8);
        return pin;
    }
    for (int k = 0; k < 16; ++k) {
        const auto a = 2.0F * pi * static_cast<float>(k) / 16.0F;
        outline.push_back({ 0.6F * hub * std::cos(a), lever + 0.6F * hub * std::sin(a) });
    }
    appendConvexExtrusion(mesh, plane, outline, 0.06F * r);
    return { reach + 0.03F * r, 0.0F, lever };
}
} // namespace

void EngineModel3D::buildControls() {
    // Throttle plates and slides, where the layout drew the bores.
    for (std::size_t d = 0; d < ducts_.size(); ++d) {
        for (const auto& bore : ducts_[d].bores) {
            const auto t = bore.diameterMm;
            const auto direction = normalise(bore.direction);
            const auto up = normalise(bore.up - direction * dot(bore.up, direction));
            const auto middle = bore.face + direction * (0.55F * t);
            ControlPart control;
            control.duct = static_cast<int>(d);
            Mesh mesh;
            if (bore.slide) {
                // The slide shut on the bore's floor, wider than the bore so
                // it closes all of it; its needle, clipped in it, down into
                // the fixed needle jet. It rises into its tower, the needle
                // with it, as on every slide carburettor: the needle is long
                // enough to stay in its jet at full lift (it meters the jet's
                // annulus there).
                const auto base = middle - up * (0.5F * t);
                appendCylinder(mesh, Mat4::frameAlongY(base, up), 0.52F * t, 0.52F * t, 1.0F * t, 24);
                appendCylinder(mesh, Mat4::frameAlongY(base, up * -1.0F), 0.035F * t, 0.012F * t, 1.0F * t, 8);
                appendCylinder(mesh, Mat4::frameAlongY(base + up * (0.92F * t), up), 0.05F * t, 0.05F * t, 0.1F * t, 8);
                control.kind = ControlPart::Kind::throttleSlide;
                control.centre = base;
                control.normal = up;
                control.size = 0.95F * t;
            } else {
                (void)appendButterfly(mesh, 0.48F * t, 0.84F * t, true, 0.0F);
                control.kind = ControlPart::Kind::throttlePlate;
                control.centre = middle;
                control.normal = direction;
                control.hinge = normalise(cross(direction, up));
                control.size = 0.48F * t;
            }
            control.part = addPart(std::move(mesh), SceneMaterial::steel, layerIntake);
            controlParts_.push_back(control);
        }
    }

    // The active exhaust valves: a butterfly in the inlet face of each part
    // that carries one (ExhaustComponentConfig::inletValve), in a band round
    // the pipe; its lever outside, pulled by the actuator's link.
    for (std::size_t d = 0; d < ducts_.size(); ++d) {
        const auto& duct = ducts_[d];
        if (duct.kind != DuctKind::exhaustComponent || duct.centreline.size() < 2U || duct.radii.empty()) continue;
        const auto path = std::find_if(config_.exhaustPaths.begin(), config_.exhaustPaths.end(),
            [&](const ExhaustPathConfig& item) { return item.id == duct.pathId; });
        if (path == config_.exhaustPaths.end() || !path->network) continue;
        const auto& components = path->network->components;
        const auto component = std::find_if(components.begin(), components.end(),
            [&](const ExhaustComponentConfig& item) { return item.id == duct.elementId; });
        if (component == components.end() || !component->inletValve) continue;
        const auto direction = normalise(duct.centreline[1] - duct.centreline[0]);
        const auto outer = duct.radii.front();
        const auto radius = 0.85F * outer;
        const auto hinge = perpendicularTo(direction, yAxis);
        const auto across = cross(hinge, direction);
        const auto centre = duct.centreline.front() + direction * (1.2F * outer);
        const auto reach = 1.35F * outer;
        const auto lever = 0.7F * outer;
        Mesh housing;
        appendCylinder(housing, Mat4::frameAlongY(centre - direction * (0.4F * outer), direction), 1.1F * outer, 1.1F * outer,
                       0.8F * outer, 28, false, false);
        for (const auto at : { -0.4F * outer, 0.4F * outer })
            appendTorus(housing, Mat4::frameAlongY(centre + direction * at, direction), 1.1F * outer, 0.06F * outer, 28, 6);
        for (const auto sign : { 1.0F, -1.0F })
            appendCylinder(housing, Mat4::frameAlongY(centre + hinge * (sign * 1.05F * outer), hinge * sign), 0.2F * outer,
                           0.2F * outer, 0.25F * outer, 12);
        // The actuator upstream of the lever, on a bracket off the band.
        const auto anchor = centre + hinge * reach + across * lever - direction * (1.9F * outer);
        appendBox(housing, Mat4::basis(hinge, across, direction, anchor - direction * (0.35F * outer)),
                  { 0.5F * outer, 0.6F * outer, 0.7F * outer });
        appendTube(housing, { anchor - direction * (0.35F * outer), centre + hinge * (1.1F * outer) }, { 0.06F * outer }, 8);
        const auto housingPart = addPart(std::move(housing), SceneMaterial::forged, layerExhaust);
        Mesh mesh;
        const auto end = appendButterfly(mesh, radius, reach, false, lever);
        ControlPart control;
        control.body = housingPart;
        control.kind = ControlPart::Kind::exhaustValve;
        control.duct = static_cast<int>(d);
        control.centre = centre;
        control.normal = direction;
        control.hinge = hinge;
        control.size = radius;
        control.part = addPart(std::move(mesh), SceneMaterial::steel, layerExhaust);
        controlParts_.push_back(control);
        addLink(controlParts_.size() - 1U, anchor, end, 0.05F * outer, layerExhaust);
    }

    // Each turbocharger's wastegate, as on a real internal one: the flap on
    // the turbine's outlet face beside the exducer, its spindle a short stub
    // out through a boss in the outlet's wall, the arm on it reaching out
    // past the volute, pulled along the shaft by the actuator's rod from its
    // canister beside the compressor.
    const auto& forced = config_.forcedInduction;
    for (std::size_t index = 0; index < turbos_.size(); ++index) {
        const auto& turbo = turbos_[index];
        const auto axis = turbo.axis;
        if (forced.wastegateFlowAreaMm2 > 0.0) {
            const auto shell = turbo.turbineWheelRadius + 5.0F;
            const auto away = normalise(turbo.radial * -1.0F - axis * dot(turbo.radial * -1.0F, axis));
            const auto flap = 0.28F * shell;
            const auto hinge = normalise(cross(axis, away));
            // Just past the volute's tube on that side (Turbo3D's scroll is
            // narrower than the turbine there).
            const auto port = turbo.turbineCentre + axis * (0.5F * turbo.turbineWidth + 3.0F) + away * (0.52F * shell);
            const auto pivot = port + away * flap;
            // The stub clears the outlet's wall, then the arm runs out along
            // the flap's way (perpendicular to the spindle, so the rod pulls
            // it along the shaft) until its end, and the rod from it, clear
            // the volute and the wheel's shroud.
            const auto across = dot(pivot - turbo.turbineCentre, away);
            const auto wall = std::max(turbo.outletRadius, shell) + 3.0F;
            const auto stub = std::max(0.6F * flap, std::sqrt(std::max(0.0F, wall * wall - across * across)) + 0.3F * flap);
            const auto flat = [&](Vec3 point) {
                const auto offset = point - turbo.turbineCentre;
                return offset - axis * dot(offset, axis);
            };
            const auto clearance = [&](Vec3 point) {
                auto least = length(flat(point)) - shell;
                for (std::size_t k = 0; k < turbo.scroll.size() && k < turbo.scrollRadii.size(); ++k)
                    least = std::min(least, length(flat(point) - flat(turbo.scroll[k])) - turbo.scrollRadii[k]);
                return least;
            };
            const auto spindleEnd = pivot + hinge * stub;
            // Set, as a real arm is, square to the rod at half its travel
            // (the flap swings 45 degrees): leaning half that downstream when
            // shut, as far upstream when open, so its end comes no nearer
            // the shaft than cos 22.5 degrees of its length.
            constexpr float lean = 0.125F * pi;
            auto lever = 1.1F * flap;
            while (lever < 8.0F * shell && clearance(spindleEnd + away * (lever * std::cos(lean))) < 0.15F * flap + 4.0F)
                lever += 1.0F;
            const Vec3 arm { 0.0F, std::sin(lean), std::cos(lean) };
            Mesh mesh;
            appendCylinder(mesh, Mat4::translation({ 0.0F, -0.05F * flap, 0.0F }), flap, flap, 0.1F * flap, 24);
            appendBox(mesh, Mat4::translation({ 0.0F, 0.1F * flap, 0.5F * flap }), { 0.3F * flap, 0.12F * flap, flap });
            appendCylinder(mesh, Mat4::frameAlongY({ -0.4F * flap, 0.0F, flap }, xAxis), 0.12F * flap, 0.12F * flap,
                           stub + 0.4F * flap, 10);
            std::vector<Vec2> outline;
            for (int k = 0; k < 16; ++k) {
                const auto a = 2.0F * pi * static_cast<float>(k) / 16.0F;
                outline.push_back({ 0.25F * flap * std::cos(a), 0.25F * flap * std::sin(a) });
                outline.push_back({ lever + 0.15F * flap * std::cos(a), 0.15F * flap * std::sin(a) });
            }
            // The arm out along local +Z (the flap's way out), leaning
            // downstream (+Y), at the stub's end.
            appendConvexExtrusion(mesh, Mat4::basis(arm, cross(xAxis, arm), xAxis, { stub - 0.12F * flap, 0.0F, flap }),
                                  outline, 0.12F * flap);
            ControlPart control;
            control.kind = ControlPart::Kind::wastegate;
            control.turbo = static_cast<int>(index);
            control.centre = pivot;
            control.normal = axis;
            control.hinge = hinge;
            control.size = flap;
            control.part = addPart(std::move(mesh), SceneMaterial::steel, layerExhaust);
            controlParts_.push_back(control);
            // The boss the spindle turns in, on the outlet's wall: fixed.
            Mesh boss;
            appendCylinder(boss, Mat4::frameAlongY(pivot + hinge * (stub - 0.75F * flap), hinge), 0.3F * flap, 0.3F * flap,
                           0.55F * flap, 16);
            // The canister level with the compressor, clear of its housing
            // and in line with the arm's end, so its rod runs along the shaft
            // outside both volutes.
            const auto rest = spindleEnd + (away * arm.z + axis * arm.y) * lever;
            const auto toward = normalise(turbo.compressorCentre - turbo.turbineCentre);
            const auto canister = std::clamp(0.45F * turbo.compressorWheelRadius, 15.0F, 45.0F);
            auto spot = rest + toward * dot(turbo.compressorCentre - rest, toward);
            const auto outward = spot - turbo.compressorCentre;
            const auto clear = turbo.compressorOuterRadius + canister + 6.0F;
            if (length(outward) < clear)
                spot = turbo.compressorCentre + (length(outward) > 1.0e-3F ? normalise(outward) : away) * clear;
            Mesh body = std::move(boss);
            appendCylinder(body, Mat4::frameAlongY(spot - toward * (0.6F * canister), toward), canister, canister,
                           1.2F * canister, 24);
            appendTorus(body, Mat4::frameAlongY(spot, toward), canister, 0.1F * canister, 24, 6);
            appendCylinder(body, Mat4::frameAlongY(spot + toward * (0.6F * canister), toward), 0.12F * canister,
                           0.12F * canister, 0.5F * canister, 8);
            controlParts_.back().body = addPart(std::move(body), SceneMaterial::forged, layerExhaust);
            addLink(controlParts_.size() - 1U, spot - toward * (0.6F * canister),
                    Vec3 { stub, 0.0F, flap } + arm * lever, std::max(1.5F, 0.08F * flap), layerExhaust);
        }
        if (forced.blowOffValveFlowAreaMm2 > 0.0) {
            // Where Turbo3D draws the compressor's outlet, the valve on top
            // of it near its end: flange, body, dome and its vacuum nipple,
            // the piston inside.
            const auto outlet = compressorOutlet(turbo);
            const auto tube = outlet.radius / 0.9F;
            auto up = yAxis - axis * dot(yAxis, axis);
            up = length(up) > 0.3F ? normalise(up) : turbo.radial;
            const auto run = 1.4F * turbo.compressorWheelRadius + tube;
            const auto mount = outlet.mouth - outlet.direction * (0.3F * run) + up * (0.8F * tube);
            Mesh body;
            appendCylinder(body, Mat4::frameAlongY(mount, up), 0.56F * tube, 0.56F * tube, 0.1F * tube, 24);
            appendCylinder(body, Mat4::frameAlongY(mount, up), 0.42F * tube, 0.42F * tube, 1.0F * tube, 24);
            appendSphere(body, Mat4::translation(mount + up * (1.0F * tube)), 0.42F * tube, 24, 10);
            appendCylinder(body, Mat4::frameAlongY(mount + up * (1.3F * tube), up), 0.07F * tube, 0.07F * tube, 0.35F * tube, 8);
            const auto bodyPart = addPart(std::move(body), SceneMaterial::turboHousing, layerIntake);
            Mesh piston;
            appendCylinder(piston, Mat4::translation({ 0.0F, -0.06F * tube, 0.0F }), 0.38F * tube, 0.38F * tube, 0.12F * tube, 20);
            appendCylinder(piston, Mat4::identity(), 0.08F * tube, 0.08F * tube, 0.6F * tube, 8);
            appendTorus(piston, Mat4::translation({ 0.0F, 0.35F * tube, 0.0F }), 0.18F * tube, 0.03F * tube, 12, 4);
            ControlPart control;
            control.kind = ControlPart::Kind::blowOff;
            control.body = bodyPart;
            control.turbo = static_cast<int>(index);
            control.centre = mount + up * (0.12F * tube);
            control.normal = up;
            control.size = 0.45F * tube;
            control.part = addPart(std::move(piston), SceneMaterial::steel, layerIntake);
            controlParts_.push_back(control);
        }
    }
}

void EngineModel3D::buildNitrous() {
    const auto& kit = config_.nitrous;
    if (!kit.fitted) return;
    float bore = 0.0F;
    for (const auto& c : cylinders_) bore = std::max(bore, c.bore);
    Mesh mesh;
    // The plate under the first throttle body, its nozzle spraying into the
    // plenum (a single-nozzle plate kit).
    std::optional<Vec3> nozzle;
    Vec3 downstream { 0.0F, -1.0F, 0.0F };
    float throttle = 0.5F * bore;
    for (const auto& duct : ducts_) {
        if (duct.bores.empty()) continue;
        const auto& bore0 = duct.bores.front();
        throttle = bore0.diameterMm;
        const auto direction = normalise(bore0.direction);
        const auto up = normalise(bore0.up - direction * dot(bore0.up, direction));
        const auto across = normalise(cross(direction, up));
        const auto centre = bore0.face - direction * (0.05F * throttle);
        appendBox(mesh, Mat4::basis(across, direction, up, centre), { 1.4F * throttle, 0.08F * throttle, 1.4F * throttle });
        nozzle = centre;
        downstream = direction * -1.0F;
        break;
    }
    // The bottle, beyond the engine and its gearbox towards the vehicle's
    // rear, lying across it above the crank: a 10 lb bottle is 178 mm by
    // 520 mm, scaled by its capacity.
    Vec3 low { 1.0e9F, 1.0e9F, 1.0e9F }, high { -1.0e9F, -1.0e9F, -1.0e9F };
    for (std::size_t k = 0; k < engineSolids_ && k < solids_.size(); ++k) {
        const auto& solid = solids_[k];
        const auto spread = [](Vec3 axis) { return Vec3 { std::abs(axis.x), std::abs(axis.y), std::abs(axis.z) }; };
        const auto reach = solid.shape == EngineSolid::Shape::cylinder
            ? Vec3 { solid.half.x, solid.half.x, solid.half.x } + spread(solid.axes[1]) * solid.half.y
            : spread(solid.axes[0]) * solid.half.x + spread(solid.axes[1]) * solid.half.y
                + spread(solid.axes[2]) * solid.half.z;
        low = { std::min(low.x, solid.centre.x - reach.x), std::min(low.y, solid.centre.y - reach.y),
                std::min(low.z, solid.centre.z - reach.z) };
        high = { std::max(high.x, solid.centre.x + reach.x), std::max(high.y, solid.centre.y + reach.y),
                 std::max(high.z, solid.centre.z + reach.z) };
    }
    const auto scale = std::cbrt(std::max(0.2, kit.bottleCapacityKg) / 4.54);
    const auto radius = static_cast<float>(89.0 * scale);
    const auto bottleLength = static_cast<float>(520.0 * scale);
    const auto centre = (low + high) * 0.5F;
    const auto beyond = std::abs(rear_.z) > 0.5F ? (rear_.z > 0.0F ? high.z : low.z) : (rear_.x > 0.0F ? high.x : low.x);
    const auto lying = normalise(cross(rear_, yAxis));
    auto at = centre + yAxis * (0.25F * (high.y - low.y));
    if (std::abs(rear_.z) > 0.5F) at.z = beyond + rear_.z * (radius + 60.0F);
    else at.x = beyond + rear_.x * (radius + 60.0F);
    const auto bottom = at - lying * (0.5F * bottleLength);
    appendCylinder(mesh, Mat4::frameAlongY(bottom, lying), radius, radius, 0.86F * bottleLength, 32);
    appendSphere(mesh, Mat4::translation(bottom + lying * (0.86F * bottleLength)), radius, 24, 12);
    const auto valve = bottom + lying * (0.86F * bottleLength + radius);
    appendCylinder(mesh, Mat4::frameAlongY(valve - lying * 4.0F, lying), 14.0F, 12.0F, 0.1F * bottleLength, 12);
    // The line from the valve up and across to the plate.
    if (nozzle) {
        const auto out = valve + lying * (0.1F * bottleLength);
        const auto lift = std::max(out.y, nozzle->y) + 0.3F * bore;
        appendTube(mesh, catmullRom({ out, Vec3 { out.x, lift, out.z }, Vec3 { nozzle->x, lift, nozzle->z }, *nozzle }, 8),
                   { 3.0F }, 8);
    }
    nitrousPart_ = addPart(std::move(mesh), SceneMaterial::intakeValve, layerIntake);
    // The bottle sits away from the engine: out of the engine's framing.
    farParts_.resize(parts_.size(), false);
    farParts_[nitrousPart_] = true;
    if (!nozzle) return;
    Mesh spray;
    const auto reach = 1.2F * throttle;
    appendCylinder(spray, Mat4::identity(), 0.04F * throttle, 0.45F * throttle, reach, 16, false, true);
    ControlPart control;
    control.kind = ControlPart::Kind::nitrousSpray;
    control.centre = *nozzle;
    control.normal = downstream;
    control.size = reach;
    control.part = addPart(std::move(spray), SceneMaterial::spray, layerIntake);
    controlParts_.push_back(control);
}

void EngineModel3D::poseCycleParts(const ScenePoseInput& input, std::vector<SceneInstance>& out) const {
    const auto angle = input.crankAngleDegrees;
    // The cams turn at half the crank's speed, each bank's at its own
    // variable timing (its first cylinder's).
    for (const auto& cam : camshafts_) {
        const auto cylinder = std::min<std::size_t>(cam.cylinder, 31U);
        const auto advance = cam.exhaust ? input.exhaustCamAdvanceDegrees[cylinder] : input.intakeCamAdvanceDegrees[cylinder];
        out[cam.part].transform = Mat4::translation(cam.centre) * Mat4::rotationZ(camshaftRadians(angle, advance))
            * Mat4::translation(cam.centre * -1.0F);
    }
    // A radial's cam ring turns against the crank at 1 / (2 lobes) of its
    // speed: a lobe meets each cylinder's tappet at that valve's peak lift.
    if (!camTracks_.empty() && !throws_.empty()) {
        const auto centre = throws_.front().origin;
        for (const auto& track : camTracks_) {
            const auto turn = static_cast<float>(-crankSense_ * (angle - track.phaseDegrees) * (std::numbers::pi / 180.0)
                                                 / (2.0 * static_cast<double>(track.lobes)));
            out[track.part].transform = Mat4::translation(centre) * Mat4::rotationZ(turn) * Mat4::translation(centre * -1.0F);
        }
    }
    const auto cycle = cycleDegreesOf(config_.cycle);
    const auto diesel = config_.fuel == FuelType::diesel;
    const auto hidden = [](SceneInstance& instance) {
        instance.transform = Mat4::basis({}, {}, {}, instance.transform.transformPoint({}));
        instance.intensity = 0.0F;
    };
    for (std::size_t i = 0; i < cylinders_.size() && i < 32U; ++i) {
        const auto& c = cylinders_[i];
        if (c.vtecPinPart < out.size()) {
            const auto locked = ((input.vtecHighCylinderMask >> i) & 1U) != 0U;
            out[c.vtecPinPart].transform = Mat4::translation(locked ? c.vtecPinSlide : Vec3 {});
        }
        const auto phase = cyclePhaseDegrees(i, angle);
        const auto sparkFromTdc = -input.ignitionAdvanceDegrees + config_.cylinders[i].ignitionOffsetDegrees;
        if (c.sparkPart < out.size()) {
            // Strobed only: a flash at the plug for the 20 degrees after the
            // commanded spark (a spark lasts about a millisecond).
            auto& spark = out[c.sparkPart];
            spark.transform = Mat4::translation(c.sparkPoint);
            const auto since = std::fmod(std::fmod(phase - sparkFromTdc, cycle) + cycle, cycle);
            spark.intensity = input.cycleDetail && input.sparkEnabled && since < 20.0
                ? static_cast<float>(1.0 - since / 20.0) : 0.0F;
        }
        if (c.sprayPart < out.size()) {
            // Strobed only: the spray while the injector is open, from the
            // window's start for its duty (a diesel's from the commanded
            // start of injection, inside the window), its reach following the
            // share of the window it is open.
            auto& spray = out[c.sprayPart];
            const auto& injection = config_.injection;
            const auto window = std::fmod(std::fmod(injection.endAngleDegrees - injection.startAngleDegrees, cycle) + cycle,
                                          cycle);
            auto start = injection.startAngleDegrees;
            if (diesel) {
                const auto commanded = std::fmod(sparkFromTdc + cycle, cycle);
                if (insideWindow(commanded, injection.startAngleDegrees, injection.endAngleDegrees, cycle)) start = commanded;
            }
            const auto open = std::clamp(static_cast<double>(input.injectorDuty[i]), 0.0, 1.0) * cycle;
            const auto since = std::fmod(std::fmod(phase - start, cycle) + cycle, cycle);
            if (input.cycleDetail && open > 0.0 && since < open) {
                const auto reach = static_cast<float>(std::clamp(0.35 + 0.65 * open / std::max(1.0, window), 0.35, 1.0));
                const auto axes = axesAlong(c.injectorAim);
                spray.transform = Mat4::basis(axes[0], axes[1] * reach, axes[2], c.injectorTip);
                spray.intensity = 0.15F;
            } else {
                spray.transform = Mat4::translation(c.injectorTip);
                hidden(spray);
            }
        }
    }
}

void EngineModel3D::poseControls(const ScenePoseInput& input, std::vector<SceneInstance>& out) const {
    const auto& forced = config_.forcedInduction;
    // What the blow-off valves pass choked at 2 bar and 330 K through their
    // whole area: the flow that lifts the piston all the way.
    const auto blowOffFull = 0.0404 * 200'000.0 / std::sqrt(330.0) * forced.blowOffValveFlowAreaMm2 * 1.0e-6
        * forced.blowOffValveDischargeCoefficient;
    const auto nitrousRated = config_.nitrous.shotKw * nitrousMassFlowPerShotKw;
    for (const auto& control : controlParts_) {
        auto& instance = out[control.part];
        // A plate or a flap turned by `radians` about its spindle or hinge.
        const auto plate = [&](float radians) {
            const auto across = cross(control.hinge, control.normal);
            const auto n = control.normal * std::cos(radians) + across * std::sin(radians);
            instance.transform = Mat4::basis(control.hinge, n, cross(control.hinge, n), control.centre);
        };
        switch (control.kind) {
        case ControlPart::Kind::throttlePlate:
            plate(throttlePlateRadians(input.throttle));
            break;
        case ControlPart::Kind::throttleSlide:
            instance.transform = Mat4::translation(control.normal
                * (control.size * static_cast<float>(std::clamp(input.throttle, 0.0, 1.0))));
            break;
        case ControlPart::Kind::exhaustValve:
            plate(0.5F * pi * static_cast<float>(std::clamp(input.exhaustValveStroke, 0.0, 1.0)));
            break;
        case ControlPart::Kind::wastegate: {
            // Hinged at its outer edge, lifting downstream up to 45 degrees.
            const auto psi = 0.25F * pi * static_cast<float>(std::clamp(input.wastegateOpening, 0.0, 1.0));
            const auto away = cross(control.hinge, control.normal);
            const auto n = control.normal * std::cos(psi) + away * std::sin(psi);
            const auto z = away * std::cos(psi) - control.normal * std::sin(psi);
            instance.transform = Mat4::basis(control.hinge, n, z, control.centre - z * control.size);
            break;
        }
        case ControlPart::Kind::blowOff: {
            const auto lift = blowOffFull > 0.0 ? std::clamp(input.blowOffMassFlowKgPerSecond / blowOffFull, 0.0, 1.0) : 0.0;
            const auto axes = axesAlong(control.normal);
            instance.transform = Mat4::basis(axes[0], axes[1], axes[2],
                                             control.centre + control.normal * (control.size * static_cast<float>(lift)));
            break;
        }
        case ControlPart::Kind::nitrousSpray: {
            const auto axes = axesAlong(control.normal);
            if (input.nitrousMassFlowKgPerSecond > 0.0) {
                instance.transform = Mat4::basis(axes[0], axes[1], axes[2], control.centre);
                instance.intensity = static_cast<float>(0.1 + 0.3 * std::clamp(input.nitrousMassFlowKgPerSecond
                    / std::max(1.0e-9, nitrousRated), 0.0, 1.0));
            } else {
                instance.transform = Mat4::basis({}, {}, {}, control.centre);
                instance.intensity = 0.0F;
            }
            break;
        }
        }
    }
    // Each link from its fixed end to its lever's, which the control moved.
    for (const auto& link : links_) {
        const auto end = out[controlParts_[link.control].part].transform.transformPoint(link.leverLocal);
        const auto span = end - link.anchor;
        const auto axes = axesAlong(normalise(span));
        out[link.part].transform = Mat4::basis(axes[0], span, axes[2], link.anchor);
    }
}

void EngineModel3D::computeBounds() {
    std::vector<SceneInstance> instances;
    pose({}, instances);
    const SceneBounds empty { { 1.0e9F, 1.0e9F, 1.0e9F }, { -1.0e9F, -1.0e9F, -1.0e9F } };
    bounds_ = empty;
    systemBounds_ = empty;
    exhaustViewBounds_ = empty;
    const auto grow = [](SceneBounds& bounds, Vec3 p) {
        bounds.minimum = { std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y), std::min(bounds.minimum.z, p.z) };
        bounds.maximum = { std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y), std::max(bounds.maximum.z, p.z) };
    };
    for (const auto& instance : instances) {
        if (parts_[instance.part].material == SceneMaterial::flame) continue;
        const auto near = instance.part >= farParts_.size() || !farParts_[instance.part];
        const auto charge = instance.part == chargeParts_[0] || instance.part == chargeParts_[1];
        for (const auto& vertex : parts_[instance.part].mesh.vertices) {
            const auto p = instance.transform.transformPoint(vertex.position);
            grow(systemBounds_, p);
            if (!charge) grow(exhaustViewBounds_, p);
            if (near) grow(bounds_, p);
        }
    }
}

} // namespace enginelab::render
