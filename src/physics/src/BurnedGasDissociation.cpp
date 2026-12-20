#include <enginelab/physics/BurnedGasDissociation.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace enginelab::dissociation {
namespace {

// The axes `tools/fuel_air_cycle.py` wrote the table on.
constexpr double temperatureStepK = 50.0;
constexpr double perTemperatureStep = 1.0 / temperatureStepK; // multiplied: a division is slow
constexpr int temperatureNodes = 39;  // 1,700-3,600 K
constexpr double firstDensityMolPerM3 = 4.0;
constexpr int densityNodes = 11;      // 4 x 2^j mol/m3, j = 0..10
constexpr double oxygenStep = 0.1;    // s = r / (r + 0.5) = 0.1 k
constexpr int oxygenNodes = 9;        // k = 0..8, r = 0..2

struct Entry final {
    double energyJPerMol;
    double extraMolesPerMol;
};

// [temperature][density][oxygen], flat as the generator writes it.
constexpr std::array<Entry, temperatureNodes * densityNodes * oxygenNodes> table {{
#include "BurnedGasDissociationTable.inc"
}};

// One field of the table at a temperature node, bilinear across the column's
// density and oxygen.
[[nodiscard]] double blend(const Column& column, int temperatureIndex,
                           double Entry::*member) noexcept {
    const auto base = static_cast<std::size_t>(
        (temperatureIndex * densityNodes + column.densityIndex) * oxygenNodes + column.oxygenIndex);
    const auto ws = column.oxygenWeight;
    const auto low = (1.0 - ws) * table[base].*member + ws * table[base + 1].*member;
    const auto high = (1.0 - ws) * table[base + oxygenNodes].*member
        + ws * table[base + oxygenNodes + 1].*member;
    return (1.0 - column.densityWeight) * low + column.densityWeight * high;
}

[[nodiscard]] double energyAt(const Column& column, int temperatureIndex) noexcept {
    return blend(column, temperatureIndex, &Entry::energyJPerMol);
}

[[nodiscard]] Point node(const Column& column, int temperatureIndex) noexcept {
    return { energyAt(column, temperatureIndex),
             blend(column, temperatureIndex, &Entry::extraMolesPerMol) };
}

[[nodiscard]] int intervalOf(double temperatureK) noexcept {
    return std::clamp(static_cast<int>((temperatureK - tableFloorK) * perTemperatureStep),
        0, temperatureNodes - 2);
}

} // namespace

Column columnFor(double molarDensityMolPerM3, double oxygenPerProductMole) noexcept {
    Column column;
    // The density axis doubles from node to node and is read linearly within
    // each doubling: the exponent and mantissa of density / 4, no logarithm.
    const auto ratio = std::isfinite(molarDensityMolPerM3)
        ? std::clamp(molarDensityMolPerM3 * (1.0 / firstDensityMolPerM3), 1.0,
            static_cast<double>(1 << (densityNodes - 1)))
        : 1.0;
    const auto bits = std::bit_cast<std::uint64_t>(ratio);
    const auto octave = static_cast<int>((bits >> 52) & 0x7ff) - 1023;
    const auto withinOctave = ratio * std::bit_cast<double>(
        static_cast<std::uint64_t>(1023 - octave) << 52) - 1.0;
    column.densityIndex = std::min(octave, densityNodes - 2);
    column.densityWeight = octave > densityNodes - 2 ? 1.0 : withinOctave;
    const auto r = std::isfinite(oxygenPerProductMole) ? std::max(0.0, oxygenPerProductMole) : 0.0;
    const auto s = std::min(r / (r + 0.5), oxygenStep * (oxygenNodes - 1)) * (1.0 / oxygenStep);
    column.oxygenIndex = std::min(static_cast<int>(s), oxygenNodes - 2);
    column.oxygenWeight = s - column.oxygenIndex;
    return column;
}

Point at(const Column& column, double temperatureK) noexcept {
    if (!(temperatureK > tableFloorK)) return {};
    const auto i = intervalOf(temperatureK);
    const auto w = (temperatureK - tableFloorK) * perTemperatureStep - i;
    const auto low = node(column, i);
    const auto high = node(column, i + 1);
    return { low.energyJPerMol + w * (high.energyJPerMol - low.energyJPerMol),
             low.extraMolesPerMol + w * (high.extraMolesPerMol - low.extraMolesPerMol) };
}

Equilibrium equilibrium(const Column& column, double interceptJPerK, double slopeJPerK2,
                        double productMoles, double internalEnergyJ,
                        double frozenTemperatureK) noexcept {
    // f(T) = a T + b T^2 / 2 + n d(T) - U rises with T, and d >= 0, so the
    // root lies at or below the frozen one. On the table's interval i,
    // d = d_i + s (T - T_i): f is a quadratic there with one positive root,
    // exact if it falls inside the interval. Where it falls below, jump to
    // the interval it falls in: d is convex, so a piece continued downwards
    // runs under it and the continued root stays at or above the true one
    // (a Newton iteration from above, a few jumps at most). Where the table
    // bends the other way a jump can land under the root: walk up then, never
    // back to an interval already left. d is zero at the floor, so the first
    // interval always holds the root.
    auto i = intervalOf(frozenTemperatureK);
    auto ceiling = i + 1;
    auto low = energyAt(column, i);
    auto high = energyAt(column, i + 1);
    for (;;) {
        const auto lowTemperature = tableFloorK + temperatureStepK * i;
        const auto slope = (high - low) * perTemperatureStep;
        const auto a = 0.5 * slopeJPerK2;
        const auto b = interceptJPerK + productMoles * slope;
        const auto c = productMoles * (low - slope * lowTemperature) - internalEnergyJ;
        // The positive root of a T^2 + b T + c = 0 (c < 0) without the
        // cancellation of (-b + sqrt(b^2 - 4 a c)) / 2a.
        const auto root = -2.0 * c / (b + std::sqrt(std::max(0.0, b * b - 4.0 * a * c)));
        if (root < lowTemperature && i > 0) {
            ceiling = i;
            const auto next = std::min(i - 1, intervalOf(root));
            high = next == i - 1 ? low : energyAt(column, next + 1);
            i = next;
            low = energyAt(column, i);
            continue;
        }
        if (root > lowTemperature + temperatureStepK && i + 1 < ceiling) {
            ++i;
            low = high;
            high = energyAt(column, i + 1);
            continue;
        }
        const auto temperature = std::min(root, frozenTemperatureK);
        const auto w = (temperature - lowTemperature) * perTemperatureStep;
        const auto lowExtra = blend(column, i, &Entry::extraMolesPerMol);
        const auto highExtra = blend(column, i + 1, &Entry::extraMolesPerMol);
        return { temperature, std::max(0.0, lowExtra + w * (highExtra - lowExtra)) };
    }
}

} // namespace enginelab::dissociation
