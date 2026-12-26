#pragma once

#include <enginelab/foundation/EngineTypes.hpp>

namespace enginelab {

/**
 * What an ECU edit does to the torque of an engine the dyno holds at one
 * speed: the mean once the engine has settled on the new tables, against
 * where the torque was going before the edit.
 *
 * A held engine still warms up: for its first half minute its torque falls by
 * up to 0.2 % a second, as much as a small edit does. The trend before the
 * edit is therefore carried on under it, dying out, each edit's gain is frozen soon after
 * it, and the total adds those gains up. Edits made faster than the torque
 * settles are compared together, with the last settled torque.
 */
class HoldTorqueComparison final {
public:
    /** Simulated seconds left to the gas and the knock control after an edit. */
    static constexpr double settleSeconds = 1.0;
    /** The least a torque is averaged over before it is shown, and the most. */
    static constexpr double minimumAverageSeconds = 1.0;
    static constexpr double averageSeconds = 3.0;
    /** The shorter average: with the longer one it gives the trend. */
    static constexpr double shortAverageSeconds = 0.75;
    /** The trend dies out as the engine warms, at this rate: carried on
     *  unchanged it overshot by half (four engines held, journal 2026-12-26). */
    static constexpr double trendDecaySeconds = 4.0;

    /** A new hold, or another speed: nothing to compare with yet. */
    void restart() noexcept;
    /** The ECU runs other tables from here on. */
    void edited() noexcept;
    /** The brake lost the engine: this average starts again. */
    void interrupted() noexcept;
    /** One accepted engine cycle. */
    void push(double torqueNm, double durationSeconds) noexcept;

    [[nodiscard]] const DynoTuningReadout& readout() const noexcept { return readout_; }

private:
    /** A mean torque and the time it stands for: the plain mean until
     *  `horizon`, then one that forgets at that rate. */
    struct Average final {
        double torqueNm { 0.0 };
        double atSeconds { 0.0 };
        void add(double torque, double time, double share) noexcept;
    };

    DynoTuningReadout readout_ {};
    double timeSeconds_ { 0.0 };
    double settledSeconds_ { 0.0 };
    double averagedSeconds_ { 0.0 };
    Average mean_ {};
    Average recent_ {};
    Average reference_ {};
    double trendNmPerSecond_ { 0.0 };
    double gainBeforeNm_ { 0.0 };
    bool referenceKnown_ { false };
    bool gainPending_ { false };
};

} // namespace enginelab
