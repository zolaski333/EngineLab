"""Fuel-air cycle ceiling: the ideal constant-volume cycle on real gas.

Heywood, Internal Combustion Engine Fundamentals, section 5.5: an unburned
mixture of fuel vapour and air compressed isentropically (frozen), burnt at
constant volume to chemical equilibrium, expanded isentropically in
equilibrium back to the initial volume. Its indicated efficiency on the fuel
supplied is the ceiling a spark engine's gross indicated efficiency stays under
at the same compression ratio and mixture.

Thermodynamic data: Cantera's `nasa_gas.yaml` (NASA Glenn coefficients,
McBride, Zehe and Gordon, NASA TP-2002-211556), isooctane as the fuel. No
residual gas, no heat loss, combustion at top dead centre. The initial state
is `--t1` and `--p1` (defaults 350 K, 1 bar).

Also printed: the share of the fuel's heating value the equilibrium products
still hold as chemical energy at the end of expansion (CO, H2, ...), so the
ceiling can be read on the fuel actually burnt: eta / (1 - that share).

Needs Cantera (`pip install cantera`, in a virtual environment: it is not a
dependency of the project). Run 2026-11-28 with Cantera 3.2.0 to fill the
tables in tools/DynoSweepHarness.cpp; not checked against a published
fuel-air cycle table (none was readable).

Usage: python tools/fuel_air_cycle.py [--t1 K] [--p1 bar] [--cpp]
--cpp prints the table as the C++ initialiser EngineLabDynoSweepHarness uses.

--dissociation-cpp prints instead the burned gas's dissociation table that
`src/physics/src/BurnedGasDissociation.cpp` reads (run 2026-12-03, Cantera
3.2.0): the simulator's burned gas (its products, 8 CO2 to 9 H2O an isooctane,
with the nitrogen of their air, 0.21/0.79, and any excess oxygen) taken from
frozen to equilibrium at the same temperature and density. For each
temperature, molar density and excess oxygen per mole of products, the energy
the equilibrium holds above the frozen gas (J per mole of products: what the
dissociated CO, H2, OH, H, O, NO and N store) and the moles it adds (per mole
of products). A residual is the same burned gas, so it needs no axis of its
own.
"""
import argparse

import cantera as ct

FUEL = "C8H18,isooctane"
PRODUCTS = ["CO2", "H2O", "N2", "O2", "CO", "H2", "OH", "H", "O", "NO", "N", "Ar"]
RATIOS = [8.0, 9.0, 10.0, 11.0, 12.0, 13.0, 14.0]
LAMBDAS = [0.80, 0.85, 0.90, 0.95, 1.00, 1.05, 1.10, 1.20, 1.30]


def make_gas():
    species = {s.name: s for s in ct.Species.list_from_file("nasa_gas.yaml")}
    chosen = [species[name] for name in [FUEL] + PRODUCTS]
    return ct.Solution(thermo="ideal-gas", species=chosen)


def mixture(gas, lam):
    # C8H18 + 12.5 O2 -> 8 CO2 + 9 H2O; air O2 0.21, N2 0.78, Ar 0.01 (mole).
    o2 = 12.5 * lam
    return {FUEL: 1.0, "O2": o2, "N2": o2 * 0.78 / 0.21, "Ar": o2 * 0.01 / 0.21}


def heating_value(gas):
    """Lower heating value of the fuel, J/kg, from the same data at 298.15 K."""
    # One kmol of fuel: enthalpies per kmol of mixture times the kmol present.
    gas.TPX = 298.15, ct.one_atm, {FUEL: 1.0, "O2": 12.5}
    h_reactants = gas.enthalpy_mole * 13.5
    gas.TPX = 298.15, ct.one_atm, {"CO2": 8.0, "H2O": 9.0}
    h_products = gas.enthalpy_mole * 17.0
    return (h_reactants - h_products) / gas.molecular_weights[gas.species_index(FUEL)]


