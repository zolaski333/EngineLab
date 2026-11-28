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

NOT YET RUN (2026-11-28): Cantera is not installed on the reference PC and
installing it waits on the owner. Until it has run and been checked against a
published fuel-air cycle point, the harness's `fuel_air_ceiling` column is NaN.

Usage: python tools/fuel_air_cycle.py [--t1 K] [--p1 bar] [--cpp]
--cpp prints the table as the C++ initialiser EngineLabDynoSweepHarness uses.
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
    gas.TPX = 298.15, ct.one_atm, {FUEL: 1.0, "O2": 12.5}
    h_reactants = gas.enthalpy_mass * 1.0
    mass_reactants = gas.mean_molecular_weight
    gas.TPX = 298.15, ct.one_atm, {"CO2": 8.0, "H2O": 9.0}
    h_products = gas.enthalpy_mass * gas.mean_molecular_weight / mass_reactants
    fuel_mass_fraction = gas.molecular_weights[gas.species_index(FUEL)] / mass_reactants
    return (h_reactants - h_products) / fuel_mass_fraction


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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--t1", type=float, default=350.0)
    parser.add_argument("--p1", type=float, default=1.0)
    parser.add_argument("--cpp", action="store_true")
    args = parser.parse_args()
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
