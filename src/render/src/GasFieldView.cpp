#include <enginelab/render/GasFieldView.hpp>

#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/exhaust/LegacyExhaustNetwork.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace enginelab::render {
namespace {

[[nodiscard]] ExhaustNodeType nodeTypeOf(ExhaustComponentType type) noexcept {
    switch (type) {
    case ExhaustComponentType::pipe: return ExhaustNodeType::pipe;
    case ExhaustComponentType::merge: return ExhaustNodeType::merge;
    case ExhaustComponentType::splitter: return ExhaustNodeType::splitter;
    case ExhaustComponentType::resonator: return ExhaustNodeType::resonator;
    case ExhaustComponentType::muffler: return ExhaustNodeType::muffler;
    case ExhaustComponentType::catalyst: return ExhaustNodeType::catalyst;
    case ExhaustComponentType::outlet: return ExhaustNodeType::outlet;
    case ExhaustComponentType::crossover: return ExhaustNodeType::crossover;
    }
    return ExhaustNodeType::pipe;
}

template <typename Paths>
[[nodiscard]] std::optional<std::uint32_t> indexOfPath(const Paths& paths, std::uint32_t id) {
    for (std::size_t i = 0; i < paths.size(); ++i)
        if (paths[i].id == id) return static_cast<std::uint32_t>(i);
    return std::nullopt;
}

[[nodiscard]] bool isExhaust(GasFieldElementKind kind) noexcept {
    return kind == GasFieldElementKind::exhaustDuct || kind == GasFieldElementKind::exhaustJunction;
}

[[nodiscard]] Vec3 srgb(std::uint32_t hex) noexcept {
    return { static_cast<float>((hex >> 16U) & 0xffU) / 255.0F, static_cast<float>((hex >> 8U) & 0xffU) / 255.0F,
             static_cast<float>(hex & 0xffU) / 255.0F };
}
} // namespace

std::vector<int> bindGasField(const EngineModel3D& model, const GasFieldSnapshot& field) {
    const auto& config = model.config();
    const auto& elements = field.elements;
    std::vector<int> binding(model.ducts().size(), -1);
    const auto find = [&elements](auto&& matches) {
        for (std::size_t i = 0; i < elements.size(); ++i)
            if (matches(elements[i])) return static_cast<int>(i);
        return -1;
    };

    for (std::size_t d = 0; d < model.ducts().size(); ++d) {
        const auto& duct = model.ducts()[d];
        switch (duct.kind) {
        case DuctKind::exhaustComponent:
        case DuctKind::exhaustFeeder: {
            const auto pathIndex = indexOfPath(config.exhaustPaths, duct.pathId);
            if (!pathIndex) break;
            const auto& path = config.exhaustPaths[*pathIndex];
            if (path.network && !path.network->components.empty()) {
                binding[d] = find([&](const GasFieldElement& e) {
                    return isExhaust(e.kind) && e.pathIndex == *pathIndex && e.componentId == duct.elementId;
                });
                break;
            }
            // A geometry-only path: the solver compiles it without component
            // ids, a primary per cylinder (node id = cylinder id) and one node
            // of each other type.
            auto componentType = duct.componentType;
            std::optional<std::uint32_t> cylinderId;
            auto midpipe = false;
            if (duct.componentType == ExhaustComponentType::pipe) {
                const auto drawn = makeEditableExhaustNetwork(path, config.cylinders);
                for (const auto& connection : drawn.cylinderConnections)
                    if (connection.componentId == duct.elementId) cylinderId = connection.cylinderId;
                // The drawn graph's other pipes besides the mid pipe stand for
                // the solver's nodes: a single cylinder's collector trunk is
                // its merge, the straight body where no chamber is its muffler.
                if (!cylinderId && duct.elementId != editableMidpipeId(path)) {
                    const auto fromPrimary = std::any_of(drawn.connections.begin(), drawn.connections.end(),
                        [&](const ExhaustComponentConnectionConfig& connection) {
                            return connection.toComponentId == duct.elementId
                                && std::any_of(drawn.cylinderConnections.begin(), drawn.cylinderConnections.end(),
                                    [&](const auto& primary) {
                                        return primary.componentId == connection.fromComponentId;
                                    });
                        });
                    componentType = fromPrimary ? ExhaustComponentType::merge : ExhaustComponentType::muffler;
                }
                midpipe = !cylinderId && duct.elementId == editableMidpipeId(path);
            }
            const auto type = static_cast<std::uint8_t>(nodeTypeOf(componentType));
            // The solver's mid pipe is the path's one pipe node that is no
            // cylinder's primary (its id is generated, the primaries' are the
            // cylinders'): the first pipe would be cylinder 1's primary (audit
            // RENDER-01).
            const auto isPrimaryId = [&config](std::uint32_t nodeId) {
                return std::any_of(config.cylinders.begin(), config.cylinders.end(),
                                   [nodeId](const auto& cylinder) { return cylinder.id == nodeId; });
            };
            binding[d] = find([&](const GasFieldElement& e) {
                if (!isExhaust(e.kind) || e.pathIndex != *pathIndex || e.nodeType != type) return false;
                if (cylinderId) return e.nodeId == *cylinderId;
                if (midpipe) return !isPrimaryId(e.nodeId);
                return true;
            });
            break;
        }
        case DuctKind::intakeRunner:
            binding[d] = find([&](const GasFieldElement& e) {
                return e.kind == GasFieldElementKind::intakeRunner && e.cylinderId == duct.elementId;
            });
            break;
        case DuctKind::intakePlenum: {
            const auto pathIndex = indexOfPath(config.intakePaths, duct.pathId);
            binding[d] = find([&](const GasFieldElement& e) {
                return e.kind == GasFieldElementKind::intakePlenum && e.pathIndex == pathIndex.value_or(0U);
            });
            break;
        }
        case DuctKind::intakeThrottle:
        case DuctKind::intakeAirbox:
        case DuctKind::intakeInletDuct: break;
        }
    }
    return binding;
}

