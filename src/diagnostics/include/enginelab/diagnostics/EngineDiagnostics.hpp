#pragma once
#include <enginelab/foundation/EngineTypes.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
namespace enginelab {
enum class DiagnosticSeverity : std::uint8_t { information, warning, critical };
struct Diagnostic final { DiagnosticSeverity severity; std::string code; std::string message; };
class EngineDiagnostics final {
public:
    /** Runs outside the audio callback and may allocate diagnostic text.
        What holds this frame, most severe first. */
    [[nodiscard]] std::vector<Diagnostic> evaluate(const EngineConfig&, const EngineState&) const;
};

/**
 * What the dashboard shows of EngineDiagnostics::evaluate(): a reading that
 * holds a moment, not every frame's. A diagnostic appears once it has held
 * `onsetSeconds` of simulated time and goes `releaseSeconds` after it last
 * held; one that damages the engine now (`mechanical.*` but wear and piston
 * speed, a burnt clutch) appears at once. Owner 2026-11-27: the status bar
 * showed a fault on most engines that were running well, as a tip-in's lean
 * cycle or one frame at the limiter lit it.
 */
class DiagnosticFilter final {
public:
    static constexpr double onsetSeconds = 1.0;
    static constexpr double releaseSeconds = 1.0;
    /** `evaluated` this frame at simulated time `timeSeconds`; returns what to
        show, most severe first. Time running backwards (a new engine)
        starts over. */
    [[nodiscard]] std::vector<Diagnostic> update(std::vector<Diagnostic> evaluated, double timeSeconds);
    void reset() { held_.clear(); }

private:
    struct Held final {
        Diagnostic diagnostic;
        double firstSeconds { 0.0 };
        double lastSeconds { 0.0 };
    };
    std::unordered_map<std::string, Held> held_;
    double lastTimeSeconds_ { 0.0 };
};
} // namespace enginelab