def chemical_energy_left(gas, lhv):
    """Chemical energy still in the gas (per kg of mixture), J/kg: what
    burning its CO and H2 to CO2 and H2O at 298.15 K would release."""
    x = dict(zip(gas.species_names, gas.X))
    co, h2 = x.get("CO", 0.0), x.get("H2", 0.0)
    fuel = x.get(FUEL, 0.0)
    # Molar heats of reaction from the same data set.
    def reaction_heat(reactants, products):
        probe = make_gas.cache
        probe.TPX = 298.15, ct.one_atm, reactants
        h_r = probe.enthalpy_mole * sum(reactants.values())
        probe.TPX = 298.15, ct.one_atm, products
        h_p = probe.enthalpy_mole * sum(products.values())
        return h_r - h_p
    q_co = reaction_heat({"CO": 1.0, "O2": 0.5}, {"CO2": 1.0})
    q_h2 = reaction_heat({"H2": 1.0, "O2": 0.5}, {"H2O": 1.0})
    w_fuel = gas.molecular_weights[gas.species_index(FUEL)]
    per_mole = co * q_co + h2 * q_h2 + fuel * lhv * w_fuel
    return per_mole / gas.mean_molecular_weight


def cycle(gas, rc, lam, t1, p1, lhv):
    gas.TPX = t1, p1, mixture(gas, lam)
    fuel_mass_fraction = gas.Y[gas.species_index(FUEL)]
    u1, s1, v1 = gas.int_energy_mass, gas.entropy_mass, gas.volume_mass
    gas.SV = s1, v1 / rc                      # frozen isentropic compression
    gas.equilibrate("UV")                     # constant-volume combustion
    s3 = gas.entropy_mass
    gas.SV = s3, v1                           # isentropic expansion ...
    gas.equilibrate("SV")                     # ... in equilibrium
    u4 = gas.int_energy_mass
    # Compression work u2 - u1, expansion work u3 - u4, u3 = u2 (adiabatic
    # at constant volume, chemical energy inside u): net u1 - u4.
    efficiency = (u1 - u4) / (fuel_mass_fraction * lhv)
    left = chemical_energy_left(gas, lhv) / (fuel_mass_fraction * lhv)
    return efficiency, left


# The dissociation table's axes. Temperature: the first row is held at zero,
# so nothing at or below it pays for the table. At 1,700 K the equilibrium
# holds 0.2-0.6 kJ per mole of products (0.1-0.3 % of the gas's energy), and
# zeroing everything under it moves the ideal cycle by at most 0.0002 of
# efficiency (rc 11.5 lambda 1.0, rc 8.7 lambda 1.1, rc 12.5 lambda 1.3; a
# 1,400 K floor cost the real-time loop ~11 %, most of it in the exhaust
# stroke's 1,400-1,700 K gas). Molar density (mol/m3, the cell's whole gas),
# doubling from 4 to 4,096 (an open exhaust valve to 400 bar at 2,500 K),
# read linearly within each doubling. Excess oxygen per mole of products r,
# uniform in s = r / (r + 0.5) from 0 to 0.8 (r 0 to 2, lambda 1 to ~3.7).
DISSOCIATION_T0 = 1700.0
DISSOCIATION_DT = 50.0
DISSOCIATION_NT = 39
DISSOCIATION_RHO0 = 4.0
DISSOCIATION_NRHO = 11
DISSOCIATION_NS = 9
DISSOCIATION_DS = 0.1
# The simulator's burned gas: GasCell's product pseudo-species and its air.
PRODUCTS_PER_FUEL = 17.0
OXYGEN_PER_FUEL = 12.5
INERT_PER_OXYGEN = 0.79 / 0.21


def burned_gas(excess_oxygen_per_product):
    """Frozen burned gas per 17 moles of products, and its total moles."""
    o2 = PRODUCTS_PER_FUEL * excess_oxygen_per_product
    n2 = (OXYGEN_PER_FUEL + o2) * INERT_PER_OXYGEN
    return {"CO2": 8.0, "H2O": 9.0, "O2": o2, "N2": n2}, PRODUCTS_PER_FUEL + o2 + n2


