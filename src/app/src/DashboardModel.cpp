#include <enginelab/app/DashboardModel.hpp>

#include <enginelab/app/Theme.hpp>
#include <algorithm>
#include <cmath>

namespace enginelab {

void TelemetryRing::push(const EngineState& state) noexcept {
    samples_[write_] = state;
    write_ = (write_ + 1) % capacity;
    count_ = std::min(count_ + 1, capacity);
}

const EngineState& TelemetryRing::at(std::size_t index) const noexcept {
    return samples_[(write_ + capacity - count_ + index) % capacity];
}

const DynoCurvePresentation* DashboardModel::presentationFor(std::uint64_t runId) const {
    const auto found = presentations.find(runId);
    return found != presentations.end() ? &found->second : nullptr;
}

const DynoRun* DashboardModel::selectedArchivedRun() const {
    return selectedRun >= 0 && selectedRun < static_cast<int>(archivedRuns.size())
        ? &archivedRuns[static_cast<std::size_t>(selectedRun)] : nullptr;
}

namespace ui {

const char* runningStateName(RunningState state) noexcept {
    switch (state) {
    case RunningState::stopped: return "STOPPED";
    case RunningState::cranking: return "CRANKING";
    case RunningState::idling: return "IDLING";
    case RunningState::running: return "RUNNING";
    case RunningState::unstable: return "UNSTABLE";
    case RunningState::knocking: return "KNOCKING";
    case RunningState::overheating: return "OVERHEATING";
    case RunningState::damaged: return "DAMAGED";
    case RunningState::destroyed: return "DESTROYED";
    }
    return "UNKNOWN";
}

const char* layoutName(EngineLayout layout) noexcept {
    switch (layout) {
    case EngineLayout::inlineLayout: return "INLINE";
    case EngineLayout::vLayout: return "V";
    case EngineLayout::flat: return "FLAT";
    case EngineLayout::radial: return "RADIAL";
    case EngineLayout::custom: return "CUSTOM";
    }
    return "CUSTOM";
}

juce::String layoutSummary(const EngineConfig& config) {
    const auto dot = juce::String::fromUTF8("  \xc2\xb7  ");
    // A rotary's "cylinders" are its rotors' faces: a 13B read
    // "INLINE  ·  6 cyl" (screen tour 2026-12-11).
    if (config.cycle == EngineCycle::rotary) {
        const auto rotors = static_cast<int>(config.rotary.rotorCount);
        return "ROTARY" + dot + juce::String(rotors) + (rotors == 1 ? " rotor" : " rotors");
    }
    return juce::String(layoutName(config.layout)) + dot + juce::String(static_cast<int>(config.cylinders.size()))
        + " cyl";
}

juce::String fuelSystemSummary(const EngineConfig& config) {
    if (!config.intakePaths.empty()
        && std::all_of(config.intakePaths.begin(), config.intakePaths.end(),
                       [](const IntakePathConfig& path) { return path.geometry.carburettor.enabled; }))
        return "Carburettors";
    return juce::String(config.injection.mode == InjectionMode::direct ? "Direct" : "Port")
        + juce::String::fromUTF8("  \xc2\xb7  ") + juce::String(static_cast<int>(config.cylinders.size()))
        + " injectors";
}

juce::String gearName(int gear, bool continuouslyVariable) {
    if (gear == -2) return "R";
    if (gear == -1) return "N";
    if (continuouslyVariable) return "D";
    return juce::String(gear + 1);
}

const char* dynoModeToken(DynoMode mode) noexcept {
    switch (mode) {
    case DynoMode::steppedCalibration: return "stepped_calibration";
    case DynoMode::continuousRamp: return "continuous_ramp";
    case DynoMode::hold: return "hold";
    }
    return "unknown";
}

const char* dynoStatusToken(DynoRunStatus status) noexcept {
    switch (status) {
    case DynoRunStatus::idle: return "idle";
    case DynoRunStatus::running: return "running";
    case DynoRunStatus::completed: return "completed";
    case DynoRunStatus::cancelled: return "cancelled";
    case DynoRunStatus::timedOut: return "timed_out";
    case DynoRunStatus::invalid: return "invalid";
    }
    return "unknown";
}

const char* dynoStatusLabel(DynoRunStatus status) noexcept {
    switch (status) {
    case DynoRunStatus::idle: return "IDLE";
    case DynoRunStatus::running: return "RUNNING";
    case DynoRunStatus::completed: return "COMPLETED";
    case DynoRunStatus::cancelled: return "CANCELLED";
    case DynoRunStatus::timedOut: return "TIMEOUT";
    case DynoRunStatus::invalid: return "INVALID";
    }
    return "UNKNOWN";
}

const char* dynoStopReasonToken(DynoStopReason reason) noexcept {
    switch (reason) {
    case DynoStopReason::none: return "none";
    case DynoStopReason::sweepCeilingReached: return "sweep_ceiling_reached";
    case DynoStopReason::operatorFinished: return "operator_finished";
    case DynoStopReason::operatorCancelled: return "operator_cancelled";
    case DynoStopReason::startupTimeout: return "startup_timeout";
    case DynoStopReason::acquisitionTimeout: return "acquisition_timeout";
    case DynoStopReason::runtimeStopped: return "runtime_stopped";
    case DynoStopReason::engineReconfigured: return "engine_reconfigured";
    case DynoStopReason::insufficientValidData: return "insufficient_valid_data";
    case DynoStopReason::controllerFailure: return "controller_failure";
    }
    return "unknown";
}

juce::String groupedInteger(double value) {
    const auto rounded = static_cast<long long>(std::llround(value));
    auto digits = juce::String(std::llabs(rounded));
    juce::String grouped;
    const auto thinSpace = utf8("\xe2\x80\x89");
    for (int index = 0; index < digits.length(); ++index) {
        if (index != 0 && (digits.length() - index) % 3 == 0) grouped << thinSpace;
        grouped << digits[index];
    }
    return rounded < 0 ? "-" + grouped : grouped;
}

HeldTorqueText heldTorqueText(const EngineState& state, const UnitFormat& units) {
    HeldTorqueText text;
    if (!state.dynoActive || state.dynoMode != DynoMode::hold) return text;
    const auto& tuning = state.dynoTuning;
    const auto separator = utf8(" \xc2\xb7 ");
    text.line = groupedInteger(state.dynoTargetRpm) + " rpm held" + separator;
    const auto signedTorque = [&units](double torqueNm) {
        const auto value = units.value(units::Quantity::torque, torqueNm, 1);
        return value.startsWithChar('-') ? utf8("\xe2\x88\x92") + value.substring(1)
                                         : (value.containsAnyOf("123456789") ? "+" : "") + value;
    };
    if (!tuning.torqueSettled) {
        text.line << (tuning.editCount == 0 ? "measuring the torque" : "measuring the edit");
        return text;
    }
    text.line << units.text(units::Quantity::torque, tuning.torqueNm, 1);
    if (!tuning.gainKnown) return text;
    text.lastGain = signedTorque(tuning.lastGainNm) + " " + units.symbol(units::Quantity::torque);
    text.line << separator << "last edit " << signedTorque(tuning.lastGainNm);
    if (std::abs(tuning.totalGainNm - tuning.lastGainNm) >= 0.05)
        text.line << separator << "all edits " << signedTorque(tuning.totalGainNm);
    // Less than the held torque itself wanders is neither.
    constexpr double wanderShare = 0.002;
    if (std::abs(tuning.lastGainNm) >= wanderShare * std::abs(tuning.torqueNm))
        text.direction = tuning.lastGainNm > 0.0 ? 1 : -1;
    return text;
}

bool dynoTakesEdits(const EngineState& state, bool holdRequested) noexcept {
    return state.dynoActive ? state.dynoMode == DynoMode::hold : holdRequested;
}

juce::String engineSpecLine(const EngineConfig& config) {
    const auto separator = utf8("  \xc2\xb7  ");
    const auto inductionAndFuel = [&config, &separator] {
        juce::String tail;
        if (config.forcedInduction.enabled)
            tail << separator << (config.forcedInduction.type == ForcedInductionType::turbocharger
                                      ? "turbo" : "supercharged");
        if (config.fuel == FuelType::diesel) tail << separator << "diesel";
        return tail;
    };
    // A rotary's "cylinders" are its rotors' faces, three a rotor, with an
    // equivalent bore and stroke: the plate counts rotors and gives the
    // displacement as the designer does (rotors x one face's swept volume).
    if (config.cycle == EngineCycle::rotary) {
        const auto rotors = static_cast<int>(config.rotary.rotorCount);
        return utf8("Rotary, ") + juce::String(rotors) + (rotors == 1 ? " rotor" : " rotors") + separator
            + groupedInteger(rotors * rotaryFaceDisplacementLitres(config.rotary) * 1'000.0) + utf8(" cm\xc2\xb3")
            + inductionAndFuel();
    }
    const auto count = static_cast<int>(config.cylinders.size());
    juce::String layout;
    switch (config.layout) {
    case EngineLayout::inlineLayout:
        layout = count == 1 ? juce::String("Single") : (count == 2 ? juce::String("Parallel twin")
                                                                  : "Inline-" + juce::String(count));
        break;
    case EngineLayout::vLayout: {
        layout = "V" + juce::String(count);
        if (config.banks.size() >= 2) {
            const auto included = std::abs(config.banks[1].angleDegrees - config.banks[0].angleDegrees);
            if (included > 0.5) layout << " " << fixed(included, 0) << utf8("\xc2\xb0");
        }
        break;
    }
    case EngineLayout::flat: layout = "Flat-" + juce::String(count); break;
    case EngineLayout::radial: layout = "Radial-" + juce::String(count); break;
    case EngineLayout::custom: layout = juce::String(count) + "-cylinder"; break;
    }
    auto line = layout + separator
        + groupedInteger(engineDisplacementLitres(config) * 1'000.0) + utf8(" cm\xc2\xb3");
    if (!config.cylinders.empty()) {
        const auto& first = config.cylinders.front();
        line << separator << juce::String(first.boreMm, first.boreMm == std::round(first.boreMm) ? 0 : 1)
             << utf8(" \xc3\x97 ")
             << juce::String(first.strokeMm, first.strokeMm == std::round(first.strokeMm) ? 0 : 1)
             << " mm";
    }
    return line + inductionAndFuel();
}

} // namespace ui
} // namespace enginelab
