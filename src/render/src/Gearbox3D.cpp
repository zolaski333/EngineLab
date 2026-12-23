#include "GearboxLayout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

// The gearbox as drawn and moved. EngineModel3D::buildGearbox places it (its
// box is a solid the ducts go round); here each kind gets its own mechanism
// and its own case, all inside that box. Sizes are in bores (b).

namespace enginelab::render {
namespace {
constexpr float pi = std::numbers::pi_v<float>;
constexpr double degree = std::numbers::pi / 180.0;
constexpr Vec3 yAxis { 0.0F, 1.0F, 0.0F };
constexpr Vec3 zAxis { 0.0F, 0.0F, 1.0F };
using Kind = EngineModel3D::GearboxKind;
/** Gear face width and collar half-width. */
constexpr float gearWidth = 0.15F, collarHalf = 0.04F;
/** Pitch of the two gears a collar serves, and of two that have none between. */
constexpr float pairPitch = 0.35F, neighbourPitch = 0.17F, loneCollarRoom = 0.20F;
constexpr int beltLinks = 64;
constexpr int finalPinionTeeth = 13, finalWheelTeeth = 40;

/** Cylinder or cone along +Z round `centre`, `from` its lower end. */
void appendAlongZ(Mesh& mesh, Vec3 centre, float from, float length, float radiusFrom, float radiusTo, int segments,
                  bool caps = true) {
    appendCylinder(mesh, Mat4::translation({ centre.x, centre.y, from }) * Mat4::rotationX(pi * 0.5F), radiusFrom,
                   radiusTo, length, segments, caps, caps);
}

void appendRod(Mesh& mesh, Vec3 centre, float from, float length, float radius, int segments) {
    appendAlongZ(mesh, centre, from, length, radius, radius, segments);
}

void appendGear(Mesh& mesh, float z, int teeth, float toothModule, float faceWidth) {
    const auto pitchRadius = 0.5F * toothModule * static_cast<float>(teeth);
    appendRod(mesh, {}, z - 0.5F * faceWidth, faceWidth, pitchRadius - 1.1F * toothModule, std::max(24, teeth * 2));
    for (int t = 0; t < teeth; ++t) {
        const auto a = 2.0F * pi * static_cast<float>(t) / static_cast<float>(teeth);
        appendBox(mesh, Mat4::translation({ 0.0F, 0.0F, z }) * Mat4::rotationZ(a)
                      * Mat4::translation({ 0.0F, pitchRadius - 0.05F * toothModule, 0.0F }),
                  { 1.4F * toothModule, 2.1F * toothModule, faceWidth });
    }
}

/** `count` boxes standing round the axis, their middles `radius` from it. */
void appendRound(Mesh& mesh, float z, float radius, int count, Vec3 size) {
    for (int k = 0; k < count; ++k)
        appendBox(mesh, Mat4::rotationZ(2.0F * pi * static_cast<float>(k) / static_cast<float>(count))
                      * Mat4::translation({ 0.0F, radius, z }), size);
}

/** A half-pulley: a cone whose face rises along Z by `slope` a millimetre of
    radius from `apex`, away from the belt (`away` is +1 or -1), its rim behind. */
void appendHalfPulley(Mesh& mesh, float apex, float away, float radius, float hub, float slope, float rim) {
    const auto near = apex + away * hub * slope, far = apex + away * radius * slope;
    if (away > 0.0F) {
        appendAlongZ(mesh, {}, near, far - near, hub, radius, 56);
        appendRod(mesh, {}, far, rim, radius, 56);
    } else {
        appendAlongZ(mesh, {}, far, near - far, radius, hub, 56);
        appendRod(mesh, {}, far - rim, rim, radius, 56);
    }
}

/** The clamped angle of a turning part about an axis along +Z. */
[[nodiscard]] Mat4 about(Vec3 axis, double radians, float z = 0.0F) {
    return Mat4::translation({ axis.x, axis.y, z })
        * Mat4::rotationZ(static_cast<float>(std::fmod(radians, 2.0 * std::numbers::pi)));
}

/** A selector drum's track over one gear: 1 in gear, 0 half a step away. */
[[nodiscard]] float trackAt(float steps) noexcept {
    return std::clamp((0.5F - std::abs(steps)) / 0.3F, 0.0F, 1.0F);
}

/** A belt's length round two pulleys `centre` apart. */
[[nodiscard]] double beltLengthMm(double front, double rear, double centre) noexcept {
    const auto lean = std::asin(std::clamp((rear - front) / centre, -1.0, 1.0));
    return 2.0 * centre * std::cos(lean) + std::numbers::pi * (front + rear) + 2.0 * (rear - front) * lean;
}

/** The front pulley's radius at a ratio, for a belt of a given length. */
[[nodiscard]] double frontRadiusMm(double ratio, double length, double centre) noexcept {
    double low = 0.0, high = 0.9 * centre / std::max(1.0, ratio);
    for (int k = 0; k < 40; ++k) {
        const auto middle = 0.5 * (low + high);
        (beltLengthMm(middle, ratio * middle, centre) < length ? low : high) = middle;
    }
    return 0.5 * (low + high);
}
} // namespace

EngineModel3D::GearboxKind gearboxKindOf(const TransmissionConfig& transmission, bool motorcycle) noexcept {
    switch (transmission.shiftStyle) {
    case ShiftStyle::sequential: return Kind::drum;
    case ShiftStyle::dualClutch: return Kind::dualClutch;
    case ShiftStyle::cvt: return transmission.centrifugalClutch ? Kind::scooterVariator : Kind::beltVariator;
    case ShiftStyle::automatedManual: return Kind::robotised;
    case ShiftStyle::manual: break;
    }
    return motorcycle ? Kind::drum : Kind::synchromesh;
}

GearStations gearboxStations(EngineModel3D::GearboxKind kind, bool motorcycle, std::size_t gears, float bore) {
    std::vector<std::vector<std::size_t>> sets;
    if (kind == Kind::dualClutch) {
        std::vector<std::size_t> odd, even;
        for (std::size_t k = 0; k < gears; ++k) (k % 2U == 0U ? odd : even).push_back(k);
        // A car's clutches stand before the box, a motorcycle's after it.
        sets = motorcycle ? std::vector { odd, even } : std::vector { even, odd };
    } else {
        sets.emplace_back();
        for (std::size_t k = 0; k < gears; ++k) sets.back().push_back(k);
    }
    GearStations stations;
    stations.gearZ.resize(gears);
    stations.collarOf.resize(gears);
    stations.slide.resize(gears);
    float z = 0.0F;
    bool first = true;
    for (const auto& set : sets)
        for (std::size_t at = 0; at < set.size(); at += 2U) {
            if (!first) z += neighbourPitch * bore;
            first = false;
            const auto collar = stations.collarZ.size();
            stations.gearZ[set[at]] = z;
            stations.collarOf[set[at]] = collar;
            stations.slide[set[at]] = -1.0F;
            stations.collarZ.push_back(z + 0.5F * pairPitch * bore);
            if (at + 1U < set.size()) {
                z += pairPitch * bore;
                stations.gearZ[set[at + 1U]] = z;
                stations.collarOf[set[at + 1U]] = collar;
                stations.slide[set[at + 1U]] = 1.0F;
            } else {
                z += loneCollarRoom * bore;
            }
        }
    stations.span = std::max(0.26F * bore * static_cast<float>(gears + 1U), z + 0.22F * bore);
    const auto before = 0.5F * (stations.span - z);
    for (auto& at : stations.gearZ) at += before;
    for (auto& at : stations.collarZ) at += before;
    return stations;
}

int EngineModel3D::preselectedGear(int engaged, std::size_t gears) noexcept {
    const auto count = static_cast<int>(gears);
    if (engaged < 0 || engaged >= count || count < 2) return -1;
    return engaged + 1 < count ? engaged + 1 : engaged - 1;
}

std::uint16_t EngineModel3D::addGearboxPart(Mesh mesh, SceneMaterial material, std::uint8_t layers) {
    const auto part = addPart(std::move(mesh), material, layers);
    gearboxParts_.push_back(part);
    return part;
}

float EngineModel3D::outputGearRadians(std::size_t pair, double inputDegrees) const noexcept {
    if (pair >= outputGearPhase_.size()) return 0.0F;
    const auto share = static_cast<double>(gearbox_.inputTeeth[pair]) / static_cast<double>(gearbox_.outputTeeth[pair]);
    const auto degrees = std::fmod(static_cast<double>(inputSense_) * inputDegrees * share, 360.0);
    return -static_cast<float>(degrees * degree) + outputGearPhase_[pair];
}

std::pair<float, float> EngineModel3D::beltRadii(double ratio) const noexcept {
    const auto& frame = gearboxFrame_;
    if (frame.beltLength <= 0.0F) return {};
    ratio = std::clamp(std::isfinite(ratio) ? ratio : 1.0, 0.05, 25.0);
    const auto front = frontRadiusMm(ratio, frame.beltLength, frame.centre);
    return { static_cast<float>(front), static_cast<float>(ratio * front) };
}

void EngineModel3D::drawGearboxCase() {
    auto& frame = gearboxFrame_;
    const auto b = frame.bore;
    const auto kind = gearbox_.kind;
    const auto belt = kind == Kind::beltVariator || kind == Kind::scooterVariator;
    const auto span = frame.zEnd - frame.zStart;
    const auto place = Mat4::basis(frame.toOutput, frame.side, zAxis,
                                   { gearbox_.inputAxis.x, gearbox_.inputAxis.y, 0.0F });
    // The forks' rails or drum: in the corner of the box the gears leave free,
    // the upper one (on a car, beside the input shaft, under the lever).
    auto up = frame.side.y;
    if (std::abs(up) < 0.1F) up = -frame.side.x * cylinders_.front().exhaustSide.x;
    // A motorcycle's drum lies low, by the pedal that turns it.
    if (frame.motorcycle && kind == Kind::drum) up = -up;
    const auto sign = up >= 0.0F ? 1.0F : -1.0F;
    const auto selector = [&](float radius) {
        Vec2 best {};
        auto room = -1.0e9F;
        const auto clear = 0.05F * b;
        const auto v = sign * (frame.widest - radius - clear);
        const auto end = frame.motorcycle ? frame.high : 0.4F * frame.centre;
        for (int k = 0; k <= 40; ++k) {
            const auto from = frame.low + radius + clear, to = std::max(from, end - radius - clear);
            const auto u = from + (to - from) * static_cast<float>(k) / 40.0F;
            // The forks reach for the output shaft past the input one.
            const auto armLength = std::hypot(frame.centre - u, v);
            if (u < 0.0F && frame.centre * std::abs(v) / armLength < 0.2F * b) continue;
            const auto least = std::min(std::hypot(u, v) - frame.inputReach,
                                        std::hypot(u - frame.centre, v) - frame.outputReach);
            if (least > room) {
                room = least;
                best = { u, v };
            }
        }
        return best;
    };
    const auto drum = kind == Kind::drum;
    const auto spot = selector((drum ? 0.17F : 0.06F) * b);
    selectorSpot_ = { spot.x, spot.y, sign };

    // The outline: circles round the shafts and the selector, or the chamfered
    // eight sides of a competition box.
    const auto outline = [&](float grow) {
        std::vector<Vec2> points;
        const auto circle = [&](Vec2 centre, float radius) {
            const auto count = drum && !frame.motorcycle ? 8 : 40;
            const auto reach = count == 8 ? radius / std::cos(pi / 8.0F) : radius;
            for (int k = 0; k < count; ++k) {
                const auto a = 2.0F * pi * (static_cast<float>(k) + 0.5F) / static_cast<float>(count);
                points.push_back({ std::clamp(centre.x + reach * std::cos(a), frame.low, frame.high),
                                   std::clamp(centre.y + reach * std::sin(a), -frame.widest, frame.widest) });
            }
        };
        circle({ 0.0F, 0.0F }, frame.inputReach + grow);
        circle({ frame.centre, 0.0F }, frame.outputReach + grow);
        if (!belt) circle(spot, (drum ? 0.17F : 0.12F) * b + 0.5F * grow);
        return points;
    };
    Mesh casing;
    const auto slab = [&](float grow, float from, float to) {
        appendConvexExtrusion(casing, place * Mat4::translation({ 0.0F, 0.0F, 0.5F * (from + to) }), outline(grow), to - from);
    };
    slab(0.06F * b, frame.zStart, frame.zEnd);
    // Its ribs and flanges.
    const auto rib = 0.035F * b;
    slab(0.10F * b, frame.zStart, frame.zStart + 2.0F * rib);
    slab(0.10F * b, frame.zEnd - 2.0F * rib, frame.zEnd);
    const auto ribs = kind == Kind::dualClutch ? 5 : drum ? 1 : belt ? 2 : 3;
    for (int k = 1; k <= ribs; ++k) {
        const auto z = frame.zStart + span * static_cast<float>(k) / static_cast<float>(ribs + 1);
        slab(0.09F * b, z - 0.5F * rib, z + 0.5F * rib);
    }
    const auto input = gearbox_.inputAxis, output = gearbox_.outputAxis;
    if (!frame.motorcycle && kind != Kind::scooterVariator) {
        // The bell housing, then the output's nose.
        const auto bell = 0.98F * flywheelRadius_;
        const auto neck = kind == Kind::dualClutch ? bell : std::min(bell, frame.inputReach + 0.06F * b);
        appendAlongZ(casing, input, flywheelEndZ_, frame.zStart - flywheelEndZ_, bell, neck, 48, false);
        appendRod(casing, input, frame.zStart - 0.03F * b, 0.03F * b, neck, 48);
        appendAlongZ(casing, output, frame.zEnd, 0.28F * b, 0.34F * b, 0.22F * b, 32);
    }
    if (kind == Kind::scooterVariator) {
        // The belt cover: a fan grille over the variator, a dome over the
        // clutch, and the long ribs between.
        for (const auto axis : { input, output })
            for (int ring = 0; ring < 3; ++ring)
                appendTorus(casing, Mat4::translation({ axis.x, axis.y, frame.zEnd - 0.01F * b }) * Mat4::rotationX(pi * 0.5F),
                            (0.35F + 0.25F * static_cast<float>(ring)) * b, 0.025F * b, 40, 8);
        for (int k = 0; k < 12; ++k)
            appendBox(casing, Mat4::translation({ input.x, input.y, frame.zEnd }) * Mat4::rotationZ(pi * static_cast<float>(k) / 6.0F)
                          * Mat4::translation({ 0.0F, 0.6F * b, 0.0F }), { 0.04F * b, 0.5F * b, 0.05F * b });
        for (const auto v : { -0.5F, 0.0F, 0.5F })
            appendBox(casing, place * Mat4::translation({ 0.5F * frame.centre, v * b, frame.zEnd }),
                      { 0.36F * frame.centre, 0.05F * b, 0.05F * b });
    } else if (kind == Kind::beltVariator) {
        // The oil pan and its fins, under the pulleys.
        const auto down = frame.side.y < 0.0F ? 1.0F : -1.0F;
        for (int k = 0; k < 7; ++k)
            appendBox(casing, place * Mat4::translation({ 0.5F * frame.centre, down * (frame.widest - 0.05F * b),
                                                          frame.zStart + span * (0.2F + 0.1F * static_cast<float>(k)) }),
                      { 0.8F * frame.centre, 0.1F * b, 0.03F * b });
    } else if (kind == Kind::dualClutch) {
        // The control unit that works both clutches and every fork, finned.
        const auto v = -sign * (frame.widest - 0.13F * b);
        appendBox(casing, place * Mat4::translation({ 0.5F * frame.centre, v, frame.zStart + 0.5F * span }),
                  { 0.9F * frame.centre, 0.24F * b, 0.75F * span });
        for (int k = 0; k < 9; ++k)
            appendBox(casing, place * Mat4::translation({ 0.5F * frame.centre, v - sign * 0.11F * b,
                                                          frame.zStart + span * (0.18F + 0.08F * static_cast<float>(k)) }),
                      { 0.9F * frame.centre, 0.04F * b, 0.02F * b });
    }
    if (!frame.motorcycle && (kind == Kind::synchromesh || drum)) {
        // The tower the lever stands in, over the selector.
        frame.leverPivot = input + frame.toOutput * (frame.low + 0.02F * b) + frame.side * (0.55F * spot.y)
            + zAxis * (frame.zEnd - 0.3F * b);
        appendCylinder(casing, Mat4::frameAlongY(frame.leverPivot - yAxis * (0.12F * b), yAxis), 0.2F * b, 0.09F * b,
                       0.2F * b, 24);
    }
    gearbox_.casePart = addGearboxPart(std::move(casing), SceneMaterial::blockShell, layerStructure);
}

void EngineModel3D::drawGearedBox() {
    auto& frame = gearboxFrame_;
    const auto b = frame.bore;
    const auto kind = gearbox_.kind;
    const auto dual = kind == Kind::dualClutch, drum = kind == Kind::drum;
    const auto gears = gearbox_.pairZ.size();
    const auto width = gearWidth * b, half = collarHalf * b;
    frame.collarTravel = 0.5F * (pairPitch - gearWidth) * b - half - 0.004F * b;
    frame.drumStep = 2.0F * pi / static_cast<float>(gears);
    const auto oddMaterial = dual ? SceneMaterial::intakeValve : SceneMaterial::forged;
    // Angle of the contact direction from +Y, counter-clockwise about +Z.
    const auto contact = std::atan2(-frame.toOutput.x, frame.toOutput.y);

    Mesh inputShaft, evenShaft, outputShaft;
    auto evenFrom = 1.0e9F, evenTo = -1.0e9F;
    for (std::size_t k = 0; k < gears; ++k) {
        const auto inputTeeth = gearbox_.inputTeeth[k], outputTeeth = gearbox_.outputTeeth[k];
        const auto toothModule = 2.0F * frame.centre / static_cast<float>(inputTeeth + outputTeeth);
        const auto z = gearbox_.pairZ[k];
        const auto even = dual && k % 2U == 1U;
        appendGear(even ? evenShaft : inputShaft, z, inputTeeth, toothModule, width);
        if (even) {
            evenFrom = std::min(evenFrom, z - 0.6F * width);
            evenTo = std::max(evenTo, z + 0.6F * width);
        }
        Mesh gear;
        appendGear(gear, z, outputTeeth, toothModule, width);
        // What the collar takes hold of: a synchroniser's cone, or dogs.
        const auto face = z - gearbox_.slide[k] * 0.5F * width;
        const auto towards = -gearbox_.slide[k];
        if (drum) {
            appendRound(gear, face + towards * 0.02F * b, 0.19F * b, 5, { 0.07F * b, 0.08F * b, 0.04F * b });
        } else {
            const auto from = towards > 0.0F ? face : face - 0.035F * b;
            appendAlongZ(gear, {}, from, 0.035F * b, (towards > 0.0F ? 0.24F : 0.19F) * b,
                         (towards > 0.0F ? 0.19F : 0.24F) * b, 32);
        }
        gearbox_.outputGearParts.push_back(addGearboxPart(std::move(gear), SceneMaterial::forged, layerMechanism));
        // Input tooth 0 at the contact meets a gap of the output gear.
        const auto share = static_cast<float>(inputTeeth) / static_cast<float>(outputTeeth);
        outputGearPhase_.push_back(contact * (1.0F + share) + pi + pi / static_cast<float>(outputTeeth));
    }

    const auto shaftRadius = 0.1F * b;
    const auto span = frame.zEnd - frame.zStart;
    const auto discs = [&](Mesh& mesh, float from, float radius, int count) {
        for (int k = 0; k < count; ++k)
            appendRod(mesh, {}, from + 0.028F * b * static_cast<float>(k), 0.018F * b, radius, 48);
    };
    if (frame.motorcycle) {
        appendRod(inputShaft, {}, frame.zStart - 0.05F * b, span + 0.45F * b, shaftRadius, 20);
        if (dual) {
            appendRod(evenShaft, {}, evenFrom, frame.zEnd + 0.24F * b - evenFrom, 1.8F * shaftRadius, 24);
            discs(evenShaft, frame.zEnd + 0.12F * b, 0.6F * b, 4);
            discs(inputShaft, frame.zEnd + 0.27F * b, 0.6F * b, 4);
        } else {
            discs(inputShaft, frame.zEnd + 0.12F * b, 0.6F * b, 8);
        }
        appendRod(outputShaft, {}, frame.zStart - 0.35F * b, span + 0.4F * b, 1.2F * shaftRadius, 20);
        appendGear(outputShaft, frame.zStart - 0.25F * b, 16, 0.07F * b, 0.08F * b);
        // The basket, driven by the crank.
        Mesh basket;
        appendRod(basket, {}, frame.zEnd + 0.08F * b, 0.03F * b, 0.7F * b, 48);
        appendRound(basket, frame.zEnd + 0.23F * b, 0.67F * b, 12, { 0.16F * b, 0.05F * b, 0.3F * b });
        gearbox_.clutchDrumPart = addGearboxPart(std::move(basket), SceneMaterial::steel, layerMechanism);
    } else {
        appendRod(inputShaft, {}, flywheelEndZ_ + 0.02F * b, frame.zEnd - flywheelEndZ_, shaftRadius, 20);
        if (dual) {
            appendRod(inputShaft, {}, flywheelEndZ_ + 0.04F * b, 0.045F * b, 0.75F * flywheelRadius_, 48);
            appendRod(evenShaft, {}, flywheelEndZ_ + 0.16F * b, evenTo - flywheelEndZ_ - 0.16F * b, 1.8F * shaftRadius, 24);
            appendRod(evenShaft, {}, flywheelEndZ_ + 0.18F * b, 0.045F * b, 0.75F * flywheelRadius_, 48);
        } else {
            appendRod(inputShaft, {}, flywheelEndZ_ + 0.05F * b, 0.06F * b, 0.75F * flywheelRadius_, 48);
        }
        appendRod(outputShaft, {}, frame.zStart + 0.05F * b, span + 0.5F * b, 1.2F * shaftRadius, 20);
        appendRod(outputShaft, {}, frame.zEnd + 0.5F * b, 0.06F * b, 0.26F * b, 32);
        appendRound(outputShaft, frame.zEnd + 0.57F * b, 0.19F * b, 6, { 0.05F * b, 0.05F * b, 0.04F * b });
    }
    gearbox_.inputShaftPart = addGearboxPart(std::move(inputShaft), oddMaterial, layerMechanism);
    if (dual) gearbox_.evenShaftPart = addGearboxPart(std::move(evenShaft), SceneMaterial::exhaustValve, layerMechanism);
    gearbox_.outputShaftPart = addGearboxPart(std::move(outputShaft), SceneMaterial::steel, layerMechanism);

    // What presses each clutch shut: it stands off by its lift when open.
    for (int clutch = 0; clutch < (dual ? 2 : 1); ++clutch) {
        Mesh plate;
        if (frame.motorcycle) {
            const auto z = frame.zEnd + (dual && clutch == 1 ? 0.235F : 0.395F) * b;
            appendRod(plate, {}, z, 0.022F * b, 0.56F * b, 48);
            if (clutch == 0) appendRound(plate, z + 0.045F * b, 0.38F * b, 6, { 0.1F * b, 0.1F * b, 0.05F * b });
        } else {
            const auto z = flywheelEndZ_ + (!dual ? 0.12F : clutch == 0 ? 0.09F : 0.23F) * b;
            appendRod(plate, {}, z, 0.03F * b, 0.72F * flywheelRadius_, 48);
            if (!dual || clutch == 1)
                appendRound(plate, z + 0.045F * b, 0.42F * flywheelRadius_, 14,
                            { 0.09F * flywheelRadius_, 0.5F * flywheelRadius_, 0.02F * b });
        }
        gearbox_.pressurePlateParts.push_back(addGearboxPart(std::move(plate), SceneMaterial::steel, layerMechanism));
    }

    // The collars, and the fork that slides each one.
    const Vec3 spot { selectorSpot_.x, selectorSpot_.y, 0.0F };
    const auto railRadius = 0.035F * b, drumRadius = 0.15F * b;
    const auto world = [&](Vec3 at) { return gearbox_.inputAxis + frame.toOutput * at.x + frame.side * at.y; };
    for (std::size_t c = 0; c < gearbox_.collarRestZ.size(); ++c) {
        const auto first = std::find(gearbox_.collarOf.begin(), gearbox_.collarOf.end(), c) - gearbox_.collarOf.begin();
        const auto even = dual && first % 2 == 1;
        const auto collarMaterial = even ? SceneMaterial::exhaustValve : SceneMaterial::intakeValve;
        Mesh collar;
        appendRod(collar, {}, -half, 2.0F * half, 0.235F * b, 36);
        appendRod(collar, {}, -half, 0.55F * half, 0.28F * b, 36);
        appendRod(collar, {}, 0.45F * half, 0.55F * half, 0.28F * b, 36);
        if (drum) appendRound(collar, 0.0F, 0.2F * b, 5, { 0.06F * b, 0.09F * b, 2.0F * half + 0.03F * b });
        else appendRound(collar, 0.0F, 0.28F * b, 24, { 0.03F * b, 0.02F * b, 1.9F * half });
        gearbox_.collarParts.push_back(addGearboxPart(std::move(collar), collarMaterial, layerMechanism));

        // The rails stand one beside the other in the corner, by turns along
        // each of its sides.
        auto rail = spot;
        if (!drum) {
            const auto step = 0.13F * b * static_cast<float>((c % 5U + 1U) / 2U);
            if (c % 2U == 1U) rail.y -= selectorSpot_.z * step;
            else rail.x += step;
        }
        const auto foot = world(rail), hub = gearbox_.outputAxis;
        const auto towards = normalise(foot - hub);
        const auto across = cross(zAxis, towards);
        Mesh fork;
        std::vector<Vec3> arc;
        for (int k = -10; k <= 10; ++k) {
            const auto a = 1.75F * static_cast<float>(k) / 10.0F;
            arc.push_back(hub + towards * (0.27F * b * std::cos(a)) + across * (0.27F * b * std::sin(a)));
        }
        appendTube(fork, arc, { 0.45F * half }, 10, true, true);
        const auto reach = length(foot - hub) - (drum ? drumRadius : 0.0F);
        const auto from = 0.27F * b;
        appendBox(fork, Mat4::basis(towards, across, zAxis, hub + towards * (0.5F * (from + reach))),
                  { reach - from, 0.09F * b, 0.9F * half });
        const auto rest = gearbox_.collarRestZ[c];
        if (drum) {
            appendCylinder(fork, Mat4::frameAlongY(foot - towards * (drumRadius + 0.04F * b), towards), 0.028F * b,
                           0.028F * b, 0.06F * b, 14);
        } else {
            const auto start = frame.zStart + 0.07F * b, end = frame.zEnd - 0.07F * b;
            appendRod(fork, foot, start - rest, end - start, railRadius, 16);
            appendRod(fork, foot, -1.4F * half, 2.8F * half, 1.7F * railRadius, 20);
        }
        gearbox_.forkParts.push_back(addGearboxPart(std::move(fork), SceneMaterial::piston, layerMechanism));

        if (kind == Kind::robotised) {
            // Each rail ends in a hydraulic cylinder.
            Mesh actuator;
            appendRod(actuator, foot, frame.zEnd, 0.24F * b, 0.055F * b, 20);
            appendRod(actuator, foot, frame.zEnd + 0.24F * b, 0.03F * b, 0.035F * b, 16);
            gearbox_.fixedParts.push_back(addGearboxPart(std::move(actuator), SceneMaterial::exhaustValve, layerMechanism));
        }
    }

    const auto selector = world(spot);
    if (drum) {
        Mesh body, tracks;
        appendRod(body, {}, frame.zStart + 0.04F * b, span - 0.08F * b, drumRadius, 40);
        appendRod(body, {}, frame.zStart, span, 0.04F * b, 16);
        // The star wheel that indexes it, a point for each gear.
        appendRound(body, frame.zEnd - 0.03F * b, 0.12F * b, static_cast<int>(gears), { 0.05F * b, 0.09F * b, 0.04F * b });
        // Its tracks, a groove between two ribs for each fork: at the angle
        // of a gear, that gear's fork is pushed over.
        const auto towards = normalise(gearbox_.outputAxis - selector);
        const auto facing = std::atan2(towards.y, towards.x);
        for (std::size_t c = 0; c < gearbox_.collarRestZ.size(); ++c)
            for (const auto edge : { -0.042F, 0.042F }) {
                std::vector<Vec3> rib;
                constexpr int steps = 144;
                for (int k = 0; k <= steps; ++k) {
                    const auto a = 2.0F * pi * static_cast<float>(k) / static_cast<float>(steps);
                    auto offset = 0.0F;
                    for (std::size_t gear = 0; gear < gears; ++gear)
                        if (gearbox_.collarOf[gear] == c)
                            offset += gearbox_.slide[gear]
                                * trackAt(std::remainder(a - frame.drumStep * static_cast<float>(gear), 2.0F * pi)
                                          / frame.drumStep);
                    rib.push_back({ drumRadius * std::cos(facing + a), drumRadius * std::sin(facing + a),
                                    gearbox_.collarRestZ[c] + offset * frame.collarTravel + edge * b });
                }
                appendTube(tracks, rib, { 0.014F * b }, 8);
            }
        gearbox_.drumPart = addGearboxPart(std::move(body), SceneMaterial::steel, layerMechanism);
        gearbox_.drumTrackPart = addGearboxPart(std::move(tracks), SceneMaterial::exhaustValve, layerMechanism);
    }

    // The lever, and what a quickshifter or an auto-blipper adds to it.
    const auto& transmission = config_.transmission;
    const auto sequential = transmission.shiftStyle == ShiftStyle::sequential;
    Mesh lever, sensor;
    if (drum && frame.motorcycle) {
        // The pedal, on the selector's shaft at the sprocket's end.
        frame.leverPivot = selector;
        const auto z = frame.zStart - 0.45F * b;
        const auto toe = rear_ * (0.85F * b) - yAxis * (0.3F * b);
        appendRod(lever, {}, z - 0.03F * b, frame.zStart - z + 0.05F * b, 0.045F * b, 16);
        appendTube(lever, { zAxis * z, toe * 0.5F + zAxis * z, toe + zAxis * z }, { 0.045F * b }, 12, true, true);
        appendRod(lever, toe, z - 0.24F * b, 0.24F * b, 0.05F * b, 16);
        if (sequential && (transmission.quickshifter || transmission.autoBlipper)) {
            // A rod up from the pedal, the load cell in it: it feels the foot
            // before the dogs move.
            const auto root = rear_ * (0.35F * b) - yAxis * (0.12F * b) + zAxis * (z + 0.06F * b);
            const auto top = root + yAxis * (0.95F * b);
            appendTube(lever, { root, root + yAxis * (0.35F * b) }, { 0.025F * b }, 10, true, true);
            appendTube(lever, { root + yAxis * (0.65F * b), top }, { 0.025F * b }, 10, true, true);
            appendSphere(lever, Mat4::translation(top), 0.05F * b, 14, 10);
            appendCylinder(sensor, Mat4::frameAlongY(root + yAxis * (0.33F * b), yAxis), 0.06F * b, 0.06F * b, 0.34F * b, 24);
            appendTube(sensor, catmullRom({ root + yAxis * (0.5F * b), root + yAxis * (0.55F * b) - zAxis * (0.16F * b),
                                            root + yAxis * (0.8F * b) - zAxis * (0.2F * b), top + yAxis * (0.15F * b) }, 6),
                       { 0.015F * b }, 8, true, true);
        }
    } else if (!frame.motorcycle && (kind == Kind::synchromesh || drum)) {
        // From the selector up through its tower to the driver's hand: a
        // ball for a gate, a T for a box shifted in one line.
        const auto foot = selector + zAxis * frame.leverPivot.z - frame.leverPivot;
        const auto top = yAxis * (0.95F * b) + zAxis * (0.12F * b);
        appendTube(lever, { foot, foot * 0.35F, {}, top * 0.5F, top }, { 0.05F * b, 0.05F * b, 0.05F * b, 0.042F * b, 0.035F * b },
                   14, true, true);
        if (drum) appendBox(lever, Mat4::translation(top), { 0.36F * b, 0.09F * b, 0.09F * b });
        else appendSphere(lever, Mat4::translation(top + yAxis * (0.06F * b)), 0.11F * b, 24, 16);
        appendSphere(lever, Mat4::identity(), 0.085F * b, 18, 12);
        if (sequential && (transmission.quickshifter || transmission.autoBlipper))
            appendCylinder(sensor, Mat4::frameAlongY(top * 0.45F, top), 0.075F * b, 0.075F * b, 0.26F * b, 24);
    }
    if (!lever.empty()) gearbox_.leverPart = addGearboxPart(std::move(lever), SceneMaterial::steel, layerMechanism);
    if (!sensor.empty()) gearbox_.sensorPart = addGearboxPart(std::move(sensor), SceneMaterial::exhaustValve, layerMechanism);
    if ((sequential && transmission.autoBlipper) || kind == Kind::robotised) {
        // The electric throttle or pump drive, in the corner across from the
        // selector: a motor on its block, its cable leading off.
        const auto corner = world({ std::max(frame.low + 0.24F * b, spot.x + 0.08F * b), -0.88F * spot.y, 0.0F })
            + zAxis * (frame.zStart + 0.5F * span);
        Mesh unit;
        appendBox(unit, Mat4::basis(frame.toOutput, frame.side, zAxis, corner), { 0.24F * b, 0.24F * b, 0.3F * b });
        appendRod(unit, corner, corner.z + 0.15F * b, 0.24F * b, 0.1F * b, 24);
        if (kind == Kind::robotised) appendSphere(unit, Mat4::translation(corner - zAxis * (0.27F * b)), 0.14F * b, 24, 16);
        gearbox_.fixedParts.push_back(addGearboxPart(std::move(unit), SceneMaterial::exhaustValve, layerMechanism));
    }
}

void EngineModel3D::drawVariator() {
    auto& frame = gearboxFrame_;
    const auto b = frame.bore;
    const auto scooter = gearbox_.kind == Kind::scooterVariator;
    const auto& ratios = config_.transmission.gearRatios;
    const auto [least, greatest] = std::minmax_element(ratios.begin(), ratios.end());
    const auto lowest = std::max(0.05, *greatest), tallest = std::max(0.05, *least);
    // The longest belt whose pulleys stay inside their half-cones at both ends.
    auto length = beltLengthMm(frame.beltRadius / lowest, frame.beltRadius, frame.centre);
    if (std::max(1.0, tallest) * frontRadiusMm(tallest, length, frame.centre) > frame.beltRadius) {
        const auto front = frame.beltRadius / std::max(1.0, tallest);
        length = beltLengthMm(front, tallest * front, frame.centre);
    }
    frame.beltLength = static_cast<float>(length);
    frame.beltWidth = (scooter ? 0.36F : 0.34F) * b;
    frame.grooveSlope = std::tan((scooter ? 14.0F : 11.0F) * pi / 180.0F);
    frame.slideSign = scooter ? -1.0F : 1.0F;
    frame.frontApex = frame.zStart + (scooter ? 0.8F : 0.58F) * b;
    const auto m = frame.slideSign, w = frame.beltWidth, slope = frame.grooveSlope;
    // The two fixed halves stand so that the belt runs true at 1 : 1.
    frame.rearApex = frame.frontApex + m * (w - 2.0F * beltRadii(1.0).first * slope);
    const auto radius = frame.beltRadius + 0.02F * b, rim = 0.05F * b;
    const auto [frontLow, rearLow] = beltRadii(lowest);
    const auto [frontHigh, rearHigh] = beltRadii(tallest);
    const auto frontHub = std::max(0.05F * b, std::min(0.3F * b, 0.8F * std::min(frontLow, frontHigh)));
    const auto rearHub = std::max(0.05F * b, std::min(0.3F * b, 0.8F * std::min(rearLow, rearHigh)));
    const auto shaftRadius = 0.1F * b;
    const auto depth = radius * slope + rim;

    Mesh frontFixed, frontSliding, rearFixed, rearSliding;
    appendHalfPulley(frontFixed, frame.frontApex, -m, radius, frontHub, slope, rim);
    appendHalfPulley(frontSliding, 0.0F, m, radius, frontHub, slope, rim);
    appendHalfPulley(rearFixed, frame.rearApex, m, radius, rearHub, slope, rim);
    appendHalfPulley(rearSliding, 0.0F, -m, radius, rearHub, slope, rim);
    if (scooter) {
        // The crank's end carries the fan, the fixed half and the ramp plate.
        const auto back = frame.frontApex - m * depth;
        appendRod(frontFixed, {}, flywheelEndZ_, back + 0.12F * b - flywheelEndZ_, shaftRadius, 24);
        for (int k = 0; k < 16; ++k)
            appendBox(frontFixed, Mat4::rotationZ(2.0F * pi * static_cast<float>(k) / 16.0F)
                          * Mat4::translation({ 0.0F, 0.62F * radius, back - m * 0.045F * b }) * Mat4::rotationZ(0.35F),
                      { 0.03F * b, 0.55F * radius, 0.09F * b });
        // The plate leans towards the belt, so that the rollers, thrown
        // outwards, push the sliding half shut.
        const auto roller = 0.085F * b;
        const auto open = frame.frontApex + m * (w - 2.0F * std::min(frontLow, frontHigh) * slope + depth);
        const auto shut = frame.frontApex + m * (w - 2.0F * std::max(frontLow, frontHigh) * slope + depth);
        const auto inner = open + m * 2.1F * roller, outer = shut + m * 2.1F * roller;
        rollerInner_ = 0.36F * radius;
        rollerOuter_ = 0.8F * radius;
        const auto from = std::min(inner, outer), high = std::max(inner, outer);
        appendAlongZ(frontFixed, {}, from, std::max(0.01F * b, high - from), (inner < outer ? 0.3F : 0.9F) * radius,
                     (inner < outer ? 0.9F : 0.3F) * radius, 48);
        for (int k = 0; k < 6; ++k) {
            Mesh weight;
            appendCylinder(weight, Mat4::frameAlongY({ -0.09F * b, 0.0F, 0.0F }, { 1.0F, 0.0F, 0.0F }), roller, roller,
                           0.18F * b, 24);
            gearbox_.rollerParts.push_back(addGearboxPart(std::move(weight), SceneMaterial::ceramic, layerMechanism));
        }
        // The rear: spring, then the shoes' carrier, all on the pulley's sleeve.
        const auto carrier = frame.frontApex - m * 0.8F * b;
        const auto nearEnd = frame.rearApex + m * depth;
        appendRod(rearFixed, {}, std::min(nearEnd, carrier), std::abs(carrier - nearEnd), 1.7F * shaftRadius, 24);
        appendRod(rearFixed, {}, carrier - 0.02F * b, 0.04F * b, 0.4F * b, 36);
        Mesh spring, shoes, drum, axle;
        std::vector<Vec3> coil;
        for (int k = 0; k <= 5 * 18; ++k) {
            const auto a = 2.0F * pi * static_cast<float>(k) / 18.0F;
            coil.push_back({ 0.33F * b * std::cos(a), 0.33F * b * std::sin(a), b * static_cast<float>(k) / 90.0F });
        }
        appendTube(spring, coil, { 0.04F * b }, 10, true, true);
        gearbox_.springPart = addGearboxPart(std::move(spring), SceneMaterial::exhaustValve, layerMechanism);
        springCarrierZ_ = carrier - 0.02F * b;
        for (int shoe = 0; shoe < 3; ++shoe) {
            std::vector<Vec2> outline;
            for (int k = -8; k <= 8; ++k) {
                const auto a = 2.0F * pi * static_cast<float>(shoe) / 3.0F + 0.85F * static_cast<float>(k) / 8.0F;
                outline.push_back({ 0.62F * b * std::cos(a), 0.62F * b * std::sin(a) });
            }
            appendConvexExtrusion(shoes, Mat4::translation({ 0.0F, 0.0F, carrier - m * 0.11F * b }), outline, 0.16F * b);
        }
        gearbox_.shoesPart = addGearboxPart(std::move(shoes), SceneMaterial::piston, layerMechanism);
        // The drum the shoes take hold of; its shaft comes back through the
        // pulley's sleeve to the wheel's reduction gears.
        const auto mouth = carrier - m * 0.01F * b, floor = carrier - m * 0.24F * b;
        appendAlongZ(drum, {}, std::min(mouth, floor), std::abs(floor - mouth), 0.72F * b, 0.72F * b, 48, false);
        appendRod(drum, {}, std::min(floor, floor - m * 0.03F * b), 0.03F * b, 0.72F * b, 48);
        appendRound(drum, floor - m * 0.04F * b, 0.5F * b, 6, { 0.12F * b, 0.12F * b, 0.02F * b });
        gearbox_.clutchDrumPart = addGearboxPart(std::move(drum), SceneMaterial::turboHousing, layerMechanism);
        Mesh shaft;
        const auto gearZ = frame.zStart + 0.16F * b;
        appendRod(shaft, {}, gearZ - 0.08F * b, floor - gearZ + 0.08F * b, shaftRadius, 20);
        const auto apart = 0.72F * b;
        const auto toothModule = 2.0F * apart / static_cast<float>(finalPinionTeeth + finalWheelTeeth);
        appendGear(shaft, gearZ, finalPinionTeeth, toothModule, 0.12F * b);
        gearbox_.outputShaftPart = addGearboxPart(std::move(shaft), SceneMaterial::steel, layerMechanism);
        const auto direction = -frame.toOutput;
        frame.wheelAxle = gearbox_.outputAxis + direction * apart;
        appendGear(axle, gearZ, finalWheelTeeth, toothModule, 0.1F * b);
        appendRod(axle, {}, frame.zStart - 0.4F * b, 0.6F * b, 0.09F * b, 20);
        appendRod(axle, {}, frame.zStart - 0.4F * b, 0.08F * b, 0.28F * b, 32);
        appendRound(axle, frame.zStart - 0.42F * b, 0.19F * b, 5, { 0.06F * b, 0.06F * b, 0.05F * b });
        frame.wheelTeethShare = static_cast<float>(finalPinionTeeth) / static_cast<float>(finalWheelTeeth);
        const auto contact = std::atan2(-direction.x, direction.y);
        frame.wheelPhase = contact * (1.0F + frame.wheelTeethShare) + pi + pi / static_cast<float>(finalWheelTeeth);
        gearbox_.wheelAxlePart = addGearboxPart(std::move(axle), SceneMaterial::forged, layerMechanism);
    } else {
        // Oil pressure slides each half: a cylinder on its back. The speed
        // sensors' toothed rings are cut in the rims.
        for (auto* half : { &frontSliding, &rearSliding }) {
            const auto away = half == &frontSliding ? m : -m;
            const auto back = away * depth;
            appendRod(*half, {}, std::min(back, back + away * 0.12F * b), 0.12F * b, 0.62F * radius, 44);
            appendRound(*half, back - away * 0.5F * rim, radius, 36, { 0.04F * b, 0.03F * b, rim });
        }
        appendRound(frontFixed, frame.frontApex - m * (depth - 0.5F * rim), radius, 36, { 0.04F * b, 0.03F * b, rim });
        appendRound(rearFixed, frame.rearApex + m * (depth - 0.5F * rim), radius, 36, { 0.04F * b, 0.03F * b, rim });
        const auto span = frame.zEnd - frame.zStart;
        Mesh plate;
        if (frame.motorcycle) {
            appendRod(frontFixed, {}, frame.zStart, span + 0.4F * b, shaftRadius, 20);
            for (int k = 0; k < 8; ++k)
                appendRod(frontFixed, {}, frame.zEnd + (0.12F + 0.028F * static_cast<float>(k)) * b, 0.018F * b, 0.6F * b, 48);
            appendRod(rearFixed, {}, frame.zStart - 0.35F * b, span + 0.35F * b, 1.3F * shaftRadius, 20);
            appendGear(rearFixed, frame.zStart - 0.25F * b, 16, 0.07F * b, 0.08F * b);
            appendRod(plate, {}, frame.zEnd + 0.395F * b, 0.022F * b, 0.56F * b, 48);
            appendRound(plate, frame.zEnd + 0.44F * b, 0.38F * b, 6, { 0.1F * b, 0.1F * b, 0.05F * b });
            Mesh basket;
            appendRod(basket, {}, frame.zEnd + 0.08F * b, 0.03F * b, 0.7F * b, 48);
            appendRound(basket, frame.zEnd + 0.23F * b, 0.67F * b, 12, { 0.16F * b, 0.05F * b, 0.3F * b });
            gearbox_.clutchDrumPart = addGearboxPart(std::move(basket), SceneMaterial::steel, layerMechanism);
        } else {
            appendRod(frontFixed, {}, flywheelEndZ_ + 0.02F * b, frame.zEnd - flywheelEndZ_ - 0.05F * b, shaftRadius, 20);
            for (int k = 0; k < 5; ++k)
                appendRod(frontFixed, {}, flywheelEndZ_ + (0.05F + 0.03F * static_cast<float>(k)) * b, 0.018F * b,
                          0.7F * flywheelRadius_, 48);
            appendRod(rearFixed, {}, frame.zStart + 0.03F * b, span + 0.47F * b, 1.3F * shaftRadius, 20);
            appendRod(rearFixed, {}, frame.zEnd + 0.5F * b, 0.06F * b, 0.26F * b, 32);
            appendRound(rearFixed, frame.zEnd + 0.57F * b, 0.19F * b, 6, { 0.05F * b, 0.05F * b, 0.04F * b });
            appendRod(plate, {}, flywheelEndZ_ + 0.2F * b, 0.03F * b, 0.66F * flywheelRadius_, 48);
            appendRound(plate, flywheelEndZ_ + 0.245F * b, 0.45F * flywheelRadius_, 8,
                        { 0.09F * b, 0.09F * b, 0.05F * b });
        }
        gearbox_.pressurePlateParts.push_back(addGearboxPart(std::move(plate), SceneMaterial::steel, layerMechanism));
    }
    gearbox_.frontPulleyParts = { addGearboxPart(std::move(frontFixed), SceneMaterial::steel, layerMechanism),
                                  addGearboxPart(std::move(frontSliding), SceneMaterial::intakeValve, layerMechanism) };
    gearbox_.rearPulleyParts = { addGearboxPart(std::move(rearFixed), SceneMaterial::steel, layerMechanism),
                                 addGearboxPart(std::move(rearSliding), SceneMaterial::intakeValve, layerMechanism) };
    if (scooter) gearbox_.inputShaftPart = gearbox_.frontPulleyParts[0];
    else {
        gearbox_.inputShaftPart = gearbox_.frontPulleyParts[0];
        gearbox_.outputShaftPart = gearbox_.rearPulleyParts[0];
    }

    // The belt, one link after the other: steel blocks strung on their bands,
    // or cogged rubber. Local X runs along the belt, Y away from the pulleys.
    const auto pitch = frame.beltLength / static_cast<float>(beltLinks);
    const auto height = (scooter ? 0.13F : 0.12F) * b;
    for (int k = 0; k < beltLinks; ++k) {
        Mesh link;
        const auto wedge = [&](float top, float bottom, float along, float at) {
            const auto wide = 0.5F * w + top * slope, narrow = 0.5F * w + bottom * slope;
            appendConvexExtrusion(link, Mat4::basis(zAxis, yAxis, { -1.0F, 0.0F, 0.0F }, { at, 0.0F, 0.0F }),
                                  { { wide, top }, { -wide, top }, { -narrow, bottom }, { narrow, bottom } }, along);
        };
        if (scooter) {
            wedge(0.03F * b, -0.5F * height, 1.03F * pitch, 0.0F);
            wedge(-0.5F * height, -height, 0.55F * pitch, 0.0F);
        } else {
            wedge(0.0F, -height, 0.42F * pitch, -0.25F * pitch);
            wedge(0.0F, -height, 0.42F * pitch, 0.25F * pitch);
            for (const auto z : { -0.3F, 0.3F })
                appendBox(link, Mat4::translation({ 0.0F, 0.01F * b, z * w }), { 1.03F * pitch, 0.03F * b, 0.24F * w });
        }
        gearbox_.beltParts.push_back(addGearboxPart(std::move(link), scooter ? SceneMaterial::rubber : SceneMaterial::piston,
                                                    layerMechanism));
    }
}

void EngineModel3D::poseGearbox(const ScenePoseInput& input, std::vector<SceneInstance>& out) const {
    if (!gearbox_.beltParts.empty()) {
        poseVariator(input, out);
        return;
    }
    const auto& frame = gearboxFrame_;
    const auto gears = gearbox_.outputGearParts.size();
    const auto dual = gearbox_.kind == GearboxKind::dualClutch;
    const auto blend = std::clamp(input.shiftBlend, 0.0F, 1.0F);
    const auto engaged = input.engagedGear >= 0 && static_cast<std::size_t>(input.engagedGear) < gears;
    const auto gear = engaged ? static_cast<std::size_t>(input.engagedGear) : gears;
    const auto sense = static_cast<double>(inputSense_);
    const auto shareOf = [&](std::size_t pair) {
        return static_cast<double>(gearbox_.inputTeeth[pair]) / static_cast<double>(gearbox_.outputTeeth[pair]);
    };

    // Each shaft and its gears. A dual clutch's shaft that carries nothing is
    // driven from the output, through the gear held ready on it.
    const auto drivenAngle = sense * input.gearboxInputDegrees * degree;
    std::array<double, 2> shaft { drivenAngle, drivenAngle };
    if (dual && engaged) {
        const auto ready = static_cast<std::size_t>(preselectedGear(input.engagedGear, gears));
        shaft[ready % 2U] = drivenAngle * shareOf(gear) / shareOf(ready)
            + static_cast<double>(outputGearPhase_[ready] - outputGearPhase_[gear]) / shareOf(ready);
    }
    const auto gearAngle = [&](std::size_t k) {
        return -shaft[dual ? k % 2U : 0U] * shareOf(k) + static_cast<double>(outputGearPhase_[k]);
    };
    out[gearbox_.inputShaftPart].transform = about(gearbox_.inputAxis, shaft[0]);
    if (dual) out[gearbox_.evenShaftPart].transform = about(gearbox_.inputAxis, shaft[1]);
    for (std::size_t k = 0; k < gears; ++k)
        out[gearbox_.outputGearParts[k]].transform = about(gearbox_.outputAxis, gearAngle(k));
    const auto outputAngle = engaged ? gearAngle(gear) : 0.0;
    out[gearbox_.outputShaftPart].transform = about(gearbox_.outputAxis, outputAngle);

    // How far each gear's collar is over it: out of the old gear in the first
    // half of a change, into the new one in the second.
    const auto held = [&](int selected, std::size_t k) {
        return selected == static_cast<int>(k) || (dual && preselectedGear(selected, gears) == static_cast<int>(k));
    };
    const auto drumPosition = [&](int selected) {
        return selected >= 0 && static_cast<std::size_t>(selected) < gears ? static_cast<float>(selected) : 0.5F;
    };
    const auto position = drumPosition(input.previousGear)
        + (drumPosition(input.engagedGear) - drumPosition(input.previousGear)) * blend;
    const auto turned = blend < 1.0F ? position : drumPosition(input.engagedGear);
    std::vector<float> offset(gearbox_.collarParts.size(), 0.0F);
    for (std::size_t k = 0; k < gears; ++k) {
        float over = 0.0F;
        if (gearbox_.drumPart != GearboxPlacement::none) {
            over = trackAt(turned - static_cast<float>(k));
        } else {
            const auto now = held(input.engagedGear, k), before = held(input.previousGear, k);
            over = now && (before || blend >= 1.0F) ? 1.0F
                : now ? std::clamp(2.0F * blend - 1.0F, 0.0F, 1.0F)
                : before ? std::clamp(1.0F - 2.0F * blend, 0.0F, 1.0F) : 0.0F;
        }
        offset[gearbox_.collarOf[k]] += over * gearbox_.slide[k] * frame.collarTravel;
    }
    for (std::size_t c = 0; c < gearbox_.collarParts.size(); ++c) {
        const auto z = gearbox_.collarRestZ[c] + offset[c];
        out[gearbox_.collarParts[c]].transform = about(gearbox_.outputAxis, outputAngle, z);
        out[gearbox_.forkParts[c]].transform = Mat4::translation({ 0.0F, 0.0F, z });
    }
    const auto selector = gearbox_.inputAxis + frame.toOutput * selectorSpot_.x + frame.side * selectorSpot_.y;
    if (gearbox_.drumPart != GearboxPlacement::none) {
        const auto transform = about(selector, -static_cast<double>(turned * frame.drumStep));
        out[gearbox_.drumPart].transform = transform;
        out[gearbox_.drumTrackPart].transform = transform;
    }
    if (gearbox_.leverPart != GearboxPlacement::none) {
        Mat4 transform;
        const auto swing = std::sin(pi * blend) * (input.engagedGear > input.previousGear ? 1.0F : -1.0F);
        if (gearbox_.kind == GearboxKind::drum && frame.motorcycle) {
            transform = Mat4::translation({ frame.leverPivot.x, frame.leverPivot.y, 0.0F })
                * Mat4::rotationZ(0.2F * swing * (rear_.x >= 0.0F ? 1.0F : -1.0F));
        } else if (gearbox_.kind == GearboxKind::drum) {
            transform = Mat4::translation(frame.leverPivot) * Mat4::rotationX(0.24F * swing);
        } else {
            // The gate: the pairs side by side, the first gear of each
            // forwards; reverse one more to the right.
            const auto gates = static_cast<float>((gears + 1U) / 2U);
            const auto across = [&](int selected) {
                if (selected == -2) return gates - 0.5F * (gates - 1.0F);
                if (selected < 0) return 0.0F;
                return static_cast<float>(selected / 2) - 0.5F * (gates - 1.0F);
            };
            const auto along = [](int selected) {
                return selected == -1 ? 0.0F : selected == -2 || selected % 2 == 0 ? -1.0F : 1.0F;
            };
            const auto lean = across(input.previousGear) + (across(input.engagedGear) - across(input.previousGear)) * blend;
            const auto reach = blend < 0.5F ? along(input.previousGear) * (1.0F - 2.0F * blend)
                                            : along(input.engagedGear) * (2.0F * blend - 1.0F);
            transform = Mat4::translation(frame.leverPivot) * Mat4::rotationZ(-0.17F * lean) * Mat4::rotationX(0.24F * reach);
        }
        out[gearbox_.leverPart].transform = transform;
        if (gearbox_.sensorPart != GearboxPlacement::none) out[gearbox_.sensorPart].transform = transform;
    }

    // The clutches: a plate turns with what presses it, and stands off open.
    const auto crank = sense * input.crankAngleDegrees * degree;
    if (gearbox_.clutchDrumPart != GearboxPlacement::none)
        out[gearbox_.clutchDrumPart].transform = about(gearbox_.inputAxis, crank);
    for (std::size_t c = 0; c < gearbox_.pressurePlateParts.size(); ++c) {
        auto shut = std::clamp(input.clutchEngagement, 0.0F, 1.0F);
        if (dual) {
            // One clutch hands over to the other during a shift.
            const auto carries = [&](int selected) {
                return selected >= 0 && static_cast<std::size_t>(selected) % 2U == c ? 1.0F : 0.0F;
            };
            shut *= carries(input.previousGear) * (1.0F - blend) + carries(input.engagedGear) * blend;
        }
        const auto lift = (dual ? 0.022F : 0.045F) * frame.bore * (1.0F - shut);
        out[gearbox_.pressurePlateParts[c]].transform
            = about(gearbox_.inputAxis, frame.motorcycle ? shaft[dual ? c : 0U] : crank, lift);
    }
}

void EngineModel3D::poseVariator(const ScenePoseInput& input, std::vector<SceneInstance>& out) const {
    const auto& frame = gearboxFrame_;
    const auto scooter = gearbox_.kind == GearboxKind::scooterVariator;
    const auto& ratios = config_.transmission.gearRatios;
    const auto [least, greatest] = std::minmax_element(ratios.begin(), ratios.end());
    const auto ratio = input.variatorRatio > 0.0 ? std::clamp(input.variatorRatio, *least, *greatest) : *greatest;
    const auto [front, rear] = beltRadii(ratio);
    const auto m = frame.slideSign, w = frame.beltWidth, slope = frame.grooveSlope, b = frame.bore;
    const auto sense = static_cast<double>(inputSense_);
    const auto crank = sense * input.crankAngleDegrees * degree;
    // A scooter's variator is on the crank; a car's stands after its clutch.
    const auto frontAngle = scooter ? crank : sense * input.gearboxInputDegrees * degree;
    const auto rearAngle = sense * input.drivenPulleyDegrees * degree;
    const auto frontSlide = frame.frontApex + m * (w - 2.0F * front * slope);
    const auto rearSlide = frame.rearApex - m * (w - 2.0F * rear * slope);
    out[gearbox_.frontPulleyParts[0]].transform = about(gearbox_.inputAxis, frontAngle);
    out[gearbox_.frontPulleyParts[1]].transform = about(gearbox_.inputAxis, frontAngle, frontSlide);
    out[gearbox_.rearPulleyParts[0]].transform = about(gearbox_.outputAxis, rearAngle);
    out[gearbox_.rearPulleyParts[1]].transform = about(gearbox_.outputAxis, rearAngle, rearSlide);

    // The belt: along the upper side of `side` to the rear pulley, round it,
    // back, and round the front one, clockwise about +Z for a positive run.
    const auto frontZ = frame.frontApex + m * (0.5F * w - front * slope);
    const auto rearZ = frame.rearApex + m * (rear * slope - 0.5F * w);
    const auto lean = (front - rear) / frame.centre;
    const auto rise = std::sqrt(std::max(0.0F, 1.0F - lean * lean));
    const auto wrap = std::acos(std::clamp(lean, -1.0F, 1.0F));
    const auto strand = frame.centre * rise;
    const auto rearArc = 2.0F * wrap * rear, frontArc = 2.0F * (pi - wrap) * front;
    const auto total = 2.0F * strand + rearArc + frontArc;
    const auto pitch = static_cast<double>(total) / beltLinks;
    const auto travel = std::fmod(-sense * input.beltTravelMm, static_cast<double>(total));
    for (std::size_t k = 0; k < gearbox_.beltParts.size(); ++k) {
        auto at = static_cast<float>(std::fmod(travel + pitch * static_cast<double>(k) + 2.0 * total, static_cast<double>(total)));
        Vec3 centre = gearbox_.inputAxis;
        float angle = wrap, radius = front, along = 0.0F, z = frontZ;
        if (at < strand) {
            along = at;
            z = frontZ + (rearZ - frontZ) * at / strand;
        } else if ((at -= strand) < rearArc) {
            centre = gearbox_.outputAxis;
            radius = rear;
            angle = wrap - at / std::max(rear, 1.0e-3F);
            z = rearZ;
        } else if ((at -= rearArc) < strand) {
            centre = gearbox_.outputAxis;
            radius = rear;
            angle = -wrap;
            along = at;
            z = rearZ + (frontZ - rearZ) * at / strand;
        } else {
            angle = -wrap - (at - strand) / std::max(front, 1.0e-3F);
        }
        const auto outward = frame.toOutput * std::cos(angle) + frame.side * std::sin(angle);
        const auto tangent = cross(outward, zAxis);
        const auto place = Vec3 { centre.x, centre.y, z } + outward * radius + tangent * along;
        out[gearbox_.beltParts[k]].transform = Mat4::basis(tangent, outward, zAxis, place);
    }

    const auto shut = std::clamp(input.clutchEngagement, 0.0F, 1.0F);
    if (!scooter) {
        if (gearbox_.clutchDrumPart != GearboxPlacement::none)
            out[gearbox_.clutchDrumPart].transform = about(gearbox_.inputAxis, crank);
        for (const auto part : gearbox_.pressurePlateParts)
            out[part].transform = about(gearbox_.inputAxis, frame.motorcycle ? frontAngle : crank, 0.045F * b * (1.0F - shut));
        return;
    }
    // The rollers climb their ramps as the front pulley shuts.
    const auto openFront = beltRadii(*greatest).first, shutFront = beltRadii(*least).first;
    const auto climbed = std::clamp((front - openFront) / std::max(1.0e-3F, shutFront - openFront), 0.0F, 1.0F);
    const auto back = frontSlide + m * (frame.beltRadius + 0.02F * b) * slope + m * 0.05F * b;
    for (std::size_t k = 0; k < gearbox_.rollerParts.size(); ++k) {
        const auto around = frontAngle + 2.0 * std::numbers::pi * static_cast<double>(k)
            / static_cast<double>(gearbox_.rollerParts.size());
        out[gearbox_.rollerParts[k]].transform = about(gearbox_.inputAxis, around, back + m * 0.085F * b)
            * Mat4::translation({ 0.0F, rollerInner_ + (rollerOuter_ - rollerInner_) * climbed, 0.0F });
    }
    // The spring stands between the sliding half's back and the carrier.
    const auto seat = rearSlide - m * ((frame.beltRadius + 0.02F * b) * slope + 0.05F * b);
    auto spring = about(gearbox_.outputAxis, rearAngle, seat);
    for (int row = 0; row < 3; ++row) spring.at(row, 2) *= (springCarrierZ_ - seat) / b;
    out[gearbox_.springPart].transform = spring;
    // The shoes fly out to the drum; the drum turns with the wheel.
    auto shoes = about(gearbox_.outputAxis, rearAngle);
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 2; ++column) shoes.at(row, column) *= 1.0F + 0.13F * shut;
    out[gearbox_.shoesPart].transform = shoes;
    const auto wheel = sense * input.gearboxOutputDegrees * degree;
    out[gearbox_.clutchDrumPart].transform = about(gearbox_.outputAxis, wheel);
    out[gearbox_.outputShaftPart].transform = about(gearbox_.outputAxis, wheel);
    out[gearbox_.wheelAxlePart].transform = about(frame.wheelAxle,
        -wheel * static_cast<double>(frame.wheelTeethShare) + static_cast<double>(frame.wheelPhase));
}

} // namespace enginelab::render
