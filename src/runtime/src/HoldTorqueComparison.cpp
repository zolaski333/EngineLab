#include <enginelab/runtime/HoldTorqueComparison.hpp>

#include <algorithm>
#include <cmath>

namespace enginelab {

void HoldTorqueComparison::Average::add(double torque, double time, double share) noexcept {
    torqueNm += (torque - torqueNm) * share;
    atSeconds += (time - atSeconds) * share;
}

void HoldTorqueComparison::restart() noexcept {
    const auto edits = readout_.editCount;
    *this = {};
    readout_.editCount = edits;
}

void HoldTorqueComparison::edited() noexcept {
    // A torque that had not settled is no reference: the last one stands, and
    // the coming reading compares every edit made since.
    if (readout_.torqueSettled) {
        reference_ = recent_;
        const auto apart = recent_.atSeconds - mean_.atSeconds;
        trendNmPerSecond_ = apart > 0.25 * shortAverageSeconds
            ? (recent_.torqueNm - mean_.torqueNm) / apart : 0.0;
        referenceKnown_ = true;
        gainBeforeNm_ = readout_.totalGainNm;
    }
    ++readout_.editCount;
    readout_.gainKnown = false;
    gainPending_ = referenceKnown_;
    interrupted();
}

void HoldTorqueComparison::interrupted() noexcept {
    settledSeconds_ = 0.0;
    averagedSeconds_ = 0.0;
    readout_.torqueSettled = false;
}

void HoldTorqueComparison::push(double torqueNm, double durationSeconds) noexcept {
    if (!std::isfinite(torqueNm) || !(durationSeconds > 0.0)) return;
    timeSeconds_ += durationSeconds;
    if (settledSeconds_ < settleSeconds) {
        settledSeconds_ += durationSeconds;
        return;
    }
    averagedSeconds_ += durationSeconds;
    const auto share = [&](double horizon) {
        return std::min(1.0, durationSeconds / std::min(averagedSeconds_, horizon));
    };
    mean_.add(torqueNm, timeSeconds_, share(averageSeconds));
    recent_.add(torqueNm, timeSeconds_, share(shortAverageSeconds));
    if (averagedSeconds_ < minimumAverageSeconds) return;
    readout_.torqueSettled = true;
    readout_.torqueNm = recent_.torqueNm;
    if (!gainPending_) return;
    const auto carried = trendDecaySeconds
        * -std::expm1((reference_.atSeconds - mean_.atSeconds) / trendDecaySeconds);
    readout_.gainKnown = true;
    readout_.lastGainNm = mean_.torqueNm - (reference_.torqueNm + trendNmPerSecond_ * carried);
    readout_.totalGainNm = gainBeforeNm_ + readout_.lastGainNm;
    gainPending_ = averagedSeconds_ < averageSeconds;
}

} // namespace enginelab
