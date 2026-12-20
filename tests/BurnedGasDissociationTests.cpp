// The burned gas in chemical equilibrium (BurnedGasDissociation) against the
// fuel-air cycle Cantera computes on the same data (tools/fuel_air_cycle.py).
//
// The ideal constant-volume cycle on one GasCell: a stoichiometric isooctane
// charge at 350 K and 1 bar compressed in one exact step, burnt completely at
// top dead centre (LHV 44.65 MJ/kg, the data's own), expanded to bottom dead
// centre in 1.5 deg crank steps (rod ratio 3.5). Run frozen and in
// equilibrium, the efficiency each gives on the fuel's heat. Cantera 3.2.0
// (2026-12-03) loses to dissociation, frozen to equilibrium: 0.4966 -> 0.4807
// at rc 11.5 lambda 1.0 (0.0159), 0.4612 -> 0.4515 at rc 8.7 lambda 1.1
// (0.0097). The simulator's own frozen laws sit 0.5-0.6 points under
// Cantera's frozen cycle (their linear heat capacities); what this checks is
// the loss dissociation adds, and the hotter end of expansion it leaves.
#include <enginelab/physics/BurnedGasDissociation.hpp>
#include <enginelab/physics/ConservativeGasSystem.hpp>

#include <cmath>
#include <iostream>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct CycleResult final {
    double efficiency {};
    double peakTemperatureK {};
    double peakPressureKpa {};
    double endTemperatureK {};
};

double chamberVolumeLitres(double clearance, double swept, double crankDegrees) {
    constexpr double rodRatio = 3.5;
    const auto theta = crankDegrees * std::numbers::pi / 180.0;
    const auto travel = 1.0 - std::cos(theta) + rodRatio
        - std::sqrt(rodRatio * rodRatio - std::sin(theta) * std::sin(theta));
    return clearance + 0.5 * swept * travel;
}

CycleResult fuelAirCycle(double compressionRatio, double lambda, bool dissociation) {
    constexpr double lowerHeatingValue = 44.65e6;
    constexpr double initialVolumeLitres = 0.5;
    enginelab::GasCell cell;
    cell.setBurnedGasDissociation(dissociation);
    const auto oxygen = 12.5 * lambda;
    cell.initialise(100.0, initialVolumeLitres, 350.0,
        { oxygen, oxygen * 0.79 / 0.21, 1.0, 0.0 });
    const auto initialEnergy = cell.internalEnergyJoules();
    const auto clearance = initialVolumeLitres / compressionRatio;
    cell.setVolumeAdiabatic(clearance);
    const auto reaction = enginelab::ConservativeGasSystem::reactFuelMoles(
        cell, cell.mixture().fuelMoles, 1.0, lowerHeatingValue);
    CycleResult result;
    result.peakTemperatureK = cell.temperatureK();
    result.peakPressureKpa = cell.pressureKpa();
    for (int step = 1; step <= 120; ++step)
        cell.setVolumeAdiabatic(chamberVolumeLitres(clearance,
            initialVolumeLitres - clearance, 1.5 * step));
    result.endTemperatureK = cell.temperatureK();
    result.efficiency = (reaction.releasedEnergyJoules
        - (cell.internalEnergyJoules() - initialEnergy)) / reaction.releasedEnergyJoules;
    return result;
}

std::string describe(double rc, double lambda, const CycleResult& frozen,
                     const CycleResult& equilibrium) {
    std::ostringstream text;
    text << "rc " << rc << " lambda " << lambda << ": efficiency " << frozen.efficiency
         << " -> " << equilibrium.efficiency << ", peak " << frozen.peakTemperatureK
         << " -> " << equilibrium.peakTemperatureK << " K, end " << frozen.endTemperatureK
         << " -> " << equilibrium.endTemperatureK << " K";
    return text.str();
}

void checkCycle(double rc, double lambda, double canteraLoss) {
    const auto frozen = fuelAirCycle(rc, lambda, false);
    const auto equilibrium = fuelAirCycle(rc, lambda, true);
    const auto text = describe(rc, lambda, frozen, equilibrium);
    std::cout << text << '\n';
    const auto loss = frozen.efficiency - equilibrium.efficiency;
    require(std::abs(loss - canteraLoss) < 0.0025,
        "dissociation must cost the fuel-air cycle what Cantera's equilibrium does ("
            + std::to_string(canteraLoss) + "): " + text);
    require(frozen.peakTemperatureK - equilibrium.peakTemperatureK > 150.0,
        "the dissociated charge must burn cooler at top dead centre: " + text);
    require(equilibrium.peakPressureKpa < frozen.peakPressureKpa,
        "the dissociated charge must burn to a lower pressure: " + text);
    require(equilibrium.endTemperatureK - frozen.endTemperatureK > 10.0,
        "the recombined gas must leave expansion hotter: " + text);
}

} // namespace

int main() {
    try {
        checkCycle(11.5, 1.0, 0.0159);
        checkCycle(8.7, 1.1, 0.0097);

        // Energy and temperature are each other's inverse in equilibrium.
        enginelab::GasCell hot;
        hot.setBurnedGasDissociation(true);
        hot.initialise(6'000.0, 0.05, 2'700.0, { 0.0, 1.0, 0.0, 0.35 });
        const auto temperature = hot.temperatureK();
        require(std::abs(temperature - 2'700.0) < 1.0e-6,
            "the equilibrium temperature must invert the equilibrium energy");
        require(std::abs(hot.internalEnergyAtTemperatureJ(temperature)
                    - hot.internalEnergyJoules()) < 1.0e-9 * hot.internalEnergyJoules(),
            "the equilibrium energy must invert the equilibrium temperature");

        // Below the table's floor a dissociating cell is the frozen gas.
        enginelab::GasCell frozenCool;
        enginelab::GasCell dissociatingCool;
        dissociatingCool.setBurnedGasDissociation(true);
        for (auto* cell : { &frozenCool, &dissociatingCool })
            cell->initialise(400.0, 0.4, 1'650.0, { 0.02, 0.7, 0.0, 0.25 });
        frozenCool.setVolumeAdiabatic(0.5);
        dissociatingCool.setVolumeAdiabatic(0.5);
        require(frozenCool.temperatureK() == dissociatingCool.temperatureK()
                && frozenCool.pressureKpa() == dissociatingCool.pressureKpa()
                && frozenCool.internalEnergyJoules() == dissociatingCool.internalEnergyJoules(),
            "under 1,700 K the dissociating gas must be the frozen one bit for bit");

        std::cout << "PASS: burned gas dissociation against the equilibrium fuel-air cycle\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