def dissociation(gas, temperature, molar_density, excess_oxygen_per_product):
    """(energy J/mol of products, extra moles per mole of products) the
    equilibrium holds against the frozen gas at the same T and density."""
    composition, moles = burned_gas(excess_oxygen_per_product)
    gas.TPX = temperature, ct.one_atm, composition
    frozen_molar_mass = gas.mean_molecular_weight  # kg/kmol
    gas.TDX = temperature, molar_density * frozen_molar_mass / 1000.0, composition
    frozen_energy = gas.int_energy_mass
    gas.equilibrate("TV")
    product_mass = frozen_molar_mass * moles / PRODUCTS_PER_FUEL / 1000.0  # kg/mol
    energy = (gas.int_energy_mass - frozen_energy) * product_mass
    extra = (frozen_molar_mass / gas.mean_molecular_weight - 1.0) * moles / PRODUCTS_PER_FUEL
    return energy, extra


def dissociation_table():
    species = {s.name: s for s in ct.Species.list_from_file("nasa_gas.yaml")}
    gas = ct.Solution(thermo="ideal-gas", species=[species[n] for n in PRODUCTS if n != "Ar"])
    table = []
    for i in range(DISSOCIATION_NT):
        temperature = DISSOCIATION_T0 + DISSOCIATION_DT * i
        plane = []
        for j in range(DISSOCIATION_NRHO):
            density = DISSOCIATION_RHO0 * 2.0 ** j
            row = []
            for k in range(DISSOCIATION_NS):
                s = DISSOCIATION_DS * k
                r = 0.5 * s / (1.0 - s)
                row.append((0.0, 0.0) if i == 0 else dissociation(gas, temperature, density, r))
            plane.append(row)
        table.append(plane)
    return table


def print_dissociation_cpp():
    table = dissociation_table()
    print(f"// tools/fuel_air_cycle.py --dissociation-cpp (Cantera {ct.__version__}, nasa_gas.yaml):")
    print(f"// [T {DISSOCIATION_T0:g} K + {DISSOCIATION_DT:g} i][density {DISSOCIATION_RHO0:g} x 2^j mol/m3]"
          f"[s = {DISSOCIATION_DS:g} k], {{J per mol of products, extra mol per mol of products}}")
    for i, plane in enumerate(table):
        print(f"    // T {DISSOCIATION_T0 + DISSOCIATION_DT * i:g} K")
        for row in plane:
            print("    " + " ".join(f"{{{e:.6g}, {x:.6g}}}," for e, x in row))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--t1", type=float, default=350.0)
    parser.add_argument("--p1", type=float, default=1.0)
    parser.add_argument("--cpp", action="store_true")
    parser.add_argument("--dissociation-cpp", action="store_true")
    args = parser.parse_args()
    if args.dissociation_cpp:
        print_dissociation_cpp()
        return
    gas = make_gas()
    make_gas.cache = make_gas()
    lhv = heating_value(gas)
    rows = []
    for rc in RATIOS:
        row = []
        for lam in LAMBDAS:
            row.append(cycle(gas, rc, lam, args.t1, args.p1 * 1.0e5, lhv))
        rows.append(row)
    if args.cpp:
        print(f"// tools/fuel_air_cycle.py --t1 {args.t1:g} --p1 {args.p1:g}: isooctane LHV "
              f"{lhv / 1e6:.3f} MJ/kg; rows rc {RATIOS}, columns lambda {LAMBDAS}")
        for name, index in (("efficiency", 0), ("chemical energy left", 1)):
            print(f"// {name}")
            for rc, row in zip(RATIOS, rows):
                print("    { " + ", ".join(f"{cell[index]:.4f}" for cell in row) + " },  // rc "
                      + f"{rc:g}")
        return
    print(f"isooctane LHV {lhv / 1e6:.3f} MJ/kg, T1 {args.t1:g} K, p1 {args.p1:g} bar")
    print("rc," + ",".join(f"eta@{l:g}" for l in LAMBDAS) + "," + ",".join(f"left@{l:g}" for l in LAMBDAS))
    for rc, row in zip(RATIOS, rows):
        print(f"{rc:g}," + ",".join(f"{c[0]:.4f}" for c in row) + "," + ",".join(f"{c[1]:.4f}" for c in row))


if __name__ == "__main__":
    main()
