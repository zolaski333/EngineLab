#pragma once

namespace enginelab {

/** What a continuously variable transmission's variator reads. */
struct VariatorInput final {
    /** The driver's pedal (0-1). */
    double driverThrottle { 0.0 };
    /** The variator's output shaft speed (wheel speed x final drive). */
    double outputRadPerSecond { 0.0 };
    /** The variator's ratio range: the lowest (largest) and the tallest. */
    double lowestRatio { 2.5 };
    double tallestRatio { 0.4 };
    /** The ratio it holds now. */
    double currentRatio { 2.5 };
    double idleRpm { 800.0 };
    /** The active rev limit (the ECU tuner's, else the authored one). */
    double revLimitRpm { 6'500.0 };
    /** The speed a centrifugal clutch is fully shut at; 0 for a wet start
     * clutch. A scooter's variator never holds the engine below it. */
    double centrifugalLockRpm { 0.0 };
    /** A car's: the speeds held foot-light and flat out; 0: placed from the
     * idle and the rev limit. */
    double cruiseRpm { 0.0 };
    double fullThrottleRpm { 0.0 };
    /** A scooter's: its speed is its rollers' and its spring's. */
    bool rollerWeights { false };
    /** Each of its six rollers, grams; 0: what holds 0.85 x the rev limit. */
    double rollerMassGrams { 0.0 };
    double springForceRatio { 1.0 };
    double displacementLitres { 0.125 };
    /** Whether the start clutch carries the drive without slipping: until it
     * does, the variator stays at (or returns to) its lowest ratio. */
    bool coupled { false };
};

/** A belt variator's ratio and a scooter's centrifugal clutch.
 *
 * A car's (hydraulic) holds the engine at a speed scheduled from the pedal:
 * low and economical foot-light, near peak power flat out. A scooter's is
 * set by its parts: the rollers' centrifugal force pushes the belt out,
 * against the rear spring and the torque cam, so the speed it holds goes as
 * the root of the spring over the rollers' mass, and the cam (more torque,
 * more squeeze) leaves it near three quarters of its full-throttle speed
 * foot-light: a scooter revs where a car hums. The belt's force scales with
 * the displacement (15 N per cc on six rollers), which puts a 50 cc's rollers
 * near 7 g and a 125 cc's near 11 g: the order of the parts sold, not a
 * measured unit's. The ratio moves at a bounded rate (the full range in
 * 1.5 s, not measured). */
class VariatorControl final {
public:
    /** The engine speed the variator aims for at this pedal. */
    [[nodiscard]] static double targetEngineRpm(const VariatorInput&) noexcept;
    /** The speed a scooter's rollers of this mass hold flat out. */
    [[nodiscard]] static double rollerWeightRpm(double rollerMassGrams, double springForceRatio,
                                                double displacementLitres) noexcept;
    /** The rollers' mass that holds this speed flat out, with the spring
     * fitted. */
    [[nodiscard]] static double rollerMassGramsFor(double fullThrottleRpm, double displacementLitres) noexcept;
    /** The ratio after dtSeconds. */
    [[nodiscard]] static double nextRatio(const VariatorInput&, double dtSeconds) noexcept;
    /** A centrifugal clutch's share of its capacity (0-1): its shoes touch
     * the drum at engageRpm (0: 1.7 x idle) and it is fully shut at
     * centrifugalLockRpm(). */
    [[nodiscard]] static double centrifugalClutchPressure(double engineRpm, double engageRpm,
                                                         double idleRpm) noexcept;
    [[nodiscard]] static double centrifugalEngageRpm(double engageRpm, double idleRpm) noexcept;
    [[nodiscard]] static double centrifugalLockRpm(double engageRpm, double idleRpm) noexcept;
};

} // namespace enginelab
