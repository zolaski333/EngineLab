#pragma once

#include <vector>

#include <enginelab/foundation/EngineTypes.hpp>

#include <algorithm>
#include <cmath>

namespace enginelab {

struct DrivelineOutput final {
    double engineReactionTorqueNm { 0.0 };
    /** Equivalent crank torque used together with
     * reflectedRotatingInertiaKgM2 by EngineSimulator. While slipping this is
     * the ordinary clutch reaction; while sticking it is the road-side load
     * reflected through the ratio, without counting coupled inertia as load. */
    double engineCouplingTorqueNm { 0.0 };
    double reflectedRotatingInertiaKgM2 { 0.0 };
    double requestedLoad { 0.0 };
    double torqueCutMultiplier { 1.0 };
    int engagedGear { -1 };
    /** The gearbox's ratio (without the final drive); a CVT's moves. */
    double gearboxRatio { 0.0 };
    double clutchPressure { 0.0 };
    double vehicleSpeedMps { 0.0 };
    double vehicleDistanceM { 0.0 };
    double wheelTorqueNm { 0.0 };
    double clutchTorqueNm { 0.0 };
    double clutchSlipRpm { 0.0 };
    /** Fraction of the public frame for which the Karnopp clutch law solved a
     * static-friction constraint rather than kinetic slip. */
    double clutchStickFraction { 0.0 };
    double shiftProgress { 0.0 };
    bool shiftInProgress { false };
    /** A quickshifter upshift: the ignition is cut while the dogs change. */
    bool ignitionCut { false };
    /** An auto-blipper downshift: the throttle opening it commands while the
     * dogs are free, to bring the engine to the new gear's speed. */
    double blipThrottle { 0.0 };
    /** A dual-clutch upshift's torque intervention: the spark retard it
     * asks of the ECU while the oncoming clutch pulls the engine down. */
    double sparkRetardDegrees { 0.0 };
    /** And the share of firings whose injection it asks the ECU to cut. */
    double cylinderCutFraction { 0.0 };
    /** Or that it leave every other firing unlit, fuel kept. */
    bool alternateFiringCut { false };
    double brakePressure { 0.0 };
    double brakeForceN { 0.0 };
    double roadLoadForceN { 0.0 };
    double tireForceN { 0.0 };
    double drivenAxleNormalForceN { 0.0 };
    double longitudinalAccelerationMps2 { 0.0 };
    bool tractionLimited { false };
    double clutchTemperatureC { 22.0 };
    double clutchDissipatedEnergyJoules { 0.0 };
    double clutchPowerLossKw { 0.0 };
    double storedEnergyJoules { 0.0 };
    double energyResidualJoules { 0.0 };
};

/** Energy-coupled clutch, gearbox, driven wheel and vehicle longitudinal model. */
class DrivelineModel final {
public:
    explicit DrivelineModel(const EngineConfig&);
    void requestGear(int gear) noexcept;
    void shiftUp() noexcept;
    void shiftDown() noexcept;
    [[nodiscard]] int requestedGear() const noexcept { return requestedGear_; }
    [[nodiscard]] const TransmissionConfig& transmission() const noexcept { return config_.transmission; }
    /** Whether the driver's clutch pedal reaches the clutch: not on a dual
     * clutch, an automated manual or a CVT, which work their own clutch. */
    [[nodiscard]] bool driverClutchConnected() const noexcept {
        const auto style = config_.transmission.shiftStyle;
        return style != ShiftStyle::dualClutch && style != ShiftStyle::automatedManual && !continuouslyVariable();
    }
    [[nodiscard]] bool continuouslyVariable() const noexcept {
        return config_.transmission.shiftStyle == ShiftStyle::cvt;
    }
    /** The driver's pedal this frame, which an automatic gearbox reads to
     * place its shift points (advanceVehicle sets it). Unset (negative), it
     * reads the engine's throttle. */
    void setDriverThrottle(double throttle) noexcept {
        driverThrottle_ = std::isfinite(throttle) ? std::clamp(throttle, 0.0, 1.0) : -1.0;
    }
    /** Switches the automatic gearbox on or off, live. */
    void setAutomaticShifting(bool automatic) noexcept { config_.transmission.automaticShifting = automatic; }
    [[nodiscard]] bool automaticShifting() const noexcept { return config_.transmission.automaticShifting; }
    /** The engine's rotating inertia after a live change of its geometry. */
    void setEngineInertia(double kgM2) noexcept { engineInertiaKgM2_ = std::max(0.001, kgM2); }
    /** A live change of the gearbox and the vehicle: read at every advance(),
     * the clutch, wheel and vehicle states carry on. False, with nothing
     * changed, for another number of gears. Copies into the existing
     * storage: no allocation. */
    [[nodiscard]] bool replaceVehicle(const TransmissionConfig& transmission, const VehicleConfig& vehicle);
    /** A live edit of the atmosphere: the clutch cools toward the new air
     *  (it kept the one it was built with, audit PH-06). */
    void setAtmosphere(double pressureKpa, double temperatureC) noexcept;
    [[nodiscard]] DrivelineOutput advance(double dtSeconds, const EngineState&, double requestedLoad,
                                          double clutchPedalPressure, double brakePressure) noexcept;
private:
    /** How the shift under way is made (TransmissionConfig::shiftStyle). */
    enum class ShiftAction : std::uint8_t {
        /** The driver's clutch dip and throttle lift, over a timer. */
        timed,
        /** Ignition cut while the dogs change, clutch left in. */
        quickshift,
        /** Dogs free, throttle blipped to the new gear's speed. */
        blip,
        /** The oncoming clutch takes the drive and pulls the engine down. */
        handOver,
        /** The driver holds the clutch out: the gear changes at once, no
         * device acts and the clutch stays where the driver holds it. */
        driverClutch
    };
    [[nodiscard]] ShiftAction chooseShiftAction(double clutchPedal) const noexcept;
    /** A dual-clutch gearbox's own launch clutch, which replaces the pedal:
     * it creeps at idle, engages with the engine's speed up to a launch speed
     * that rises with the throttle, opens before the engine stalls and stays
     * shut once in sync. With launch control fitted (`launchControlRpm`),
     * the brake and the throttle together at a standstill hold it open, and
     * letting the brake go closes it on the launch speed. */
    [[nodiscard]] double dualClutchLaunchPressure(const EngineState&, double brakePressure,
                                                  double dtSeconds) noexcept;
    /** The lowest gear between the request and the engaged one at which the
     * engine lands under its active rev limit (a dual clutch's protection). */
    [[nodiscard]] int protectedDownshiftTarget(const EngineState&) const noexcept;
    [[nodiscard]] double ratioForGear(int gear) const noexcept;
    /** A CVT's ratio range: its first gear ratio (lowest) and its last. */
    [[nodiscard]] double variatorLowestRatio() const noexcept;
    [[nodiscard]] double variatorTallestRatio() const noexcept;
    /** Moves a CVT's variator for this frame (VariatorControl). */
    void advanceVariator(const EngineState&, double clutchPressure, double dtSeconds) noexcept;
    [[nodiscard]] double selectedRatio() const noexcept;
    EngineConfig config_;
    ShiftAction shiftAction_ { ShiftAction::timed };
    // While a blipped downshift frees the dogs, no gear carries the drive.
    bool dogsFree_ { false };
    // The slip the oncoming clutch of a hand-over must take out, captured
    // when it takes the drive.
    double handOverReferenceSlipRadPerSecond_ { 0.0 };
    // The capacity its clutch holds, how far its speeds have met, and whether
    // the shift is under drive: each kept for the whole hand-over.
    double handOverCapacityNm_ { 0.0 };
    double handOverProgress_ { 0.0 };
    bool handOverLoaded_ { false };
    // The dual-clutch launch clutch's pressure, and whether it has closed on
    // a synchronised engine (it then stays shut until the engine nears idle).
    double launchClutchPressure_ { 0.0 };
    bool launchClutchLocked_ { false };
    // Launch control on a gearbox that works its own clutch: from the brake
    // and throttle on the line until the clutch has locked.
    bool launchControlStart_ { false };
    // A CVT's variator ratio (gearbox only, without the final drive).
    double variatorRatio_ { 0.0 };
    /** Overall ratio of each forward gear, for the automatic schedule. */
    std::vector<double> scheduleRatios_;
    // Engine + flywheel rotating inertia, cached so the locked-clutch constraint can
    // share one acceleration between the crank and the driveline.
    double engineInertiaKgM2_ { 0.24 };
    double driverThrottle_ { -1.0 };
    // Time since the last shift began: an automatic gearbox waits before
    // choosing again.
    double secondsSinceShift_ { 1.0e9 };
    // The engine's speed a frame ago and its smoothed rate of climb, rpm/s:
    // an automated manual changes up on the speed it will have when its
    // clutch is open.
    double previousEngineRpm_ { -1.0 };
    double engineRpmRate_ { 0.0 };
    int requestedGear_ { -1 };
    int engagedGear_ { -1 };
    int shiftTargetGear_ { -1 };
    int shiftFromGear_ { -1 };
    double shiftElapsedSeconds_ { 0.0 };
    bool shiftInProgress_ { false };
    // An automated manual's upshift begins with its clutch shut while fuel
    // and spark are cut: the clutch opens only once the engine's own torque
    // has gone (or after automatedTorqueOffLimitSeconds), not on a timer.
    bool automatedTorqueGone_ { true };
    double automatedTorqueOffSeconds_ { 0.0 };
    // Post-timer clutch resynchronisation on a forward upshift: the reference
    // slip captured when the sync-aware torque hold begins (0 while not holding),
    // and the clutch slip carried from the previous advance() so the hold can be
    // decided before this tick's mechanical loop recomputes it.
    double resyncReferenceSlipRpm_ { 0.0 };
    double lastClutchSlipRpm_ { 0.0 };
    double wheelAngularVelocityRadPerSecond_ { 0.0 };
    double vehicleSpeedMps_ { 0.0 };
    double vehicleDistanceM_ { 0.0 };
    double longitudinalAccelerationMps2_ { 0.0 };
    double clutchTemperatureC_ { 22.0 };
    double clutchDissipatedEnergyJoules_ { 0.0 };
    double previousStoredEnergyJoules_ { 0.0 };
    bool energyInitialised_ { false };
};

} // namespace enginelab
