#include <enginelab/physics/BurnedGasDissociation.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace enginelab::dissociation {
namespace {

// The axes `tools/fuel_air_cycle.py` wrote the table on.
constexpr double temperatureStepK = 50.0;
constexpr int temperatureNodes = 45;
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

[[nodiscard]] Point node(const Column& column, int temperatureIndex) noexcept {
    const auto base = static_cast<std::size_t>(
        (temperatureIndex * densityNodes + column.densityIndex) * oxygenNodes + column.oxygenIndex);
    const auto& e00 = table[base];
    const auto& e01 = table[base + 1];
    const auto& e10 = table[base + oxygenNodes];
    const auto& e11 = table[base + oxygenNodes + 1];
    const auto wy = column.densityWeight;
    const auto ws = column.oxygenWeight;
    const auto blend = [&](double Entry::*member) noexcept {
        const auto low = (1.0 - ws) * e00.*member + ws * e01.*member;
        const auto high = (1.0 - ws) * e10.*member + ws * e11.*member;
        return (1.0 - wy) * low + wy * high;
    };
    return { blend(&Entry::energyJPerMol), blend(&Entry::extraMolesPerMol) };
}

} // namespace

Column columnFor(double molarDensityMolPerM3, double oxygenPerProductMole) noexcept {
    Column column;
    const auto density = std::isfinite(molarDensityMolPerM3)
        ? std::max(molarDensityMolPerM3, firstDensityMolPerM3) : firstDensityMolPerM3;
    const auto y = std::min(std::log2(density / firstDensityMolPerM3),
        static_cast<double>(densityNodes - 1));
    column.densityIndex = std::min(static_cast<int>(y), densityNodes - 2);
    column.densityWeight = y - column.densityIndex;
    const auto r = std::isfinite(oxygenPerProductMole) ? std::max(0.0, oxygenPerProductMole) : 0.0;
    const auto s = std::min(r / (r + 0.5), oxygenStep * (oxygenNodes - 1)) / oxygenStep;
    column.oxygenIndex = std::min(static_cast<int>(s), oxygenNodes - 2);
    column.oxygenWeight = s - column.oxygenIndex;
    return column;
}

Point at(const Column& column, double temperatureK) noexcept {
    if (!(temperatureK > tableFloorK)) return {};
    const auto x = (temperatureK - tableFloorK) / temperatureStepK;
    const auto i = std::min(static_cast<int>(x), temperatureNodes - 2);
    const auto w = x - i;
    const auto low = node(column, i);
    const auto high = node(column, i + 1);
    return { low.energyJPerMol + w * (high.energyJPerMol - low.energyJPerMol),
             low.extraMolesPerMol + w * (high.extraMolesPerMol - low.extraMolesPerMol) };
}

double equilibriumTemperatureK(const Column& column, double interceptJPerK, double slopeJPerK2,
                               double productMoles, double internalEnergyJ,
                               double frozenTemperatureK) noexcept {
    // f(T) = a T + b T^2 / 2 + n d(T) - U rises with T (d does), and d >= 0,
    // so the root lies at or below the frozen one. On the table's interval i,
    // d = d_i + s (T - T_i): f is a quadratic there with one positive root.
    // Start in the frozen root's interval and walk down until the root falls
    // inside the interval tried; d is zero at the floor, so it stops there.
    auto i = std::clamp(static_cast<int>((frozenTemperatureK - tableFloorK) / temperatureStepK),
        0, temperatureNodes - 2);
    auto high = node(column, i + 1);
    for (;;) {
        const auto low = node(column, i);
        const auto lowTemperature = tableFloorK + temperatureStepK * i;
        const auto slope = (high.energyJPerMol - low.energyJPerMol) / temperatureStepK;
        const auto a = 0.5 * slopeJPerK2;
        const auto b = interceptJPerK + productMoles * slope;
        const auto c = productMoles * (low.energyJPerMol - slope * lowTemperature) - internalEnergyJ;
        // The positive root of a T^2 + b T + c = 0 (c < 0) without the
        // cancellation of (-b + sqrt(b^2 - 4 a c)) / 2a.
        const auto root = -2.0 * c / (b + std::sqrt(std::max(0.0, b * b - 4.0 * a * c)));
        if (root >= lowTemperature || i == 0) return std::min(root, frozenTemperatureK);
        high = low;
        --i;
    }
}

} // namespace enginelab::dissociation