std::vector<int> bindOutletFlames(const EngineModel3D& model, const GasFieldSnapshot& field) {
    const auto& config = model.config();
    std::vector<int> binding(model.outletFlameDucts().size(), -1);
    for (std::size_t flame = 0; flame < binding.size(); ++flame) {
        const auto ductIndex = model.outletFlameDucts()[flame];
        if (ductIndex >= model.ducts().size()) continue;
        const auto& duct = model.ducts()[ductIndex];
        const auto pathIndex = indexOfPath(config.exhaustPaths, duct.pathId);
        if (!pathIndex) continue;
        int only = -1;
        int count = 0;
        for (std::size_t o = 0; o < field.outlets.size(); ++o) {
            const auto& outlet = field.outlets[o];
            if (outlet.pathIndex != *pathIndex) continue;
            if (outlet.componentId != 0 && outlet.componentId == duct.elementId) {
                only = static_cast<int>(o);
                count = 1;
                break;
            }
            only = static_cast<int>(o);
            ++count;
        }
        // A path's one outlet is this flame's whatever its id (the solver
        // generates a geometry-only path's ids); among several, only the id.
        if (count == 1) binding[flame] = only;
    }
    return binding;
}

Vec3 pressureColour(float normalised) noexcept {
    // The Test cell scale (ui::colours accent, accentLight, pressureLow):
    // violet for rarefaction so it never reads as intake air (cyan).
    static const auto neutral = srgb(0x5d5f63);
    static const auto positive = srgb(0xf0a43c);
    static const auto hot = srgb(0xffd978);
    static const auto negative = srgb(0x9a86ff);
    // Compressed (power 0.75): weak reflections downstream stay visible next
    // to the strong blowdown pulses.
    const auto magnitude = std::pow(std::min(1.0F, std::abs(normalised)), 0.75F);
    Vec3 colour = neutral;
    if (!(normalised < 0.0F)) {
        colour = lerp(neutral, positive, std::min(1.0F, magnitude / 0.7F));
        if (magnitude > 0.7F) colour = lerp(colour, hot, (magnitude - 0.7F) / 0.3F);
    } else {
        colour = lerp(neutral, negative, magnitude);
    }
    return { std::pow(colour.x, 2.2F), std::pow(colour.y, 2.2F), std::pow(colour.z, 2.2F) };
}

void GasFieldView::clear() {
    model_ = nullptr;
    boundElements_ = 0;
    binding_.clear();
    parts_.clear();
    meanPa_.clear();
    meanSquarePa2_.clear();
    strengthPa2_.clear();
    meanSeconds_ = 0.0;
    scalePa_ = 0.0F;
    strengthScalePa_ = 0.0F;
    afterfire_ = 0.0F;
    boundOutlets_ = 0;
    outletBinding_.clear();
    outletAfterfire_.fill(-1.0F);
}

