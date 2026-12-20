#pragma once

/**
 * The burned gas's dissociation, read from a table computed offline.
 *
 * Above ~2,000 K the products of a spark engine's charge are not 8 CO2 to
 * 9 H2O: part of them is CO, H2, OH, H, O and NO, which hold energy that a
 * frozen gas would have put into its temperature, and a few more moles. A
 * fuel-air cycle in chemical equilibrium (Heywood, Internal Combustion Engine
 * Fundamentals, section 4.9 and 5.5) loses 1.5-1.6 points of efficiency to it
 * at lambda 1.0-1.1 against the same cycle frozen; the energy comes back as
 * the gas cools on expansion, too late to give all its work, and leaves a
 * hotter exhaust.
 *
 * The table holds, for the simulator's own burned gas (GasCell's product
 * pseudo-species with the nitrogen of its air and any excess oxygen; a
 * residual is the same gas, so it needs no axis of its own), the energy the
 * equilibrium gas holds above the frozen one at the same temperature and
 * density, and the moles it adds, both per mole of products. It was computed
 * with Cantera 3.2.0 on NASA's thermodynamic data
 * (`tools/fuel_air_cycle.py --dissociation-cpp`); nothing in the build needs
 * Cantera. The chemistry is in equilibrium at every instant: no kinetics, so
 * the NO the table counts recombines as the gas cools, as it does in the
 * fuel-air cycle the table is checked against.
 */
namespace enginelab::dissociation {

/** The table's first temperature node, held at zero so nothing cooler pays
 *  for the table. The equilibrium gas holds 0.2-0.6 kJ per mole of products
 *  there (0.1-0.3 % of its energy); zeroing it all moves the ideal cycle by
 *  at most 0.0002 of efficiency, where a 1,400 K floor cost the real-time
 *  loop ~11 % (the exhaust stroke's gas sits between the two). */
inline constexpr double tableFloorK = 1'700.0;

/** One (molar density, excess oxygen) column of the table, its bilinear
 *  weights found once for every temperature read along it. */
struct Column final {
    int densityIndex { 0 };
    int oxygenIndex { 0 };
    double densityWeight { 0.0 };
    double oxygenWeight { 0.0 };
};

/** The energy held (J) and the moles added, per mole of products. */
struct Point final {
    double energyJPerMol { 0.0 };
    double extraMolesPerMol { 0.0 };
};

/** The column for a gas of `molarDensityMolPerM3` (all its moles over its
 *  volume) holding `oxygenPerProductMole` moles of oxygen a mole of products.
 *  Both are clamped to the table's range (4-4,096 mol/m3, read linearly
 *  within each doubling; 0-2 moles of oxygen, lambda ~1 to ~3.7). */
[[nodiscard]] Column columnFor(double molarDensityMolPerM3, double oxygenPerProductMole) noexcept;

/** The table along a column at `temperatureK`, linear in temperature (and
 *  continued along the last interval above 3,600 K); zero at and below the
 *  floor. */
[[nodiscard]] Point at(const Column& column, double temperatureK) noexcept;

/** An equilibrium gas's temperature and the moles its dissociation adds per
 *  mole of products. */
struct Equilibrium final {
    double temperatureK { 0.0 };
    double extraMolesPerMol { 0.0 };
};

/** The temperature at which a gas holding `productMoles` of products and the
 *  heat capacity coefficients `interceptJPerK` and `slopeJPerK2` (its sensible
 *  energy intercept T + slope T^2 / 2) holds `internalEnergyJ` in chemical
 *  equilibrium: the root of intercept T + slope T^2 / 2 + productMoles d(T) =
 *  internalEnergyJ, exact on the table's linear pieces; and the table's extra
 *  moles there. `frozenTemperatureK`, the root without dissociation, bounds it
 *  from above and must be over the floor. */
[[nodiscard]] Equilibrium equilibrium(const Column& column, double interceptJPerK,
    double slopeJPerK2, double productMoles, double internalEnergyJ,
    double frozenTemperatureK) noexcept;

} // namespace enginelab::dissociation