void GasFieldView::update(const EngineModel3D& model, const GasFieldSnapshot& field) {
    if (model_ != &model || boundElements_ != field.elements.size() || boundOutlets_ != field.outlets.size()) {
        clear();
        model_ = &model;
        boundElements_ = field.elements.size();
        boundOutlets_ = field.outlets.size();
        binding_ = bindGasField(model, field);
        outletBinding_ = bindOutletFlames(model, field);
    }

    // The running mean, over simulated time: 0.5 s is three cycles at
    // 750 rpm. A clock that goes back (a restart) starts it again; a frozen
    // view leaves it alone.
    const auto elapsed = field.simulationTimeSeconds - meanSeconds_;
    const auto restart = meanPa_.size() != field.elements.size() || elapsed < 0.0;
    if (restart) {
        meanPa_.assign(field.elements.size(), {});
        meanSquarePa2_.assign(field.elements.size(), {});
        strengthPa2_.assign(field.elements.size(), {});
    }
    const auto weight = restart ? 1.0F : static_cast<float>(1.0 - std::exp(-elapsed / 0.5));
    meanSeconds_ = field.simulationTimeSeconds;
    float peak = 0.0F;
    float peakSquare = 0.0F;
    for (std::size_t e = 0; e < field.elements.size(); ++e) {
        const auto& element = field.elements[e];
        for (std::size_t s = 0; s < element.sampleCount; ++s) {
            auto& mean = meanPa_[e][s];
            mean += weight * (element.pressurePa[s] - mean);
            const auto departure = element.pressurePa[s] - mean;
            peak = std::max(peak, std::abs(departure));
            auto& meanSquare = meanSquarePa2_[e][s];
            // The first capture has no history: it would read as no pulse.
            meanSquare = restart ? 0.0F : meanSquare + weight * (departure * departure - meanSquare);
            auto& strength = strengthPa2_[e][s];
            strength += weight * (meanSquare - strength);
            peakSquare = std::max(peakSquare, strength);
        }
    }
    // A slowly decaying peak, never under 2 kPa: a quiet engine is not
    // amplified into noise.
    scalePa_ = std::max({ 2'000.0F, peak, 0.94F * scalePa_ });
    // The strength map holds still, so its scale may too: 1 kPa at least.
    strengthScalePa_ = std::max({ 1'000.0F, std::sqrt(peakSquare), 0.98F * strengthScalePa_ });
    const auto flameOf = [](double heatReleaseKw) noexcept {
        return static_cast<float>(1.0 - std::exp(-std::max(0.0, heatReleaseKw) / 10.0));
    };
    afterfire_ = flameOf(field.afterfireHeatReleaseKw);
    // Each outlet flames with the afterfire of the gas that leaves by it, on
    // the same scale: a single outlet reads as before, a bank that did not
    // pop stays dark.
    outletAfterfire_.fill(-1.0F);
    for (std::size_t flame = 0; flame < outletBinding_.size() && flame < outletAfterfire_.size(); ++flame)
        if (const auto outlet = outletBinding_[flame]; outlet >= 0)
            outletAfterfire_[flame] = flameOf(field.outlets[static_cast<std::size_t>(outlet)].afterfireHeatReleaseKw);

    parts_.clear();
    for (std::size_t d = 0; d < binding_.size(); ++d) {
        const auto& duct = model.ducts()[d];
        if (binding_[d] < 0) continue;
        const auto& element = field.elements[static_cast<std::size_t>(binding_[d])];
        const auto& mean = meanPa_[static_cast<std::size_t>(binding_[d])];
        const auto& strength = strengthPa2_[static_cast<std::size_t>(binding_[d])];
        if (element.sampleCount == 0) continue;
        PartField part;
        part.part = duct.part;
        part.count = element.sampleCount;
        for (std::size_t s = 0; s < element.sampleCount; ++s) {
            const auto colour = colouring_ == Colouring::strength
                ? pressureColour(std::sqrt(strength[s]) / strengthScalePa_)
                : pressureColour((element.pressurePa[s] - mean[s]) / scalePa_);
            part.samples[4 * s + 0] = colour.x;
            part.samples[4 * s + 1] = colour.y;
            part.samples[4 * s + 2] = colour.z;
            part.samples[4 * s + 3] = element.wallTemperatureK[s];
        }
        parts_.push_back(part);
    }
}

} // namespace enginelab::render
