#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/ecu/SimpleEcuModel.hpp>
#include <enginelab/events/FourStrokeEventGenerator.hpp>
#include <enginelab/exhaust/ExhaustComponentResize.hpp>
#include <enginelab/exhaust/ExhaustGraph.hpp>
#include <enginelab/exhaust/ExhaustPathTopologyEditor.hpp>
#include <enginelab/exhaust/LegacyExhaustNetwork.hpp>
#include <enginelab/foundation/CylinderResize.hpp>
#include <enginelab/gasdynamics/ExhaustNetworkLayout.hpp>
#include <enginelab/foundation/TurboSizing.hpp>
#include <enginelab/foundation/TwoStrokePorts.hpp>
#include <enginelab/foundation/ValveSizing.hpp>
#include <enginelab/physics/SimplifiedGasolinePhysics.hpp>
#include <enginelab/render/CrankClock.hpp>
#include <enginelab/render/EngineModel3D.hpp>
#include <enginelab/render/GasFieldView.hpp>
#include <enginelab/render/ListenerFrame.hpp>
#include <enginelab/render/RouteCheck.hpp>
#include <enginelab/render/RouteSolver.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace {
using namespace enginelab;
using namespace enginelab::render;

void require(bool condition, const std::string& message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

[[nodiscard]] bool finite(const Mat4& m) {
    for (const auto value : m.m)
        if (!std::isfinite(value)) return false;
    return true;
}

/** Volume enclosed by a closed triangle mesh (divergence theorem). */
[[nodiscard]] double enclosedVolume(const Mesh& mesh) {
    double volume = 0.0;
    for (std::size_t i = 0; i + 2U < mesh.indices.size(); i += 3U) {
        const auto a = mesh.vertices[mesh.indices[i]].position;
        const auto b = mesh.vertices[mesh.indices[i + 1U]].position;
        const auto c = mesh.vertices[mesh.indices[i + 2U]].position;
        volume += static_cast<double>(dot(a, cross(b, c))) / 6.0;
    }
    return std::abs(volume);
}

int stretchedPipes = 0;
int markedFolds = 0;
int checkedPipes = 0;
std::array<std::size_t, 5> routeIssues {};
/** Catalogue engines whose exhaust is not placed as one fitted to a vehicle. */
std::size_t implausibleEngines = 0;

/** A simulator with the models it borrows. */
struct Bench final {
    explicit Bench(const EngineConfig& config)
        : exhaust(ExhaustGraph::makeForEngine(config)),
          simulator(std::make_unique<EngineSimulator>(config, ecu, physics, events, exhaust)) {}
    SimpleEcuModel ecu;
    SimplifiedGasolinePhysics physics;
    FourStrokeEventGenerator events;
    ExhaustGraph exhaust;
    std::unique_ptr<EngineSimulator> simulator;
};

/** Every drawn exhaust component, runner and plenum shows the solver's own gas. */
void checkGasFieldBinding(const EngineModel3D& model) {
    const auto& config = model.config();
    Bench bench(config);
    bench.simulator->captureGasFieldNow();
    const auto& field = bench.simulator->gasField();
    require(field.sequence == 1, config.name + ": a capture is taken on request");
    const auto binding = bindGasField(model, field);
    for (std::size_t d = 0; d < model.ducts().size(); ++d) {
        const auto& duct = model.ducts()[d];
        const auto label = config.name + " path " + std::to_string(duct.pathId) + " element "
                         + std::to_string(duct.elementId);
        if (duct.kind == DuctKind::exhaustComponent) {
            // A resonator with no outlet is an acoustic side branch the gas
            // solver does not carry.
            const auto& path = *std::find_if(config.exhaustPaths.begin(), config.exhaustPaths.end(),
                [&duct](const ExhaustPathConfig& item) { return item.id == duct.pathId; });
            const auto network = path.network ? *path.network : makeEditableExhaustNetwork(path);
            const auto sideBranch = duct.componentType == ExhaustComponentType::resonator
                && std::none_of(network.connections.begin(), network.connections.end(),
                       [&duct](const ExhaustComponentConnectionConfig& c) { return c.fromComponentId == duct.elementId; });
            require(sideBranch || binding[d] >= 0, label + ": an exhaust component shows its solver duct");
        }
        if (duct.kind == DuctKind::intakeRunner || duct.kind == DuctKind::intakePlenum)
            require(binding[d] >= 0, label + ": an intake runner or plenum shows its solver gas");
        if (binding[d] < 0) continue;
        const auto& element = field.elements[static_cast<std::size_t>(binding[d])];
        require(element.sampleCount > 0, label + ": a bound element has samples");
        // A geometry-only path's mid pipe is its own solver node, never a
        // cylinder's primary (audit RENDER-01).
        if (duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::pipe) {
            const auto& path = *std::find_if(config.exhaustPaths.begin(), config.exhaustPaths.end(),
                [&duct](const ExhaustPathConfig& item) { return item.id == duct.pathId; });
            if ((!path.network || path.network->components.empty()) && duct.elementId == editableMidpipeId(path))
                require(std::none_of(config.cylinders.begin(), config.cylinders.end(),
                            [&element](const auto& cylinder) { return cylinder.id == element.nodeId; }),
                        label + ": the mid pipe shows its own gas, not a primary's");
        }
        for (std::size_t s = 0; s < element.sampleCount; ++s)
            require(element.pressurePa[s] > 1'000.0F && element.gasTemperatureK[s] > 100.0F,
                    label + ": the captured gas is physical");
    }
    // Two components never share one solver element.
    for (std::size_t a = 0; a < binding.size(); ++a)
        for (std::size_t b = a + 1; b < binding.size(); ++b)
            require(binding[a] < 0 || binding[a] != binding[b] || model.ducts()[a].kind != DuctKind::exhaustComponent
                        || model.ducts()[b].kind != DuctKind::exhaustComponent,
                    config.name + ": two exhaust components are bound to one solver element");
}

/** The colours show the wave, not the mean: an exhaust held 200 kPa above
    ambient (a turbocharged one) still shows rarefaction and compression, and
    so does the intake, below ambient, on the same scale. */
void checkWaveColours(const EngineModel3D& model) {
    const auto& config = model.config();
    Bench bench(config);
    bench.simulator->captureGasFieldNow();
    auto field = bench.simulator->gasField();
    GasFieldView view;
    for (int k = 0; k < 200; ++k) {
        ++field.sequence;
        field.simulationTimeSeconds += 0.01;
        for (std::size_t e = 0; e < field.elements.size(); ++e) {
            auto& element = field.elements[e];
            const auto intake = element.kind == GasFieldElementKind::intakeRunner
                             || element.kind == GasFieldElementKind::intakePlenum;
            for (std::size_t s = 0; s < element.sampleCount; ++s)
                element.pressurePa[s] = static_cast<float>(field.ambientPressurePa + (intake ? -20'000.0 : 200'000.0)
                    + 10'000.0 * std::sin(2.0 * std::numbers::pi * k / 16.0 + static_cast<double>(s + e)));
        }
        view.update(model, field);
    }
    require(view.valid(), config.name + ": the exhaust has a field to draw");
    require(view.pressureScalePa() > 5'000.0F && view.pressureScalePa() < 20'000.0F,
            config.name + ": the scale follows the wave, not the back pressure ("
                + std::to_string(view.pressureScalePa()) + " Pa)");
    bool below = false;
    bool above = false;
    for (const auto& part : view.parts())
        for (std::size_t s = 0; s < part.count; ++s) {
            below = below || part.samples[4 * s + 2] > part.samples[4 * s + 0];
            above = above || part.samples[4 * s + 0] > part.samples[4 * s + 2];
        }
    require(below && above, config.name + ": a wave over a high mean shows both violet and orange");

    std::vector<bool> intakePart(model.parts().size(), false);
    for (const auto& duct : model.ducts())
        intakePart[duct.part] = duct.kind == DuctKind::intakeRunner || duct.kind == DuctKind::intakePlenum;
    std::size_t intakeShown = 0;
    bool intakeBelow = false;
    bool intakeAbove = false;
    for (const auto& part : view.parts()) {
        if (!intakePart[part.part]) continue;
        ++intakeShown;
        for (std::size_t s = 0; s < part.count; ++s) {
            intakeBelow = intakeBelow || part.samples[4 * s + 2] > part.samples[4 * s + 0];
            intakeAbove = intakeAbove || part.samples[4 * s + 0] > part.samples[4 * s + 2];
        }
    }
    const auto drawnIntakes = static_cast<std::size_t>(std::count(intakePart.begin(), intakePart.end(), true));
    require(intakeShown == drawnIntakes, config.name + ": every intake runner and plenum shows its wave");
    require(intakeBelow && intakeAbove, config.name + ": an intake wave below ambient shows both colours");
}

/** Largest departure of an intake runner or plenum sample from `referencePa`. */
double intakeDeparturePa(const GasFieldSnapshot& field, double referencePa) {
    double worst = 0.0;
    for (const auto& element : field.elements) {
        if (element.kind != GasFieldElementKind::intakeRunner && element.kind != GasFieldElementKind::intakePlenum)
            continue;
        for (std::size_t s = 0; s < element.sampleCount; ++s)
            worst = std::max(worst, std::abs(element.pressurePa[s] - referencePa));
    }
    return worst;
}

/** A stopped engine's intake holds still. Measured 2026-10-06 before the fix:
 * from a uniform ambient start, every catalogue engine rang its runners to
 * ±14 to ±111 kPa within a second, valves open or shut. */
void checkStoppedIntakeAtRest(const EngineConfig& config, bool shutDown) {
    Bench bench(config);
    for (int frame = 0; frame < 240; ++frame) {
        (void)bench.simulator->step(1.0 / 240.0, EngineControls {});
        if (frame % 24 != 23) continue;
        bench.simulator->captureGasFieldNow();
        const auto departure = intakeDeparturePa(bench.simulator->gasField(), config.ambientPressureKpa * 1'000.0);
        require(departure < 1.0, config.name + ": a never-started intake stays at ambient pressure (off by "
                                     + std::to_string(departure) + " Pa)");
    }
    if (!shutDown) return;
    // Run, then switch off: once the crank stops, the runners stand at their
    // plenum's pressure, which refills through the shut throttle.
    for (int frame = 0; frame < 6 * 240; ++frame) {
        EngineControls controls;
        controls.ignitionEnabled = frame < 4 * 240;
        controls.starterEngaged = frame < 360;
        (void)bench.simulator->step(1.0 / 240.0, controls);
        if (frame == 4 * 240 - 1)
            require(bench.simulator->state().rpm > 400.0, config.name + ": the engine runs before it is switched off");
    }
    require(bench.simulator->state().rpm == 0.0, config.name + ": the engine has stopped");
    for (int frame = 0; frame < 240; ++frame) {
        (void)bench.simulator->step(1.0 / 240.0, EngineControls {});
        if (frame % 24 != 23) continue;
        bench.simulator->captureGasFieldNow();
        const auto& field = bench.simulator->gasField();
        double runnerSpread = 0.0;
        for (const auto& element : field.elements) {
            if (element.kind != GasFieldElementKind::intakeRunner) continue;
            const auto plenumPa = std::find_if(field.elements.begin(), field.elements.end(), [&](const auto& e) {
                return e.kind == GasFieldElementKind::intakePlenum && e.pathIndex == element.pathIndex;
            })->pressurePa[0];
            for (std::size_t s = 0; s < element.sampleCount; ++s)
                runnerSpread = std::max(runnerSpread, static_cast<double>(std::abs(element.pressurePa[s] - plenumPa)));
        }
        require(runnerSpread < 1.0, config.name + ": a stopped engine's runners stand at their plenum's pressure (off by "
                                        + std::to_string(runnerSpread) + " Pa)");
    }
}

/** The pulsation strength holds still while the wave moves: over a quarter
    of a pulse every wave colour changes and no strength colour does; a
    pulsing duct is warm, a quiet one grey. */
void checkStrengthColours(const EngineModel3D& model) {
    const auto& config = model.config();
    Bench bench(config);
    bench.simulator->captureGasFieldNow();
    const auto start = bench.simulator->gasField();
    const auto run = [&](GasFieldView::Colouring colouring, double amplitudePa, int frames) {
        auto field = start;
        GasFieldView view;
        view.setColouring(colouring);
        std::vector<std::vector<float>> history;
        for (int k = 0; k < frames; ++k) {
            ++field.sequence;
            field.simulationTimeSeconds += 0.01;
            for (std::size_t e = 0; e < field.elements.size(); ++e)
                for (std::size_t s = 0; s < field.elements[e].sampleCount; ++s)
                    field.elements[e].pressurePa[s] = static_cast<float>(field.ambientPressurePa + 50'000.0
                        + amplitudePa * std::sin(2.0 * std::numbers::pi * k / 16.0 + static_cast<double>(s + e)));
            view.update(model, field);
            std::vector<float> colours;
            for (const auto& part : view.parts())
                colours.insert(colours.end(), part.samples.begin(), part.samples.begin() + 4 * part.count);
            history.push_back(std::move(colours));
        }
        return history;
    };
    const auto change = [](const std::vector<std::vector<float>>& history) {
        // The largest colour change over the last quarter pulse.
        float worst = 0.0F;
        const auto& last = history.back();
        for (std::size_t back = 1; back <= 4; ++back) {
            const auto& earlier = history[history.size() - 1 - back];
            for (std::size_t i = 0; i < last.size(); ++i)
                if (i % 4 != 3) worst = std::max(worst, std::abs(last[i] - earlier[i]));
        }
        return worst;
    };
    const auto wave = run(GasFieldView::Colouring::wave, 10'000.0, 400);
    const auto strength = run(GasFieldView::Colouring::strength, 10'000.0, 400);
    require(change(wave) > 0.1F, config.name + ": the live wave colours move");
    require(change(strength) < 0.02F, config.name + ": the strength colours hold still ("
                                          + std::to_string(change(strength)) + ")");
    bool warm = !strength.back().empty();
    for (std::size_t i = 0; i + 2 < strength.back().size(); i += 4)
        warm = warm && strength.back()[i] > 1.5F * strength.back()[i + 2];
    require(warm, config.name + ": every pulsing duct shows a warm strength colour");
    const auto still = run(GasFieldView::Colouring::strength, 0.0, 40);
    bool grey = !still.back().empty();
    for (std::size_t i = 0; i + 2 < still.back().size(); i += 4)
        grey = grey && still.back()[i] < still.back()[i + 2];
    require(grey, config.name + ": a duct that does not pulse stays grey");
}

/** The field is captured at the angle asked for, and capturing it changes nothing. */
void checkGasFieldCapture(const EngineConfig& config) {
    Bench watched(config);
    Bench control(config);
    const auto controls = [](int frame) {
        const auto time = frame / 240.0;
        EngineControls value;
        value.ignitionEnabled = true;
        value.starterEngaged = time < 1.0;
        value.throttle = 0.35;
        value.load = 0.2;
        return value;
    };
    for (int frame = 0; frame < 360; ++frame) {
        (void)watched.simulator->step(1.0 / 240.0, controls(frame));
        (void)control.simulator->step(1.0 / 240.0, controls(frame));
    }
    require(watched.simulator->state().rpm > 400.0, config.name + ": the engine runs before the capture is checked");
    const auto cycle = watched.events.cycleDegrees();
    const auto forward = [cycle](double degrees) { return std::fmod(std::fmod(degrees, cycle) + cycle, cycle); };
    int captures = 0;
    for (int frame = 360; frame < 480; ++frame) {
        const auto target = forward(37.0 * frame);
        watched.simulator->trackGasFieldAngle(target);
        const auto before = watched.simulator->gasField().sequence;
        (void)watched.simulator->step(1.0 / 240.0, controls(frame));
        (void)control.simulator->step(1.0 / 240.0, controls(frame));
        const auto& field = watched.simulator->gasField();
        if (field.sequence == before) continue;
        ++captures;
        const auto late = forward(field.crankAngleDegrees - target);
        require(late <= watched.simulator->state().crankDegreesPerSolverStep + 1.0e-6,
                config.name + ": the field is captured within one sub-step after the angle asked for (late by "
                    + std::to_string(late) + " deg)");
        if (frame % 7 == 0) watched.simulator->captureGasFieldNow();
    }
    require(captures > 20, config.name + ": a tracked angle is captured once per crossing (" + std::to_string(captures) + ")");
    watched.simulator->stopGasFieldTracking();
    require(watched.simulator->state().rpm == control.simulator->state().rpm
                && watched.simulator->state().crankAngleDegrees == control.simulator->state().crankAngleDegrees,
            config.name + ": capturing the gas field does not change the simulation");
}

/** The probe records one cell at every solver step, reads the cell the gas
    field shows, and changes nothing. */
void checkGasProbe(const EngineConfig& config) {
    Bench watched(config);
    Bench control(config);
    const auto controls = [](int frame) {
        EngineControls value;
        value.ignitionEnabled = true;
        value.starterEngaged = frame < 240;
        value.throttle = 0.35;
        value.load = 0.2;
        return value;
    };
    const auto step = [&](int frame) {
        (void)watched.simulator->step(1.0 / 240.0, controls(frame));
        (void)control.simulator->step(1.0 / 240.0, controls(frame));
    };
    int frame = 0;
    for (; frame < 360; ++frame) step(frame);
    watched.simulator->captureGasFieldNow();
    const auto elements = watched.simulator->gasField().elements;
    require(!elements.empty(), config.name + ": the gas field has elements to probe");

    // A whole cycle on the first element fills every crank bin.
    watched.simulator->probeGasField(0, 0);
    for (const auto end = frame + 120; frame < end; ++frame) step(frame);
    const auto& trace = watched.simulator->gasProbe();
    const auto filled = std::count_if(trace.pressurePa.begin(), trace.pressurePa.end(), [](float p) { return p > 0.0F; });
    require(filled == static_cast<std::ptrdiff_t>(GasProbeTrace::bins),
            config.name + ": a probed cycle fills every crank bin (" + std::to_string(filled) + ")");
    require(trace.sequence > 0 && trace.latestBin >= 0, config.name + ": the probe publishes its trace");

    // Every element and sample reads the same cell a capture shows.
    for (std::size_t e = 0; e < elements.size(); ++e) {
        const auto count = std::max<std::size_t>(1U, elements[e].sampleCount);
        const auto sample = static_cast<std::uint8_t>(e % count);
        watched.simulator->probeGasField(static_cast<std::int32_t>(e), sample);
        step(frame++);
        watched.simulator->captureGasFieldNow();
        const auto& now = watched.simulator->gasProbe();
        require(now.pressurePa[static_cast<std::size_t>(now.latestBin)]
                    == watched.simulator->gasField().elements[e].pressurePa[sample],
                config.name + ": the probe reads the cell the gas field shows (element " + std::to_string(e) + ")");
    }
    watched.simulator->stopGasProbe();
    require(watched.simulator->state().rpm == control.simulator->state().rpm
                && watched.simulator->state().crankAngleDegrees == control.simulator->state().crankAngleDegrees,
            config.name + ": probing the gas field does not change the simulation");
}

void checkStations(const EngineModel3D& model) {
    for (const auto& duct : model.ducts()) {
        const auto& part = model.parts()[duct.part];
        if (duct.centreline.size() < 2U) {
            require(part.stations.empty(), model.config().name + ": a box has no stations");
            continue;
        }
        require(part.stations.size() == part.mesh.vertices.size(), model.config().name + ": one station per duct vertex");
        const auto [low, high] = std::minmax_element(part.stations.begin(), part.stations.end());
        require(*low >= 0.0F && *high <= 1.0F && *low < 0.05F && *high > 0.95F,
                model.config().name + ": duct stations run from inlet to outlet");
    }
}

/** The intake and exhaust drawn from the engine's own configuration. */
void checkDucts(const EngineModel3D& model) {
    const auto& config = model.config();
    const auto& name = config.name;
    require(model.systemBounds().diagonal() >= model.bounds().diagonal(),
            name + ": the whole system frames at least the engine");
    for (const auto& duct : model.ducts()) {
        require(duct.part < model.parts().size(), name + ": every duct has a part");
        for (const auto& point : duct.centreline)
            require(std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z),
                    name + ": duct centrelines are finite");
        // What is fixed on a duct is drawn on it (a motorcycle's flanges and
        // welds were left behind when its exhaust was turned to the rear).
        if (duct.detailPart == 0xFFFFU) continue;
        SceneBounds body { { 1.0e9F, 1.0e9F, 1.0e9F }, { -1.0e9F, -1.0e9F, -1.0e9F } };
        for (const auto& vertex : model.parts()[duct.part].mesh.vertices) {
            const auto p = vertex.position;
            body.minimum = { std::min(body.minimum.x, p.x), std::min(body.minimum.y, p.y), std::min(body.minimum.z, p.z) };
            body.maximum = { std::max(body.maximum.x, p.x), std::max(body.maximum.y, p.y), std::max(body.maximum.z, p.z) };
        }
        float astray = 0.0F;
        for (const auto& vertex : model.parts()[duct.detailPart].mesh.vertices) {
            const auto p = vertex.position;
            astray = std::max({ astray, body.minimum.x - p.x, p.x - body.maximum.x, body.minimum.y - p.y,
                                p.y - body.maximum.y, body.minimum.z - p.z, p.z - body.maximum.z });
        }
        require(astray < 45.0F, name + ": a duct's fittings are drawn on it (" + std::to_string(astray) + " mm off)");
    }

    // Every component of every exhaust graph is drawn once.
    for (const auto& path : config.exhaustPaths) {
        const auto network = path.network ? *path.network : makeEditableExhaustNetwork(path);
        for (const auto& component : network.components) {
            const auto drawn = std::count_if(model.ducts().begin(), model.ducts().end(), [&](const SceneDuct& duct) {
                return duct.kind == DuctKind::exhaustComponent && duct.pathId == path.id
                    && duct.elementId == component.id;
            });
            require(drawn == 1, name + ": exhaust component " + std::to_string(component.id) + " of path "
                                    + std::to_string(path.id) + " is drawn once");
            if (component.type != ExhaustComponentType::outlet || drawn != 1) continue;
            // An outlet is the open end of its pipe: no length of its own
            // unless one is authored.
            const auto& outlet = *std::find_if(model.ducts().begin(), model.ducts().end(), [&](const SceneDuct& duct) {
                return duct.kind == DuctKind::exhaustComponent && duct.pathId == path.id && duct.elementId == component.id;
            });
            const auto outletLength = polylineLength(outlet.centreline);
            require(component.lengthMm > 1.0 ? outletLength > 0.99 * component.lengthMm
                                             : outletLength <= 0.5 * component.diameterMm,
                    name + ": outlet " + std::to_string(component.id) + " is drawn as an open end ("
                        + std::to_string(outletLength) + " mm)");
        }
    }

    for (const auto& duct : model.ducts()) {
        const auto drawn = polylineLength(duct.centreline);
        const auto label = name + " path " + std::to_string(duct.pathId) + " element " + std::to_string(duct.elementId);
        if (duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::pipe
            && duct.authoredLengthMm > 1.0F) {
            // A pipe is never drawn shorter than it is but for the length it
            // is drawn folded by (a broken view); it is drawn longer only
            // when it must span more than its length.
            require(drawn > 0.99F * (duct.authoredLengthMm - duct.foldedMm),
                    label + ": a pipe is never drawn shorter than authored, folded length aside ("
                        + std::to_string(drawn) + " for " + std::to_string(duct.authoredLengthMm) + " mm, "
                        + std::to_string(duct.foldedMm) + " folded)");
            require(duct.foldedMm >= 0.0F && duct.foldedMm < duct.authoredLengthMm,
                    label + ": a pipe is folded by less than its length");
            ++checkedPipes;
            if (drawn > 1.03F * duct.authoredLengthMm) ++stretchedPipes;
            // A pipe drawn short stays plain: the two collars that marked it read
            // as big rings on every primary (owner 2026-12-23).
            if (duct.foldedMm > 0.0F && !duct.radii.empty()) {
                const auto radius = *std::max_element(duct.radii.begin(), duct.radii.end());
                const auto& mesh = model.parts()[duct.part].mesh;
                const auto proud = std::any_of(mesh.vertices.begin(), mesh.vertices.end(), [&](const auto& vertex) {
                    float nearest = std::numeric_limits<float>::max();
                    for (std::size_t i = 1; i < duct.centreline.size(); ++i) {
                        const auto a = duct.centreline[i - 1U], b = duct.centreline[i];
                        const auto span = dot(b - a, b - a);
                        const auto t = span > 1.0e-6F ? std::clamp(dot(vertex.position - a, b - a) / span, 0.0F, 1.0F)
                                                      : 0.0F;
                        nearest = std::min(nearest, length(vertex.position - (a + (b - a) * t)));
                    }
                    return nearest > 1.1F * radius;
                });
                require(!proud, label + ": a pipe drawn short of its length carries no collar");
                ++markedFolds;
            }
        }
        if (duct.kind == DuctKind::intakeRunner) {
            require(std::abs(drawn - duct.authoredLengthMm) < 0.03F * duct.authoredLengthMm,
                    label + ": a runner keeps its authored length (" + std::to_string(drawn) + " for "
                        + std::to_string(duct.authoredLengthMm) + " mm)");
        }
        if (duct.kind == DuctKind::intakePlenum || duct.kind == DuctKind::intakeAirbox) {
            const auto& path = *std::find_if(config.intakePaths.begin(), config.intakePaths.end(),
                [&duct](const IntakePathConfig& item) { return item.id == duct.pathId; });
            const auto authored = 1.0e6 * (duct.kind == DuctKind::intakePlenum ? path.geometry.plenumVolumeLitres
                                                                                : path.geometry.airboxVolumeLitres);
            const auto volume = enclosedVolume(model.parts()[duct.part].mesh);
            require(volume > 0.97 * authored, label + ": an intake volume is drawn at least as large as authored ("
                        + std::to_string(volume * 1.0e-6) + " L)");
            // Only a plenum too thin to cover its runners is drawn larger.
            require(duct.kind == DuctKind::intakePlenum || volume < 1.03 * authored,
                    label + ": an airbox is drawn with its authored volume");
        }
    }
}

int turbosDrawn = 0;

/** Points on the surface of a cylinder solid. */
[[nodiscard]] std::vector<Vec3> surfaceOf(const EngineSolid& solid) {
    std::vector<Vec3> points;
    for (int a = 0; a < 24; ++a) {
        const auto angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(a) / 24.0F;
        const auto radial = solid.axes[0] * std::cos(angle) + solid.axes[2] * std::sin(angle);
        for (int k = 0; k <= 4; ++k) {
            const auto along = solid.half.y * (static_cast<float>(k) / 2.0F - 1.0F);
            points.push_back(solid.centre + solid.axes[1] * along + radial * solid.half.x);
        }
    }
    return points;
}

void checkTurbo(const EngineModel3D& model) {
    const auto& config = model.config();
    const auto& name = config.name;
    const auto& turbo = model.turbo();
    const auto wanted = config.forcedInduction.enabled && config.forcedInduction.type == ForcedInductionType::turbocharger;
    require(turbo.placed == wanted, name + ": a turbocharger is drawn when one is configured, and only then");
    if (!turbo.placed) return;
    ++turbosDrawn;

    // One turbo is drawn, so it is fed by every cylinder: a second path would
    // bypass it.
    const auto turboPath = std::find_if(config.exhaustPaths.begin(), config.exhaustPaths.end(),
        [&turbo](const ExhaustPathConfig& path) { return path.id == turbo.pathId; });
    require(turboPath != config.exhaustPaths.end() && turboPath->cylinderIds.size() == config.cylinders.size(),
            name + ": every cylinder's exhaust reaches the turbo");
    // The solver's turbine sits on that collector too, not at the outlets.
    const Bench bench(config);
    require(bench.simulator->exhaustTurbineFaceCount() == 1,
            name + ": the solver's turbine sits on the collector (" + std::to_string(
                bench.simulator->exhaustTurbineFaceCount()) + " faces)");

    // It is bolted to its collector, and the path resumes at its outlet.
    bool fed = false, resumes = false;
    for (const auto& duct : model.ducts()) {
        if (duct.pathId != turbo.pathId || duct.kind != DuctKind::exhaustComponent || duct.centreline.empty()) continue;
        if (duct.elementId == turbo.collectorId && length(duct.centreline.back() - turbo.scroll.front()) < 0.5F) fed = true;
        if (length(duct.centreline.front() - turbo.outlet) < 0.5F) resumes = true;
    }
    require(fed, name + ": the turbine volute starts at its collector's outlet");
    require(resumes, name + ": the exhaust resumes at the turbine outlet");
    require(std::abs(dot(turbo.outlet - turbo.turbineCentre, turbo.axis)) > 0.5F * turbo.turbineWidth
                && dot(turbo.turbineCentre - turbo.compressorCentre, turbo.axis) > 0.0F,
            name + ": gas leaves the turbine along the shaft, on the side away from the compressor");

    // Clear of the engine: the turbo's solids against the engine's.
    const auto ownSolids = turboSolids(turbo);
    const auto& solids = model.solids();
    require(solids.size() >= ownSolids.size(), name + ": the turbo's solids are listed with the engine's");
    float deepest = 0.0F;
    for (std::size_t s = 0; s + ownSolids.size() < solids.size(); ++s)
        for (const auto& own : ownSolids)
            for (const auto& point : surfaceOf(own)) deepest = std::max(deepest, -signedDistance(solids[s], point));
    require(deepest < 1.0F, name + ": the turbo stays out of the engine (" + std::to_string(deepest) + " mm in)");

    // The wheels turn about the shaft, and only they move.
    std::vector<SceneInstance> still, turned;
    ScenePoseInput input;
    model.pose(input, still);
    input.turboShaftDegrees = 90.0;
    model.pose(input, turned);
    int moved = 0, turbines = 0;
    for (std::size_t part = 0; part < still.size(); ++part) {
        const auto& a = still[part].transform;
        const auto& b = turned[part].transform;
        // Its wastegate flap and blow-off valve, their bodies and the
        // wastegate's rod belong to it but are drawn with their controls.
        const auto control = model.controlPiece(static_cast<std::uint16_t>(part));
        if (model.identify(static_cast<std::uint16_t>(part)).role == PartRole::turbo && !control
            && part != model.chargeParts()[0] && part != model.chargeParts()[1])
            ++turbines;
        if (a.m == b.m) continue;
        ++moved;
        require(model.identify(static_cast<std::uint16_t>(part)).role == PartRole::turbo,
                name + ": the shaft angle moves only the turbo's wheels");
        const auto origin = b.transformPoint({});
        const auto axis = b.transformDirection({ 0.0F, 1.0F, 0.0F });
        require((length(origin - turbo.turbineCentre) < 1.0e-3F || length(origin - turbo.compressorCentre) < 1.0e-3F)
                    && dot(axis, turbo.axis) > 0.999F,
                name + ": a wheel turns about the shaft");
        const auto spun = b.transformDirection({ 1.0F, 0.0F, 0.0F });
        const auto rest = a.transformDirection({ 1.0F, 0.0F, 0.0F });
        require(std::abs(dot(spun, rest)) < 1.0e-3F, name + ": a quarter turn of the shaft turns the wheel a quarter");
    }
    require(moved == 2 && turbines == 4, name + ": two wheels turn, in two housings");
}

/** The charge is drawn from the compressor to the intake's mouth, through a
    cooler when there is one, clear of the engine and of the exhaust. */
void checkChargePiping(const EngineModel3D& model) {
    const auto& name = model.config().name;
    const auto& piping = model.chargePiping();
    if (!model.turbo().placed) {
        require(piping.pipes.empty() && model.chargeParts()[0] == 0xFFFFU, name + ": no charge pipe without a turbo");
        return;
    }
    const auto cooled = model.config().forcedInduction.intercoolerEffectiveness > 0.0;
    require(piping.pipes.size() == (cooled ? 2U : 1U) && model.chargeParts()[1] < model.parts().size(),
            name + ": the charge pipes are drawn");
    require(piping.cooler == cooled, name + ": a charge-air cooler is drawn when one is configured, and only then");
    const auto outlet = compressorOutlet(model.turbo());
    require(length(piping.pipes.front().centreline.front() - outlet.mouth) < 0.5F,
            name + ": the charge leaves at the compressor's outlet");
    const auto joined = std::any_of(model.ducts().begin(), model.ducts().end(), [&](const SceneDuct& duct) {
        return duct.opensToAtmosphere && duct.kind != DuctKind::exhaustComponent
            && length(piping.pipes.back().centreline.back() - duct.openEnd) < 0.5F;
    });
    require(joined, name + ": the charge arrives at the intake's mouth");
    // The microphones stand at the camera: pipes that are only drawn do not
    // move the exhaust view.
    SceneBounds frame { { 1.0e9F, 1.0e9F, 1.0e9F }, { -1.0e9F, -1.0e9F, -1.0e9F } };
    std::vector<SceneInstance> posed;
    model.pose({}, posed);
    for (const auto& instance : posed) {
        if (instance.part == model.chargeParts()[0] || instance.part == model.chargeParts()[1]
            || model.parts()[instance.part].material == SceneMaterial::flame)
            continue;
        for (const auto& vertex : model.parts()[instance.part].mesh.vertices) {
            const auto p = instance.transform.transformPoint(vertex.position);
            frame.minimum = { std::min(frame.minimum.x, p.x), std::min(frame.minimum.y, p.y), std::min(frame.minimum.z, p.z) };
            frame.maximum = { std::max(frame.maximum.x, p.x), std::max(frame.maximum.y, p.y), std::max(frame.maximum.z, p.z) };
        }
    }
    require(std::abs(frame.diagonal() - model.exhaustViewBounds().diagonal()) < 0.5F,
            name + ": the charge pipes do not move the exhaust view");
    for (const auto& pipe : piping.pipes) {
        const auto widest = *std::max_element(pipe.radii.begin(), pipe.radii.end());
        float inEngine = 0.0F, inExhaust = 0.0F;
        for (std::size_t i = 0; i < pipe.centreline.size(); ++i) {
            const auto point = pipe.centreline[i];
            if (length(point - pipe.centreline.front()) < 2.0F * widest || length(point - pipe.centreline.back()) < 2.0F * widest)
                continue;
            for (const auto& solid : model.solids())
                inEngine = std::max(inEngine, pipe.radii[i] - signedDistance(solid, point));
            for (const auto& duct : model.ducts())
                if (duct.kind == DuctKind::exhaustComponent && duct.radii.size() == duct.centreline.size())
                    inExhaust = std::max(inExhaust, tubeContact(point, pipe.radii[i], duct.centreline, &duct.radii).depth);
        }
        // Its tightest bend, over a diameter of arc, in diameters there.
        float tightest = 1.0e9F;
        for (std::size_t i = 1; i + 1U < pipe.centreline.size(); ++i) {
            const auto diameter = 2.0F * pipe.radii[i];
            float arc = 0.0F, turn = 0.0F;
            for (std::size_t k = i; k + 1U < pipe.centreline.size() && arc < diameter; ++k) {
                const auto in = pipe.centreline[k] - pipe.centreline[k - 1U], out = pipe.centreline[k + 1U] - pipe.centreline[k];
                turn += std::acos(std::clamp(dot(normalise(in), normalise(out)), -1.0F, 1.0F));
                arc += length(out);
            }
            if (arc >= diameter) tightest = std::min(tightest, arc / std::max(1.0e-3F, turn) / diameter);
        }
        std::cout << name << ": charge pipe " << polylineLength(pipe.centreline) << " mm, tightest bend " << tightest
                  << " diameters, " << inEngine << " / " << inExhaust << " mm in the engine / the exhaust\n";
        require(tightest > 0.9F, name + ": a charge pipe bends as a pipe does (" + std::to_string(tightest) + " diameters)");
        require(inEngine < 6.0F, name + ": a charge pipe stays out of the engine (" + std::to_string(inEngine) + " mm in)");
        require(inExhaust < 6.0F, name + ": a charge pipe stays off the exhaust (" + std::to_string(inExhaust) + " mm in)");
    }
}

int gearboxesDrawn = 0;

[[nodiscard]] float angleOfTurn(const Mat4& transform) { return std::atan2(transform.at(1, 0), transform.at(0, 0)); }

[[nodiscard]] float sameTurn(float a, float b) {
    return std::abs(std::remainder(a - b, 2.0F * std::numbers::pi_v<float>));
}

/** A gearbox is drawn wherever there are gears to change. With gears: one pair
    a gear at its ratio, in mesh at every input angle, the collar over the
    engaged gear and no other (a dual clutch's next gear besides), each fork
    round its collar, and the output shaft turning with the engaged gear. */
void checkGearbox(const EngineModel3D& model) {
    using Kind = EngineModel3D::GearboxKind;
    const auto& config = model.config();
    const auto& name = config.name;
    const auto& box = model.gearbox();
    const auto& ratios = config.transmission.gearRatios;
    require(box.placed == (ratios.size() >= 2U), name + ": a gearbox is drawn when there are gears to change");
    if (!box.placed) return;
    ++gearboxesDrawn;
    if (!box.beltParts.empty()) return;
    const auto pairs = ratios.size();
    require(box.pairZ.size() == pairs && box.inputTeeth.size() == pairs && box.outputTeeth.size() == pairs
                && box.outputGearParts.size() == pairs && box.forkParts.size() == box.collarParts.size(),
            name + ": one gear pair per gear, one fork per collar");
    for (std::size_t k = 0; k < pairs; ++k) {
        const auto drawn = static_cast<double>(box.outputTeeth[k]) / static_cast<double>(box.inputTeeth[k]);
        require(std::abs(drawn / ratios[k] - 1.0) < 0.06,
                name + ": gear " + std::to_string(k + 1) + "'s teeth give its ratio within 6 %");
        for (std::size_t j = 0; j < k; ++j)
            require(std::abs(box.pairZ[k] - box.pairZ[j]) > 0.15F * static_cast<float>(config.cylinders.front().boreMm),
                    name + ": two gear pairs stand clear of each other");
    }
    const auto dual = box.kind == Kind::dualClutch;
    const auto centre = length(box.outputAxis - box.inputAxis);
    const auto near = [](const Mat4& transform, Vec3 axis) {
        return std::abs(transform.at(0, 3) - axis.x) < 1.0e-3F && std::abs(transform.at(1, 3) - axis.y) < 1.0e-3F;
    };
    std::vector<SceneInstance> instances;
    std::vector<int> selections { -1 };
    for (std::size_t k = 0; k < pairs; ++k) selections.push_back(static_cast<int>(k));
    for (const auto engaged : selections)
        for (const auto inputDegrees : { 0.0, 37.0, 1'234.5, 98'765.4 }) {
            ScenePoseInput input;
            input.gearboxInputDegrees = inputDegrees;
            input.engagedGear = engaged;
            model.pose(input, instances);
            const auto at = [&](std::uint16_t part) { return instances[part].transform; };
            const auto label = name + " in gear " + std::to_string(engaged) + " at " + std::to_string(inputDegrees) + " deg";
            // Tooth centres of a pair never meet: they interleave half a pitch apart.
            for (std::size_t k = 0; k < pairs; ++k) {
                const auto shaft = at(dual && k % 2U == 1U ? box.evenShaftPart : box.inputShaftPart);
                const auto gear = at(box.outputGearParts[k]);
                require(near(shaft, box.inputAxis) && near(gear, box.outputAxis),
                        label + ": the gears turn about their shafts");
                const auto teethIn = box.inputTeeth[k], teethOut = box.outputTeeth[k];
                const auto toothModule = 2.0F * centre / static_cast<float>(teethIn + teethOut);
                const auto teeth = [&](const Mat4& transform, int count) {
                    std::vector<Vec3> points;
                    const auto radius = 0.5F * toothModule * static_cast<float>(count) - 0.05F * toothModule;
                    for (int t = 0; t < count; ++t) {
                        const auto a = 2.0F * std::numbers::pi_v<float> * static_cast<float>(t) / static_cast<float>(count);
                        points.push_back(transform.transformPoint({ -radius * std::sin(a), radius * std::cos(a), box.pairZ[k] }));
                    }
                    return points;
                };
                float closest = std::numeric_limits<float>::max();
                for (const auto& a : teeth(shaft, teethIn))
                    for (const auto& b : teeth(gear, teethOut)) closest = std::min(closest, length(a - b));
                require(closest > 1.2F * toothModule,
                        label + ": the teeth of pair " + std::to_string(k + 1) + " mesh ("
                            + std::to_string(closest / toothModule) + " modules apart)");
            }
            const auto ready = dual ? EngineModel3D::preselectedGear(engaged, pairs) : -1;
            require(!dual || engaged < 0 || (ready >= 0 && (ready - engaged) % 2 != 0),
                    label + ": the gear held ready is on the other clutch");
            const auto outputTurn = angleOfTurn(at(box.outputShaftPart));
            for (std::size_t c = 0; c < box.collarParts.size(); ++c) {
                float wanted = 0.0F;
                for (std::size_t k = 0; k < pairs; ++k)
                    if (box.collarOf[k] == c && (static_cast<int>(k) == engaged || static_cast<int>(k) == ready))
                        wanted = box.slide[k];
                const auto moved = at(box.collarParts[c]).at(2, 3) - box.collarRestZ[c];
                require(wanted == 0.0F ? std::abs(moved) < 1.0e-3F : moved * wanted > 0.5F,
                        label + ": collar " + std::to_string(c + 1) + " is over its gear, or rests");
                require(std::abs(at(box.forkParts[c]).at(2, 3) - at(box.collarParts[c]).at(2, 3)) < 1.0e-3F,
                        label + ": a fork holds its collar");
                require(sameTurn(angleOfTurn(at(box.collarParts[c])), outputTurn) < 1.0e-3F,
                        label + ": the collars turn with the output shaft");
            }
            for (const auto locked : { engaged, ready })
                if (locked >= 0)
                    require(sameTurn(outputTurn, angleOfTurn(at(box.outputGearParts[static_cast<std::size_t>(locked)]))) < 2.0e-3F,
                            label + ": the output shaft turns with gear " + std::to_string(locked + 1));
        }
}

/** The shift styles, the last a CVT with a scooter's centrifugal clutch. */
[[nodiscard]] EngineConfig withGearbox(EngineConfig config, int style) {
    constexpr std::array styles { ShiftStyle::manual, ShiftStyle::automatedManual, ShiftStyle::sequential,
                                  ShiftStyle::dualClutch, ShiftStyle::cvt, ShiftStyle::cvt };
    config.transmission.shiftStyle = styles[static_cast<std::size_t>(style)];
    config.transmission.centrifugalClutch = style == 5;
    config.name += " with gearbox style " + std::to_string(style);
    return config;
}

/** A variator: the belt keeps its length and runs at radii in the ratio, each
    pair of half-pulleys shut to its width there, every link on one pulley or
    between the two, and it moves as the pulleys' faces do. */
void checkVariator(const EngineModel3D& model) {
    const auto& box = model.gearbox();
    const auto& name = model.config().name;
    const auto& ratios = model.config().transmission.gearRatios;
    const auto centre = length(box.outputAxis - box.inputAxis);
    require(box.beltParts.size() > 20U && box.outputGearParts.empty(), name + ": a belt, and no gear pair");
    const auto scooter = box.kind == EngineModel3D::GearboxKind::scooterVariator;
    require((box.rollerParts.size() == 6U) == scooter && (box.shoesPart != box.none) == scooter,
            name + ": rollers and shoes are a scooter's");
    std::optional<double> beltLength;
    std::vector<SceneInstance> instances;
    float frontGap = 0.0F;
    for (int step = 0; step <= 8; ++step) {
        const auto ratio = ratios.front() + (ratios.back() - ratios.front()) * step / 8.0;
        const auto [front, rear] = model.beltRadii(ratio);
        const auto label = name + " at " + std::to_string(ratio);
        require(front > 0.0F && std::abs(static_cast<double>(rear) / static_cast<double>(front) - ratio) < 1.0e-3 * ratio,
                label + ": the radii give the ratio");
        ScenePoseInput input;
        input.engagedGear = 0;
        input.variatorRatio = ratio;
        const auto links = [&] {
            model.pose(input, instances);
            std::vector<Vec3> places;
            for (const auto part : box.beltParts) places.push_back(instances[part].transform.transformPoint({}));
            return places;
        };
        const auto places = links();
        double around = 0.0;
        for (std::size_t k = 0; k < places.size(); ++k) {
            const auto next = places[(k + 1U) % places.size()] - places[k];
            const auto pitch = static_cast<double>(length(next));
            around += pitch;
            require(pitch < 1.2 * static_cast<double>(centre) / 8.0, label + ": the belt has no break");
            const Vec3 flat { places[k].x, places[k].y, 0.0F };
            require(length(flat - box.inputAxis) > front - 0.05F && length(flat - box.outputAxis) > rear - 0.05F,
                    label + ": no link sinks under its running radius");
        }
        if (!beltLength) beltLength = around;
        require(std::abs(around / *beltLength - 1.0) < 0.004, label + ": the belt keeps its length ("
                    + std::to_string(around) + " against " + std::to_string(*beltLength) + " mm)");
        const auto gap = instances[box.frontPulleyParts[1]].transform.at(2, 3);
        if (step > 0) require(scooter ? gap > frontGap : gap < frontGap, label + ": the front pulley shuts as the ratio drops");
        frontGap = gap;
        // One degree of the front pulley moves the belt by one degree of its radius.
        input.beltTravelMm = static_cast<double>(front) * std::numbers::pi / 180.0;
        input.crankAngleDegrees = input.gearboxInputDegrees = 1.0;
        const auto before = angleOfTurn(instances[box.frontPulleyParts[0]].transform);
        const auto after = links();
        const auto turned = std::remainder(angleOfTurn(instances[box.frontPulleyParts[0]].transform) - before,
                                           2.0F * std::numbers::pi_v<float>);
        int followed = 0;
        for (std::size_t k = 0; k < places.size(); ++k) {
            const auto from = places[k] - box.inputAxis, to = after[k] - box.inputAxis;
            if (std::abs(std::hypot(from.x, from.y) - front) > 1.0e-2F || std::abs(std::hypot(to.x, to.y) - front) > 1.0e-2F)
                continue;
            const auto moved = std::remainder(std::atan2(to.y, to.x) - std::atan2(from.y, from.x), 2.0F * std::numbers::pi_v<float>);
            require(std::abs(moved - turned) < 1.0e-3F, label + ": the belt does not slip on the front pulley ("
                        + std::to_string(moved) + " against " + std::to_string(turned) + ")");
            ++followed;
        }
        require(followed > 3, label + ": links were followed round the front pulley");
    }
}

/** Every shift style is a gearbox of its own (owner 2026-12-23: all drew the
    same one), whatever the gear count, its mechanism inside its case. */
void checkGearboxKinds() {
    const auto catalogue = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    const auto carEntry = selectSingleEngineCatalogEntry(catalogue.entries, "K20A");
    const auto motorcycleEntry = selectSingleEngineCatalogEntry(catalogue.entries, "CP3");
    require(static_cast<bool>(carEntry) && static_cast<bool>(motorcycleEntry), "the catalogue has the K20A and the CP3");
    const auto &car = carEntry.entry->config, &motorcycle = motorcycleEntry.entry->config;
    using Kind = EngineModel3D::GearboxKind;
    for (const auto* engine : { &car, &motorcycle }) {
        const auto bike = engine == &motorcycle;
        const std::array wanted { bike ? Kind::drum : Kind::synchromesh, Kind::robotised, Kind::drum, Kind::dualClutch,
                                  Kind::beltVariator, Kind::scooterVariator };
        std::vector<std::pair<std::size_t, std::size_t>> looks;
        for (int style = 0; style < 6; ++style)
            for (const auto gears : { 6U, 2U, 3U, 7U, 12U }) {
                auto config = withGearbox(*engine, style);
                if (gears != 6U) {
                    config.transmission.gearRatios.clear();
                    for (unsigned gear = 0; gear < gears; ++gear)
                        config.transmission.gearRatios.push_back(3.4 * std::pow(0.7 / 3.4, static_cast<double>(gear) / (gears - 1U)));
                }
                const EngineModel3D model(config);
                const auto& box = model.gearbox();
                const auto label = config.name + ", " + std::to_string(gears) + " gears";
                require(box.placed && box.kind == wanted[static_cast<std::size_t>(style)], label + ": drawn as its own kind");
                require(checkRoutes(model).count(RouteIssueKind::engineClash) == 0U, label + ": no pipe runs through it");
                if (box.beltParts.empty()) checkGearbox(model);
                else checkVariator(model);
                std::vector<SceneInstance> instances;
                ScenePoseInput input;
                input.engagedGear = 1;
                model.pose(input, instances);
                // What moves in the case stays in it, seen along its shafts and along Z.
                const auto along = normalise(Vec3 { box.outputAxis.x - box.inputAxis.x, box.outputAxis.y - box.inputAxis.y, 0.0F });
                const Vec3 across { -along.y, along.x, 0.0F };
                const auto extent = [&](std::uint16_t part) {
                    std::array<float, 6> least { 1.0e9F, -1.0e9F, 1.0e9F, -1.0e9F, 1.0e9F, -1.0e9F };
                    for (const auto& vertex : model.parts()[part].mesh.vertices) {
                        const auto p = instances[part].transform.transformPoint(vertex.position);
                        const std::array values { dot(p, along), dot(p, across), p.z };
                        for (std::size_t axis = 0; axis < 3U; ++axis) {
                            least[2U * axis] = std::min(least[2U * axis], values[axis]);
                            least[2U * axis + 1U] = std::max(least[2U * axis + 1U], values[axis]);
                        }
                    }
                    return least;
                };
                const auto shell = extent(box.casePart);
                auto moving = box.outputGearParts;
                for (const auto* more : { &box.collarParts, &box.forkParts, &box.beltParts, &box.rollerParts })
                    moving.insert(moving.end(), more->begin(), more->end());
                for (const auto part : { box.drumPart, box.springPart, box.shoesPart })
                    if (part != box.none) moving.push_back(part);
                require(moving.size() >= 4U, label + ": a mechanism to look at");
                for (const auto part : moving) {
                    const auto own = extent(part);
                    for (std::size_t axis = 0; axis < 3U; ++axis)
                        require(own[2U * axis] > shell[2U * axis] - 0.5F && own[2U * axis + 1U] < shell[2U * axis + 1U] + 0.5F,
                                label + ": part " + std::to_string(part) + " stays inside the case (axis "
                                    + std::to_string(axis) + ", " + std::to_string(own[2U * axis]) + " to "
                                    + std::to_string(own[2U * axis + 1U]) + " in " + std::to_string(shell[2U * axis])
                                    + " to " + std::to_string(shell[2U * axis + 1U]) + ")");
                }
                if (gears == 6U) {
                    std::size_t mechanism = 0;
                    for (std::size_t part = 0; part < model.parts().size(); ++part)
                        if (model.identify(static_cast<std::uint16_t>(part)).role == PartRole::gearbox && part != box.casePart)
                            mechanism += model.parts()[part].mesh.vertices.size();
                    looks.emplace_back(model.parts()[box.casePart].mesh.vertices.size(), mechanism);
                }
            }
        for (std::size_t a = 0; a < looks.size(); ++a)
            for (std::size_t b = 0; b < a; ++b)
                require(looks[a].second != looks[b].second && (looks[a].first != looks[b].first || (bike && a == 2U && b == 0U)),
                        engine->name + ": gearbox styles " + std::to_string(b) + " and " + std::to_string(a) + " look different");
    }
    // A change slides the collars: out of the old gear, then into the new one,
    // never both, and a drum's never jump.
    for (const auto style : { 0, 2 }) {
        const EngineModel3D model(withGearbox(car, style));
        const auto& box = model.gearbox();
        std::vector<SceneInstance> instances;
        float last = 0.0F;
        for (int step = 0; step <= 100; ++step) {
            ScenePoseInput input;
            input.previousGear = 1;
            input.engagedGear = 2;
            input.shiftBlend = static_cast<float>(step) / 100.0F;
            model.pose(input, instances);
            const auto of = [&](std::size_t gear) {
                const auto collar = box.collarOf[gear];
                return (instances[box.collarParts[collar]].transform.at(2, 3) - box.collarRestZ[collar]) * box.slide[gear];
            };
            require(of(1U) < 1.0e-3F || of(2U) < 1.0e-3F, "two gears are never locked at once");
            if (step > 0) require(std::abs(of(2U) - of(1U) - last) < 0.6F, "a change of gear slides, it does not jump");
            last = of(2U) - of(1U);
        }
        require(last > 0.5F, "the new gear ends locked");
    }
    // A quickshifter is its load cell.
    auto quick = withGearbox(motorcycle, 2);
    quick.transmission.quickshifter = true;
    auto plain = withGearbox(motorcycle, 0);
    require(EngineModel3D(quick).gearbox().sensorPart != EngineModel3D::GearboxPlacement::none
                && EngineModel3D(plain).gearbox().sensorPart == EngineModel3D::GearboxPlacement::none,
            "a quickshifter's load cell is drawn with it only");
}

/** Least distance, across the crank, from the drawn gearbox case to a barrel
    (from above the crank's sweep to the deck, a bore wide), mm; negative is
    the case inside a cylinder. Infinite without a gearbox. */
float gearboxBarrelClearance(const EngineModel3D& model) {
    const auto& box = model.gearbox();
    if (!box.placed) return std::numeric_limits<float>::infinity();
    std::vector<SceneInstance> instances;
    model.pose({}, instances);
    const auto along = normalise(Vec3 { box.outputAxis.x - box.inputAxis.x, box.outputAxis.y - box.inputAxis.y, 0.0F });
    const Vec3 across { -along.y, along.x, 0.0F };
    float lowAlong = 1.0e9F, highAlong = -1.0e9F, lowAcross = 1.0e9F, highAcross = -1.0e9F;
    for (const auto& instance : instances) {
        if (model.identify(instance.part).role != PartRole::gearbox
            || model.parts()[instance.part].material != SceneMaterial::blockShell)
            continue;
        for (const auto& vertex : model.parts()[instance.part].mesh.vertices) {
            const auto p = instance.transform.transformPoint(vertex.position) - box.inputAxis;
            lowAlong = std::min(lowAlong, dot(p, along));
            highAlong = std::max(highAlong, dot(p, along));
            lowAcross = std::min(lowAcross, dot(p, across));
            highAcross = std::max(highAcross, dot(p, across));
        }
    }
    const auto& config = model.config();
    float least = std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < config.cylinders.size(); ++i) {
        const auto& cylinder = config.cylinders[i];
        const auto top = model.probe(i, 0.0), bottom = model.probe(i, 180.0);
        const auto crank = (top.bigEnd + bottom.bigEnd) * 0.5F;
        const auto axis = normalise(Vec3 { top.axis.x, top.axis.y, 0.0F });
        const auto bore = static_cast<float>(cylinder.boreMm);
        const auto start = Vec3 { crank.x, crank.y, 0.0F }
            + axis * static_cast<float>(0.5 * cylinder.strokeMm + 0.25 * cylinder.boreMm);
        const Vec3 end { top.deckCentre.x, top.deckCentre.y, 0.0F };
        for (int k = 0; k <= 32; ++k) {
            const auto p = start + (end - start) * (static_cast<float>(k) / 32.0F)
                - Vec3 { box.inputAxis.x, box.inputAxis.y, 0.0F };
            const auto a = dot(p, along), c = dot(p, across);
            const auto u = std::max({ 0.0F, lowAlong - a, a - highAlong });
            const auto v = std::max({ 0.0F, lowAcross - c, c - highAcross });
            least = std::min(least, std::sqrt(u * u + v * v) - 0.5F * bore);
        }
    }
    return least;
}

int superchargersDrawn = 0;

/** A supercharger is drawn where one is configured: fed by the airbox or the
    inlet duct, feeding the throttle through its charge pipe, clear of the
    engine, its impeller geared to the crank. */
void checkSupercharger(const EngineModel3D& model) {
    const auto& config = model.config();
    const auto& name = config.name;
    const auto& supercharger = model.supercharger();
    const auto& forced = config.forcedInduction;
    const auto wanted = forced.enabled && forced.type == ForcedInductionType::supercharger;
    require(supercharger.placed == wanted, name + ": a supercharger is drawn when one is configured, and only then");
    if (!supercharger.placed) return;
    ++superchargersDrawn;

    bool fed = false, feeds = false;
    for (const auto& duct : model.ducts()) {
        if (duct.pathId != supercharger.pathId) continue;
        if ((duct.kind == DuctKind::intakeAirbox || duct.kind == DuctKind::intakeInletDuct) && !duct.centreline.empty()
            && (length(duct.centreline.front() - supercharger.eye) < 0.5F
                || length(duct.centreline.back() - supercharger.eye) < 0.5F))
            fed = true;
        if (duct.kind == DuctKind::intakeThrottle) {
            // The charge pipe ends on the throttle body's mouth.
            float nearest = 1.0e9F;
            for (const auto& vertex : model.parts()[duct.part].mesh.vertices)
                nearest = std::min(nearest, length(vertex.position - supercharger.throttleInlet));
            feeds = nearest < 1.1F * supercharger.chargeRadius;
        }
    }
    require(fed, name + ": the airbox or the inlet duct feeds the supercharger's eye");
    require(feeds, name + ": the charge pipe ends at the throttle");
    require(dot(supercharger.eye - supercharger.centre, supercharger.axis) > 0.5F * supercharger.width
                && dot(supercharger.centre - supercharger.chargeOutlet, supercharger.axis) > 0.0F,
            name + ": air enters the eye on one side and leaves for the throttle on the other");

    const auto ownSolids = superchargerSolids(supercharger);
    const auto& solids = model.solids();
    float deepest = 0.0F;
    for (const auto& solid : solids) {
        if (length(solid.centre - ownSolids.front().centre) < 1.0e-3F) continue;
        for (const auto& point : surfaceOf(ownSolids.front()))
            deepest = std::max(deepest, -signedDistance(solid, point));
    }
    require(deepest < 1.0F, name + ": the supercharger stays out of the engine (" + std::to_string(deepest) + " mm in)");

    // Geared to the crank: 10 degrees of crank turn the impeller by the
    // drive ratio times as much, about its axis.
    std::vector<SceneInstance> still, turned;
    ScenePoseInput input;
    model.pose(input, still);
    input.crankAngleDegrees = 10.0;
    model.pose(input, turned);
    int impellers = 0;
    for (std::size_t part = 0; part < still.size(); ++part) {
        if (model.identify(static_cast<std::uint16_t>(part)).role != PartRole::supercharger) continue;
        const auto& a = still[part].transform;
        const auto& b = turned[part].transform;
        if (a.m == b.m) continue;
        ++impellers;
        require(length(b.transformPoint({}) - supercharger.centre) < 1.0e-3F
                    && dot(b.transformDirection({ 0.0F, 1.0F, 0.0F }), supercharger.axis) > 0.999F,
                name + ": the impeller turns about its axis");
        const auto expected = std::cos(10.0 * forced.superchargerDriveRatio * std::numbers::pi / 180.0);
        const auto turnedBy = dot(a.transformDirection({ 1.0F, 0.0F, 0.0F }), b.transformDirection({ 1.0F, 0.0F, 0.0F }));
        require(std::abs(turnedBy - static_cast<float>(expected)) < 1.0e-3F,
                name + ": the impeller turns at the drive ratio times the crank");
    }
    require(impellers == 1, name + ": one impeller turns with the crank");
}

int silencersKept = 0;
int lengthsGiven = 0;
int injectorsBehindDucts = 0;

/** Resizing a drawn exhaust component from the 3-D view changes that
    component, and only that, in the configuration the scene is drawn from. */
void checkExhaustResize(const EngineModel3D& model) {
    const auto& config = model.config();
    const auto& name = config.name;
    const SceneDuct* target = nullptr;
    std::optional<ExhaustComponentSize> size;
    for (const auto& duct : model.ducts()) {
        if (duct.kind != DuctKind::exhaustComponent) continue;
        const auto found = exhaustComponentSize(config, duct.pathId, duct.elementId);
        require(found.has_value(), name + ": every drawn exhaust component has a size to edit");
        if (found->lengthEditable)
            require(std::abs(found->lengthMm - duct.authoredLengthMm) < 0.5,
                    name + ": the editor shows the length the scene draws");
        // A pipe if there is one (the Merlin has only stacks).
        const auto pipe = duct.componentType == ExhaustComponentType::pipe;
        if (found->lengthEditable && (target == nullptr || (pipe && target->componentType != ExhaustComponentType::pipe))) {
            target = &duct;
            size = found;
        }
        require(found->lengthEditable, name + ": every exhaust component has a length to edit from the view");
        // A collector or an outlet with no length takes one from the view (it
        // could only be given one in the exhaust designer before), is drawn
        // at it, and goes back to none at 0.
        // A rotary's port passage is drawn as the port through its housing,
        // whatever its length: not checked here.
        if (found->lengthMm == 0.0 && config.cycle != EngineCycle::rotary
            && (duct.componentType == ExhaustComponentType::merge || duct.componentType == ExhaustComponentType::outlet)) {
            auto lengthened = config;
            const auto error = resizeExhaustComponent(lengthened, duct.pathId, duct.elementId, 120.0, found->diameterMm);
            require(error.empty(), name + ": a collector or an outlet with no length takes one (" + error + ")");
            const auto invalid = validateEngineConfig(lengthened);
            require(!invalid, name + ": the lengthened exhaust is valid (" + invalid.value_or("") + ")");
            const auto after = exhaustComponentSize(lengthened, duct.pathId, duct.elementId);
            require(after && std::abs(after->lengthMm - 120.0) < 1.0e-9, name + ": the length is the one asked");
            const EngineModel3D redrawn(lengthened);
            const auto drawn = std::any_of(redrawn.ducts().begin(), redrawn.ducts().end(), [&duct](const SceneDuct& item) {
                return item.kind == DuctKind::exhaustComponent && item.pathId == duct.pathId
                    && item.elementId == duct.elementId && std::abs(item.authoredLengthMm - 120.0F) < 0.5F;
            });
            require(drawn, name + ": the new length is drawn");
            auto none = lengthened;
            require(resizeExhaustComponent(none, duct.pathId, duct.elementId, 0.0, found->diameterMm).empty()
                        && exhaustComponentSize(none, duct.pathId, duct.elementId)->lengthMm == 0.0,
                    name + ": a length of 0 is none again");
            auto tooShort = lengthened;
            require(!resizeExhaustComponent(tooShort, duct.pathId, duct.elementId, 5.0, found->diameterMm).empty(),
                    name + ": a length under 10 mm other than 0 is refused");
            ++lengthsGiven;
        }
        // A silencer narrowed to its pipes would stop being one: refused.
        if (duct.componentType == ExhaustComponentType::muffler) {
            const auto& path = *std::find_if(config.exhaustPaths.begin(), config.exhaustPaths.end(),
                [&duct](const ExhaustPathConfig& item) { return item.id == duct.pathId; });
            if (!path.network) {
                auto narrowed = config;
                require(!resizeExhaustComponent(narrowed, duct.pathId, duct.elementId, found->lengthMm,
                                                path.geometry.outletDiameterMm).empty(),
                        name + ": a silencer no wider than its outlet is refused");
                ++silencersKept;
            }
        }
    }
    require(target != nullptr, name + ": the exhaust has a component with a length to resize");

    auto edited = config;
    auto outOfRange = config;
    require(!resizeExhaustComponent(outOfRange, target->pathId, target->elementId, size->lengthMm, 3.0).empty(),
            name + ": a 3 mm diameter is refused");
    const auto error = resizeExhaustComponent(edited, target->pathId, target->elementId, size->lengthMm + 80.0,
                                              size->diameterMm + 4.0);
    require(error.empty(), name + ": 80 mm longer and 4 mm wider is accepted (" + error + ")");
    const auto invalid = validateEngineConfig(edited);
    require(!invalid, name + ": the resized configuration is valid (" + invalid.value_or("") + ")");

    const EngineModel3D redrawn(edited);
    require(redrawn.ducts().size() == model.ducts().size(), name + ": resizing keeps every drawn duct");
    for (std::size_t d = 0; d < model.ducts().size(); ++d) {
        const auto& before = model.ducts()[d];
        const auto& after = redrawn.ducts()[d];
        if (before.kind != DuctKind::exhaustComponent) continue;
        const auto resized = (before.pathId == target->pathId && before.elementId == target->elementId)
            || (size->sharedByPrimaries && before.pathId == target->pathId
                && before.componentType == ExhaustComponentType::pipe);
        if (!resized) {
            require(after.authoredLengthMm == before.authoredLengthMm,
                    name + ": resizing one component leaves the others' lengths alone");
            continue;
        }
        require(std::abs(after.authoredLengthMm - (before.authoredLengthMm + 80.0F)) < 0.5F,
                name + ": the resized component is drawn 80 mm longer");
        if (before.componentType == ExhaustComponentType::pipe)
            require(!before.radii.empty() && std::abs(after.radii.front() - before.radii.front() - 2.0F) < 0.25F,
                    name + ": the resized pipe is drawn 4 mm wider");
    }
}

int portInjectorsDrawn = 0;
int directInjectorsDrawn = 0;

/** One injector per cylinder, named by a click, at its place: a port injector
    in the runner out of the head spraying at the intake valves, a direct one
    in the chamber's roof on the intake side spraying into the cylinder. */
void checkInjectors(const EngineModel3D& model) {
    const auto& config = model.config();
    const auto& name = config.name;
    const auto direct = config.injection.mode == InjectionMode::direct;
    // A rotor's three faces share its ports and its injector: one a rotor.
    const auto rotary = config.cycle == EngineCycle::rotary;
    const auto step = rotary ? std::size_t { 3 } : std::size_t { 1 };
    for (std::size_t c = 0; c < model.cylinderCount(); c += step) {
        const auto label = name + " cylinder " + std::to_string(c + 1) + ": ";
        const auto part = model.injectorPart(c);
        require(part < model.parts().size(), label + "an injector is drawn");
        const auto identity = model.identify(part);
        require(identity.role == PartRole::injector && identity.cylinder == static_cast<int>(c),
                label + "a click on the injector names it and its cylinder");
        const auto tip = model.injectorTip(c);
        const auto aim = model.injectorAim(c);
        require(std::abs(length(aim) - 1.0F) < 1.0e-3F, label + "the spray direction is a unit vector");
        // The nozzle ends at the tip: no vertex of the injector lies beyond it.
        float furthest = -std::numeric_limits<float>::max();
        for (const auto& vertex : model.parts()[part].mesh.vertices) furthest = std::max(furthest, dot(vertex.position, aim));
        require(std::abs(furthest - dot(tip, aim)) < 0.5F, label + "the injector's nozzle ends at its tip");
        const auto probe = model.probe(c, 0.0);
        const auto bore = static_cast<float>(config.cylinders[c].boreMm);
        const auto& intake = model.intakePorts()[c / step];
        const auto& exhaust = model.exhaustPorts()[c / step];
        require(length(tip - intake.inner) < length(tip - exhaust.inner), label + "the injector is on the intake side");
        if (direct) {
            // In the roof of the chamber, within the bore, spraying down into it.
            const auto offset = tip - probe.deckCentre;
            const auto height = dot(offset, probe.axis);
            require(height > 0.0F && height < 0.3F * bore, label + "a direct injector sits in the chamber's roof");
            require(length(offset - probe.axis * height) < 0.5F * bore, label + "a direct injector sits within the bore");
            require(dot(aim, probe.axis) < -0.5F, label + "a direct injector sprays into the cylinder");
            ++directInjectorsDrawn;
        } else if (config.cycle == EngineCycle::twoStroke && !intake.transferDuct.empty()) {
            // Out of the barrel, on the reed manifold, spraying through the reeds.
            const auto offset = tip - probe.deckCentre;
            require(length(offset - probe.axis * dot(offset, probe.axis)) > 0.5F * bore,
                    label + "a two-stroke's port injector sits out of the barrel");
            require(dot(aim, normalise(intake.position - tip)) > 0.99F,
                    label + "a two-stroke's port injector sprays through the reeds");
            ++portInjectorsDrawn;
        } else {
            // Out of the head (above the port's inner end), or past a
            // rotary's housing, and spraying at the valves.
            const auto outside = rotary
                ? std::abs(tip.x) > 1.14F * static_cast<float>(config.rotary.generatingRadiusMm + config.rotary.eccentricityMm)
                : dot(tip - probe.deckCentre, probe.axis) > 0.3F * bore;
            require(outside, label + "a port injector sits out of the head");
            require(dot(aim, normalise(intake.inner - tip)) > 0.99F, label + "a port injector sprays at the intake valves");
            ++portInjectorsDrawn;
        }
        // A click on the injector picks it, even through the see-through
        // runner it sits in: aimed at its body from six sides, with the
        // intake's ducts in the way (the head's shell is not pickable in the
        // X-ray view).
        std::vector<SceneInstance> instances;
        model.pose({}, instances);
        Vec3 centre {};
        const auto& vertices = model.parts()[part].mesh.vertices;
        for (const auto& vertex : vertices) centre = centre + vertex.position;
        centre = centre * (1.0F / static_cast<float>(std::max<std::size_t>(1U, vertices.size())));
        // The see-through duct it sits in: its cylinder's runner.
        const auto cylinderId = config.cylinders[c].id;
        const auto flow = [&model, cylinderId](std::uint16_t p) {
            return std::any_of(model.ducts().begin(), model.ducts().end(), [p, cylinderId](const SceneDuct& duct) {
                return duct.part == p && duct.kind == DuctKind::intakeRunner && duct.elementId == cylinderId;
            }) && model.parts()[p].material == SceneMaterial::intakeFlow;
        };
        for (const auto direction : { Vec3 { 1, 0, 0 }, Vec3 { -1, 0, 0 }, Vec3 { 0, 1, 0 }, Vec3 { 0, -1, 0 },
                                      Vec3 { 0, 0, 1 }, Vec3 { 0, 0, -1 } }) {
            const auto origin = centre - direction * 5'000.0F;
            const auto hit = pickPart(model, instances, origin, direction,
                [&](std::uint16_t p) { return p == part || flow(p); });
            const auto duct = pickPart(model, instances, origin, direction, flow);
            const auto injector = pickPart(model, instances, origin, direction, [part](std::uint16_t p) { return p == part; });
            if (!injector) continue;
            // The runner's far wall, from the other side.
            const auto back = pickPart(model, instances, centre + direction * 5'000.0F, direction * -1.0F, flow);
            const auto inside = duct && back && duct->distance < injector->distance
                && 10'000.0F - back->distance > injector->distance;
            if (!duct || inside) {
                if (inside) ++injectorsBehindDucts;
                require(hit && hit->part == part, label + "a click on the injector picks it, not the runner around it");
            }
        }
    }
}

void checkEngine(const EngineConfig& config) {
    const EngineModel3D model(config);
    const auto& name = config.name;
    require(model.cylinderCount() == config.cylinders.size(), name + ": one cylinder layout per configured cylinder");

    for (const auto& part : model.parts()) {
        require(!part.mesh.empty() && part.mesh.indices.size() % 3U == 0U, name + ": every part is a triangle mesh");
        for (const auto index : part.mesh.indices)
            require(index < part.mesh.vertices.size(), name + ": mesh indices stay inside the vertex array");
    }
    const auto& bounds = model.bounds();
    require(std::isfinite(bounds.diagonal()) && bounds.diagonal() > 100.0F && bounds.diagonal() < 20'000.0F,
            name + ": the engine bounds are finite and engine-sized");

    checkDucts(model);
    const auto routes = checkRoutes(model);
    for (std::size_t k = 0; k < routeIssues.size(); ++k) routeIssues[k] += routes.count(static_cast<RouteIssueKind>(k));
    // Placed as in a vehicle (owner 2026-11-18: a truck's collectors a
    // metre out beside the block, an X16's tailpipes out to the sides): no
    // exhaust out beside, under, over or ahead of the engine, none coiled
    // nor pointing anywhere but back. Before the corridor, 17 of the 18.
    const auto plausibility = checkPlausibility(model);
    // Nor running on more than one and a half engine lengths behind it: a
    // V8's 1.4 m tailpipes ran 3 m out of the picture (owner 2026-11-18;
    // the LS3 1,240 mm past before the broken view).
    require(plausibility.besideMm <= 0.0F && plausibility.belowMm <= 0.0F && plausibility.aboveMm <= 0.0F
                && plausibility.aheadMm <= 0.0F && plausibility.behindMm <= 0.0F,
            name + ": the exhaust stays within its corridor (beside " + std::to_string(plausibility.besideMm)
                + ", below " + std::to_string(plausibility.belowMm) + ", above "
                + std::to_string(plausibility.aboveMm) + ", ahead " + std::to_string(plausibility.aheadMm)
                + ", behind " + std::to_string(plausibility.behindMm) + " mm)");
    require(plausibility.coiled == 0U, name + ": no exhaust pipe is drawn coiled");
    if (!plausibility.plausible()) ++implausibleEngines;
    checkStations(model);
    checkTurbo(model);
    checkChargePiping(model);
    checkSupercharger(model);
    checkGearbox(model);
    checkGasFieldBinding(model);
    checkWaveColours(model);
    checkStrengthColours(model);
    checkExhaustResize(model);
    checkInjectors(model);

    // No rod's big end swings through a main journal: across a throw only its
    // pin lies between the webs (owner 2026-11-14: every rod went through the
    // crank, the I5's included). The big end drawn is 0.22 bore wide.
    if (config.cycle != EngineCycle::rotary)
        for (std::size_t c = 0; c < model.cylinderCount(); ++c) {
            if (config.cylinders[c].connectingRodType == ConnectingRodType::articulated) continue;
            const auto z = model.probe(c, 0.0).bigEnd.z;
            const auto half = 0.11F * static_cast<float>(config.cylinders[c].boreMm);
            for (const auto& journal : model.mainJournals())
                require(journal.zEnd <= z - half || journal.zStart >= z + half,
                        name + " cylinder " + std::to_string(c + 1) + ": its big end swings clear of the main journals");
        }

    std::vector<SceneInstance> instances;
    for (int step = 0; step < 72; ++step) {
        const auto angle = 10.0 * step;
        ScenePoseInput input;
        input.crankAngleDegrees = angle;
        input.combustion.fill(1.0F);
        model.pose(input, instances);
        require(instances.size() == model.parts().size(), name + ": the pose places every part");
        for (const auto& instance : instances)
            require(finite(instance.transform) && std::isfinite(instance.intensity), name + ": pose transforms are finite");

        // A rotor has no rod, pin or crown to check: its pose is above.
        for (std::size_t c = 0; c < model.cylinderCount() && config.cycle != EngineCycle::rotary; ++c) {
            const auto probe = model.probe(c, angle);
            const auto label = name + " cylinder " + std::to_string(c + 1) + " at " + std::to_string(angle) + " deg";
            // The rod drawn between the two pins must keep its real length:
            // the picture uses the simulator's own kinematics.
            require(std::abs(length(probe.wristPin - probe.bigEnd) - probe.rodLengthMm) < 0.5F,
                    label + ": the connecting rod keeps its length");
            // The piston slides on the cylinder axis and never meets the head.
            const auto offset = probe.wristPin - probe.deckCentre;
            const auto lateral = offset - probe.axis * dot(offset, probe.axis);
            require(length(lateral) < 0.5F + static_cast<float>(std::abs(config.cylinders[c].wristPinOffsetMm)),
                    label + ": the wrist pin stays on the cylinder axis");
            require(dot(probe.deckCentre - probe.crownCentre, probe.axis) > 0.5F,
                    label + ": the crown stays below the deck");
        }
    }
}

/** Tightest centreline bend, as the radius of the circle through points half
    a diameter apart along the arc, over the diameter. */
[[nodiscard]] float tightestBend(const std::vector<Vec3>& p, float diameter) {
    std::vector<float> arc(p.size(), 0.0F);
    for (std::size_t i = 1; i < p.size(); ++i) arc[i] = arc[i - 1U] + length(p[i] - p[i - 1U]);
    float tightest = std::numeric_limits<float>::max();
    for (std::size_t i = 1; i + 1U < p.size(); ++i) {
        std::size_t before = i, after = i;
        while (before > 0 && arc[i] - arc[before] < 0.5F * diameter) --before;
        while (after + 1U < p.size() && arc[after] - arc[i] < 0.5F * diameter) ++after;
        const auto ab = p[i] - p[before], bc = p[after] - p[i], ca = p[before] - p[after];
        const auto area2 = length(cross(ab, bc));
        if (area2 > 1.0e-6F) tightest = std::min(tightest, length(ab) * length(bc) * length(ca) / (2.0F * area2) / diameter);
    }
    return tightest;
}

void checkTubeContact() {
    // A wide body along +Z from its inlet plane at z = 0.
    const std::vector<Vec3> body { { 0, 0, 0 }, { 0, 0, 20 }, { 0, 0, 40 }, { 0, 0, 60 }, { 0, 0, 80 } };
    const std::vector<float> radii(body.size(), 60.0F);
    // Its open end is flat: just in front of the inlet, inside the rim, a
    // ball clear of the plane does not touch it, whatever the radius behind.
    require(tubeContact({ 40, 0, -10 }, 8.0F, body, &radii).depth < 0.0F,
            "a tube does not bulge out past its open end");
    const auto face = tubeContact({ 40, 0, -5 }, 8.0F, body, &radii);
    require(std::abs(face.depth - 3.0F) < 1.0e-3F && face.normal.z < -0.99F,
            "a ball pressing on an open end is pushed back out along the axis");
    const auto wall = tubeContact({ 70, 0, 40 }, 15.0F, body, &radii);
    require(std::abs(wall.depth - 5.0F) < 1.0e-3F && wall.normal.x > 0.99F, "a ball against the wall is pushed out radially");
}

void checkRouter() {
    // Two pipes whose first guesses pass through each other, the first also
    // through a box: relaxed, they part and clear the box, keep their length,
    // and bend no tighter than one diameter.
    std::vector<RoutedPipe> pipes(3);
    pipes[0].points = { { -300, 0, 0 }, { 0, 0, 10 }, { 300, 0, 0 } };
    pipes[0].startDirection = pipes[0].endDirection = { 1, 0, 0 };
    pipes[1].points = { { 0, -300, 0 }, { 0, 0, -10 }, { 0, 300, 0 } };
    pipes[1].startDirection = pipes[1].endDirection = { 0, 1, 0 };
    // A third, well clear and already smooth, stays where it was put.
    for (int k = 0; k <= 200; ++k) {
        const auto angle = std::numbers::pi_v<float> * static_cast<float>(k) / 200.0F;
        pipes[2].points.push_back({ -150.0F * std::cos(angle), 600.0F, 150.0F * std::sin(angle) });
    }
    pipes[2].startDirection = { 0, 0, 1 };
    pipes[2].endDirection = { 0, 0, -1 };
    for (std::size_t k = 0; k < pipes.size(); ++k) {
        pipes[k].radius = 20.0F;
        pipes[k].lengthMm = k == 2U ? polylineLength(pipes[k].points) : 720.0F;
        pipes[k].startLead = pipes[k].endLead = k == 2U ? 0.0F : 30.0F;
    }
    const auto clear = pipes[2].points;
    const std::vector<EngineSolid> solids { boxBetween({ -140, -20, -20 }, { -100, 20, 20 }) };
    relaxRoutes(pipes, {}, solids);
    for (std::size_t k = 0; k < 2U; ++k) {
        const auto& pipe = pipes[k];
        const auto label = "router pipe " + std::to_string(k);
        require(std::abs(polylineLength(pipe.points) - 720.0F) < 0.01F * 720.0F, label + " keeps its length");
        require(tightestBend(pipe.points, 40.0F) >= 1.0F, label + " bends no tighter than one diameter ("
                                                              + std::to_string(tightestBend(pipe.points, 40.0F)) + ")");
        for (const auto& point : pipe.points) {
            require(tubeContact(point, 20.0F, pipes[1U - k].points, nullptr, 20.0F).depth < 0.5F,
                    label + " no longer passes through the other");
            require(signedDistance(solids.front(), point) > 19.5F, label + " stays out of the box");
        }
    }
    require(length(pipes[0].points.front() - Vec3 { -300, 0, 0 }) < 1.0e-3F
                && length(pipes[0].points.back() - Vec3 { 300, 0, 0 }) < 1.0e-3F,
            "the router keeps the ends of a pipe");
    float drift = 0.0F;
    for (const auto& point : pipes[2].points) {
        float nearest = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i + 1U < clear.size(); ++i) {
            const auto d = clear[i + 1U] - clear[i];
            const auto t = std::clamp(dot(point - clear[i], d) / dot(d, d), 0.0F, 1.0F);
            nearest = std::min(nearest, length(point - (clear[i] + d * t)));
        }
        drift = std::max(drift, nearest);
    }
    require(drift < 0.5F, "a pipe that already fits stays where it was put (" + std::to_string(drift) + " mm)");
}

/** A rounded prism is closed, faces outwards and stays in the sharp one;
 * a concave outline is filled where it is, not over its hollow. */
void checkRoundedShapes() {
    const auto volume = [](const Mesh& mesh) {
        double six = 0.0;
        for (std::size_t i = 0; i + 2U < mesh.indices.size(); i += 3U) {
            const auto a = mesh.vertices[mesh.indices[i]].position, b = mesh.vertices[mesh.indices[i + 1U]].position,
                       c = mesh.vertices[mesh.indices[i + 2U]].position;
            six += dot(a, cross(b, c));
        }
        return six / 6.0;
    };
    Mesh box;
    appendRoundedBox(box, Mat4::identity(), { 100, 60, 200 }, 10);
    for (const auto& vertex : box.vertices)
        require(std::abs(vertex.position.x) < 50.01F && std::abs(vertex.position.y) < 30.01F
                    && std::abs(vertex.position.z) < 100.01F && std::abs(length(vertex.normal) - 1.0F) < 1.0e-3F,
                "a rounded box stays in its size");
    require(volume(box) > 0.97 * 1.2e6 && volume(box) < 1.2e6,
            "a rounded box holds nearly the sharp one (" + std::to_string(volume(box)) + " mm3)");
    // An L, clockwise: 100 x 100 less a 60 x 60 corner.
    Mesh ell;
    const auto outline = roundedOutline({ { 0, 0 }, { 0, 100 }, { 40, 100 }, { 40, 40 }, { 100, 40 }, { 100, 0 } }, 6);
    appendRoundedExtrusion(ell, Mat4::identity(), outline, 50, 4);
    require(std::abs(volume(ell) / (6400.0 * 50.0) - 1.0) < 0.03,
            "a hollow corner stays hollow (" + std::to_string(volume(ell)) + " mm3)");
}

/** The cast shapes stay in the solids the pipes are routed round, but for a
 * bolt's head: the block and the heads, whatever they are drawn as. */
void checkCastingsInSolids(const EngineConfig& config) {
    const EngineModel3D model(config);
    std::vector<SceneInstance> instances;
    model.pose({}, instances);
    const auto bore = config.cylinders.empty() ? 80.0F : static_cast<float>(config.cylinders.front().boreMm);
    for (const auto& instance : instances) {
        const auto& part = model.parts()[instance.part];
        if (part.material != SceneMaterial::castDetail || config.cycle == EngineCycle::rotary) continue;
        const auto role = model.identify(instance.part).role;
        if (role != PartRole::block) continue;
        float worst = -1.0e9F;
        for (const auto& vertex : part.mesh.vertices) {
            const auto p = instance.transform.transformPoint(vertex.position);
            float nearest = 1.0e9F;
            for (const auto& solid : model.solids()) nearest = std::min(nearest, signedDistance(solid, p));
            worst = std::max(worst, nearest);
        }
        require(worst < 0.12F * bore,
                config.name + ": the block's ribs stay by its solids (" + std::to_string(worst) + " mm out)");
        // The block's own come first; the timing cover's, whose front stands
        // clear of any pipe, after.
        return;
    }
}

int listenersChecked = 0;

/** A camera 4 m behind the drawn tailpipe, along it, hears the first outlet
 * on its acoustic axis; the frame keeps distances from the origin. */
void checkListenerFrame(const EngineConfig& config) {
    const EngineModel3D scene(config);
    const auto frame = ListenerFrame::of(scene);
    const Vec3 probe { 312.0F, -147.0F, 905.0F };
    const auto mapped = frame.acoustic(probe);
    require(std::abs(std::hypot(mapped.x, mapped.y, mapped.z) - 0.001 * length(probe)) < 1.0e-6,
            config.name + ": the listener frame keeps distances");
    require(std::abs(mapped.z - 0.001 * probe.y) < 1.0e-9, config.name + ": up stays up");
    const SceneDuct* outlet = nullptr;
    for (const auto& duct : scene.ducts())
        if (duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::outlet
            && duct.centreline.size() >= 2U) {
            outlet = &duct;
            break;
        }
    if (outlet == nullptr) return;
    const auto tip = outlet->centreline.back();
    auto along = tip - outlet->centreline[outlet->centreline.size() - 2U];
    along.y = 0.0F;
    if (length(along) < 1.0e-3F) return;
    const auto eye = tip + normalise(along) * 4'000.0F;
    const auto heard = frame.acoustic(eye);
    const auto& path = config.exhaustPaths.front();
    auto source = path.acousticPositionM;
    auto axis = path.acousticAxis;
    if (path.network)
        for (const auto& component : path.network->components)
            if (component.type == ExhaustComponentType::outlet) {
                source = component.acousticPositionM;
                axis = component.acousticAxis;
                break;
            }
    const auto dx = heard.x - source.x;
    const auto dy = heard.y - source.y;
    const auto cosine = (dx * axis.x + dy * axis.y)
        / std::max(1.0e-9, std::hypot(dx, dy) * std::hypot(axis.x, axis.y));
    std::cout << "  " << config.name << ": camera behind the drawn tailpipe at " << std::hypot(dx, dy)
              << " m from the outlet, cosine to its acoustic axis " << cosine << "\n";
    require(cosine > 0.9, config.name + ": a camera behind the drawn tailpipe is on the outlet's acoustic axis");
    ++listenersChecked;
}

int sourcesChecked = 0;
int inletDuctsChecked = 0;

/** Every outlet the exhaust compiles finds the tip drawn for it, every intake
 * path its drawn mouth, and a drawn turbo its place: the sound radiates from
 * where the picture shows the opening. */
void checkSoundSources(const EngineConfig& config) {
    const EngineModel3D scene(config);
    const auto frame = ListenerFrame::of(scene);
    const auto sources = frame.sources(scene);
    const auto graph = ExhaustGraph::makeForEngine(config);
    std::size_t outlets = 0;
    for (const auto& node : graph.nodes()) {
        if (node.type != ExhaustNodeType::outlet) continue;
        ++outlets;
        const auto placed = std::find_if(sources.exhaustOutlets.begin(), sources.exhaustOutlets.end(),
                                         [&node](const auto& placement) {
                                             return placement.pathIndex == node.pathIndex
                                                 && placement.componentId == node.sourceComponentId;
                                         });
        require(placed != sources.exhaustOutlets.end(),
                config.name + ": outlet " + std::to_string(node.sourceComponentId) + " of path "
                    + std::to_string(node.pathIndex) + " has a drawn place");
        // Its drawn tip, and the direction out of it.
        const auto drawn = std::find_if(scene.ducts().begin(), scene.ducts().end(), [&](const SceneDuct& duct) {
            return duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::outlet
                && duct.pathId == config.exhaustPaths[node.pathIndex].id
                && (node.sourceComponentId == 0U || duct.elementId == node.sourceComponentId);
        });
        require(drawn != scene.ducts().end() && drawn->centreline.size() >= 2U, config.name + ": the outlet is drawn");
        const auto tip = frame.acoustic(drawn->centreline.back());
        const auto before = frame.acoustic(drawn->centreline[drawn->centreline.size() - 2U]);
        const AcousticPoint3M out { tip.x - before.x, tip.y - before.y, tip.z - before.z };
        require(std::hypot(placed->positionM.x - tip.x, placed->positionM.y - tip.y, placed->positionM.z - tip.z) < 1.0e-6,
                config.name + ": an outlet sounds from its drawn tip");
        require((placed->axis.x * out.x + placed->axis.y * out.y + placed->axis.z * out.z)
                        / std::hypot(out.x, out.y, out.z) > 0.999,
                config.name + ": an outlet sounds along its drawn axis");
        require(std::hypot(tip.x, tip.y, tip.z) > 0.2, config.name + ": a drawn tailpipe is away from the origin");
    }
    require(outlets > 0 && sources.exhaustOutlets.size() == outlets,
            config.name + ": one drawn place per compiled outlet");
    const auto intakePaths = std::max<std::size_t>(1U, config.intakePaths.size());
    for (std::uint32_t path = 0; path < intakePaths; ++path) {
        const auto mouths = std::count_if(sources.intakeMouths.begin(), sources.intakeMouths.end(),
                                          [path](const auto& placement) { return placement.pathIndex == path; });
        require(mouths == 1, config.name + ": intake path " + std::to_string(path) + " has one drawn mouth");
    }
    for (const auto& mouth : sources.intakeMouths) {
        require(std::hypot(mouth.positionM.x, mouth.positionM.y, mouth.positionM.z) > 0.05,
                config.name + ": a drawn intake mouth is away from the origin");
        // With an open inlet duct, the mouth is its open end, the air coming in
        // along it.
        const auto pathId = config.intakePaths.empty() ? 1U : config.intakePaths[mouth.pathIndex].id;
        for (const auto& duct : scene.ducts()) {
            if (duct.kind != DuctKind::intakeInletDuct || !duct.opensToAtmosphere || duct.pathId != pathId
                || duct.centreline.size() < 2U)
                continue;
            const auto open = frame.acoustic(duct.centreline.front());
            const auto inward = frame.acoustic(duct.centreline[1]);
            const AcousticPoint3M out { open.x - inward.x, open.y - inward.y, open.z - inward.z };
            require(std::hypot(mouth.positionM.x - open.x, mouth.positionM.y - open.y, mouth.positionM.z - open.z) < 1.0e-6,
                    config.name + ": an inlet duct sounds from its open end");
            require((mouth.axis.x * out.x + mouth.axis.y * out.y + mouth.axis.z * out.z) / std::hypot(out.x, out.y, out.z)
                        > 0.999,
                    config.name + ": an inlet duct sounds out of its open end");
            ++inletDuctsChecked;
        }
    }
    require(sources.forcedInductionM.has_value() == (scene.turbo().placed || scene.supercharger().placed),
            config.name + ": a drawn turbo or supercharger sounds from its place");
    ++sourcesChecked;
}

void checkCrankClock() {
    // Constant 3,000 rpm sampled at 30 Hz, displayed at 144 Hz.
    CrankClock clock;
    const auto rpm = 3'000.0;
    const auto exact = [rpm](double t) { return wrapCycleDegrees(123.0 + rpm * 6.0 * t); };
    double lastSample = -1.0;
    double previous = 0.0;
    for (int frame = 0; frame < 144 * 2; ++frame) {
        const auto t = frame / 144.0;
        if (t - lastSample >= 1.0 / 30.0) {
            clock.observe(t, exact(t), rpm, 1.0);
            lastSample = t;
        }
        const auto angle = clock.advance(t);
        if (frame > 0) {
            const auto step = wrapCycleDegrees(angle - previous);
            require(std::abs(step - rpm * 6.0 / 144.0) < 1.0,
                    "a steady engine turns by the same angle every frame");
        }
        if (t > 0.5) {
            const auto error = std::abs(wrapCycleDegrees(angle - exact(t) + 360.0) - 360.0);
            require(error < 0.5, "the drawn crank angle matches the simulated one in real time");
        }
        previous = angle;
    }

    // A speed change between samples is absorbed without a jump.
    CrankClock ramp;
    double simAngle = 0.0, simRpm = 1'000.0;
    lastSample = -1.0;
    previous = 0.0;
    for (int frame = 0; frame < 144 * 3; ++frame) {
        const auto t = frame / 144.0;
        // Exact integral of a linear ramp, so the reported rpm is the true speed.
        const auto previousRpm = simRpm;
        simRpm = 1'000.0 + 2'000.0 * t;
        simAngle = wrapCycleDegrees(simAngle + 0.5 * (previousRpm + simRpm) * 6.0 / 144.0);
        if (t - lastSample >= 1.0 / 30.0) {
            ramp.observe(t, simAngle, simRpm, 1.0);
            lastSample = t;
        }
        const auto angle = ramp.advance(t);
        if (t > 0.5) {
            const auto error = std::abs(wrapCycleDegrees(angle - simAngle + 360.0) - 360.0);
            require(error < 1.0, "the clock follows an accelerating engine (error " + std::to_string(error) + " deg)");
            require(wrapCycleDegrees(angle - previous) < 2.0 * simRpm * 6.0 / 144.0,
                    "an accelerating engine never jumps ahead");
        }
        previous = angle;
    }

    // Slow motion replays the current speed, freeze holds, pause stops.
    CrankClock slow;
    slow.observe(0.0, 0.0, 4'000.0, 1.0);
    (void)slow.advance(0.0);
    slow.setPlaybackFactor(1.0 / 250.0);
    const auto start = slow.advance(0.0);
    const auto end = slow.advance(0.1);
    require(std::abs(wrapCycleDegrees(end - start) - 4'000.0 * 6.0 / 250.0 * 0.1) < 1.0e-6,
            "1:250 turns the crank 250 times slower than the engine");
    slow.setPlaybackFactor(0.0);
    require(slow.advance(0.2) == slow.advance(0.3), "freeze holds the crank still");
    CrankClock paused;
    paused.observe(0.0, 90.0, 4'000.0, 0.0);
    require(paused.advance(0.0) == paused.advance(0.2), "a paused simulation does not turn the crank");
}
/** The world direction a posed part's local +Y points along. */
[[nodiscard]] Vec3 localY(const Mat4& m) { return normalise({ m.at(0, 1), m.at(1, 1), m.at(2, 1) }); }

/** What the cycle and the controls move (analysis 2026-11-19, part D): the
    cams at half the crank's speed with their lobes on the valves, the spark
    and the sprays only under the strobe, the throttle, exhaust valve,
    wastegate, blow-off valve and nitrous kit following their state. */
void checkCycleAndControls(const EngineCatalogLoadResult& catalogue) {
    const auto named = [&](const std::string& part) -> const EngineConfig& {
        const auto entry = std::find_if(catalogue.entries.begin(), catalogue.entries.end(),
            [&](const auto& item) { return item.config.name.find(part) != std::string::npos; });
        require(entry != catalogue.entries.end(), "the catalogue has " + part);
        return entry->config;
    };
    std::vector<SceneInstance> posed;
    {
        const auto& config = named("K20A");
        const EngineModel3D model(config);
        require(model.camshafts().size() == 2U, "a twin-cam four has an intake and an exhaust cam");
        // The lobe over cylinder 1's valves points at its deck at the lift's
        // peak, and a variable timing advance turns it there that much earlier.
        for (const auto& cam : model.camshafts()) {
            const auto& cams = model.camshaftsOf(0);
            const auto peak = cam.exhaust ? 360.0 - cams.exhaustCenterlineDegrees : 360.0 + cams.intakeCenterlineDegrees;
            const auto deck = model.probe(0, 0.0).deckCentre;
            for (const auto advance : { 0.0, 30.0 }) {
                ScenePoseInput input;
                input.crankAngleDegrees = config.cylinders.front().crankOffsetDegrees + peak - advance;
                (cam.exhaust ? input.exhaustCamAdvanceDegrees : input.intakeCamAdvanceDegrees).fill(static_cast<float>(advance));
                model.pose(input, posed);
                const auto& mesh = model.parts()[cam.part].mesh;
                const auto z = model.probe(0, 0.0).deckCentre.z;
                float reach = 0.0F;
                Vec3 nose {};
                for (const auto& vertex : mesh.vertices) {
                    if (std::abs(vertex.position.z - z) > 0.3F * static_cast<float>(config.cylinders.front().boreMm)) continue;
                    const auto p = posed[cam.part].transform.transformPoint(vertex.position) - cam.centre;
                    const auto r = std::hypot(p.x, p.y);
                    if (r > reach) { reach = r; nose = { p.x, p.y, 0.0F }; }
                }
                const auto towards = normalise(Vec3 { deck.x - cam.centre.x, deck.y - cam.centre.y, 0.0F });
                std::cout << "EngineModel3D: " << (cam.exhaust ? "exhaust" : "intake") << " lobe at peak lift, advance "
                          << advance << ": " << std::acos(std::clamp(dot(normalise(nose), towards), -1.0F, 1.0F)) * 180.0F / std::numbers::pi_v<float>
                          << " deg off the deck\n";
                require(dot(normalise(nose), towards) > std::cos(20.0F * std::numbers::pi_v<float> / 180.0F),
                        "a cam's lobe points at its valve at the lift's peak, with its timing advance");
            }
            // Half the crank's speed: a crank turn turns the cam by half a turn.
            require(std::abs(std::remainder(model.camshaftRadians(360.0, 0.0) - model.camshaftRadians(0.0, 0.0), 2.0F * std::numbers::pi_v<float>))
                        > 0.99F * std::numbers::pi_v<float>, "a cam turns half a turn for each crank turn");
        }
        // VTEC's pin slides in with the high cam.
        require(model.vtecPinPart(0) != 0xFFFFU, "VTEC draws its lock pin");
        ScenePoseInput low, high;
        high.vtecHighCylinderMask = 1U;
        model.pose(low, posed);
        const auto rest = posed[model.vtecPinPart(0)].transform.transformPoint({});
        model.pose(high, posed);
        require(length(posed[model.vtecPinPart(0)].transform.transformPoint({}) - rest) > 1.0F,
                "VTEC's pin slides when the high cam engages");

        // The spark and the spray: only under the strobe, the spark just after
        // its commanded advance, the spray while the injector is open.
        require(model.sparkPart(0) != 0xFFFFU && model.sprayPart(0) != 0xFFFFU, "a spark and a spray are drawn");
        ScenePoseInput input;
        input.sparkEnabled = true;
        input.ignitionAdvanceDegrees = 30.0;
        input.injectorDuty.fill(0.3F);
        const auto sparkAt = config.cylinders.front().crankOffsetDegrees + 720.0 - 30.0
            + config.cylinders.front().ignitionOffsetDegrees + 5.0;
        input.crankAngleDegrees = sparkAt;
        model.pose(input, posed);
        require(posed[model.sparkPart(0)].intensity == 0.0F, "no spark outside the strobe");
        input.cycleDetail = true;
        model.pose(input, posed);
        require(posed[model.sparkPart(0)].intensity > 0.5F, "the spark shows under the strobe just after its advance");
        input.crankAngleDegrees = sparkAt + 60.0;
        model.pose(input, posed);
        require(posed[model.sparkPart(0)].intensity == 0.0F, "the spark is out 60 degrees later");
        const auto sprayShown = [&](double angle, bool strobe) {
            input.cycleDetail = strobe;
            input.crankAngleDegrees = config.cylinders.front().crankOffsetDegrees + angle;
            model.pose(input, posed);
            const auto& m = posed[model.sprayPart(0)].transform;
            return std::abs(m.at(0, 1)) + std::abs(m.at(1, 1)) + std::abs(m.at(2, 1)) > 0.1F;
        };
        const auto start = config.injection.startAngleDegrees;
        require(sprayShown(start + 10.0, true), "the spray shows while the injector is open, under the strobe");
        require(!sprayShown(start + 10.0, false), "no spray outside the strobe");
        require(!sprayShown(start + 0.31 * 720.0 + 20.0, true), "no spray once the injector has closed");

        // The throttle plate: a few degrees off shut at rest, edge on wide open.
        const auto plate = std::find_if(model.controlParts().begin(), model.controlParts().end(),
            [](const EngineModel3D::ControlPart& part) { return part.kind == EngineModel3D::ControlPart::Kind::throttlePlate; });
        require(plate != model.controlParts().end(), "the throttle body carries its plate");
        for (const auto throttle : { 0.0, 1.0 }) {
            ScenePoseInput opening;
            opening.throttle = throttle;
            model.pose(opening, posed);
            const auto facing = std::abs(dot(localY(posed[plate->part].transform), plate->normal));
            require(throttle == 0.0 ? facing > 0.98F : facing < 0.02F, "the throttle plate turns with the throttle");
        }
        require(std::none_of(model.controlParts().begin(), model.controlParts().end(),
                    [](const EngineModel3D::ControlPart& part) { return part.kind == EngineModel3D::ControlPart::Kind::wastegate; }),
                "an atmospheric engine has no wastegate");
    }
    {
        // The active exhaust valve's butterfly: shut across its pipe, open
        // along it.
        auto config = named("K20A");
        // The Equipment window's fit: a valved bypass beside the silencer.
        require(ExhaustNetworkEditor::fitSilencerBypass(config).empty(), "K20A's silencer takes a valved bypass");
        const EngineModel3D model(config);
        const auto valve = std::find_if(model.controlParts().begin(), model.controlParts().end(),
            [](const EngineModel3D::ControlPart& part) { return part.kind == EngineModel3D::ControlPart::Kind::exhaustValve; });
        require(valve != model.controlParts().end(), "an active exhaust valve is drawn");
        for (const auto stroke : { 0.0, 1.0 }) {
            ScenePoseInput input;
            input.exhaustValveStroke = stroke;
            model.pose(input, posed);
            const auto facing = std::abs(dot(localY(posed[valve->part].transform), valve->normal));
            require(stroke == 0.0 ? facing > 0.99F : facing < 0.01F, "the exhaust valve opens with its stroke");
        }
        // The nitrous kit: drawn only when fitted, its spray only while it
        // sprays.
        config.nitrous.fitted = true;
        const EngineModel3D kit(config);
        const auto spray = std::find_if(kit.controlParts().begin(), kit.controlParts().end(),
            [](const EngineModel3D::ControlPart& part) { return part.kind == EngineModel3D::ControlPart::Kind::nitrousSpray; });
        require(spray != kit.controlParts().end(), "a fitted nitrous kit sprays behind the throttle");
        require(kit.parts().size() > model.parts().size() + 1U, "a fitted nitrous kit draws its bottle and plate");
        ScenePoseInput input;
        kit.pose(input, posed);
        require(posed[spray->part].intensity == 0.0F, "no nitrous spray while the kit is off");
        input.nitrousMassFlowKgPerSecond = 0.05;
        kit.pose(input, posed);
        require(posed[spray->part].intensity > 0.1F, "the nitrous spray shows while it flows");
    }
    {
        // A turbocharger's wastegate flap lifts with its opening.
        const auto& config = named("2JZ");
        const EngineModel3D model(config);
        const auto flap = std::find_if(model.controlParts().begin(), model.controlParts().end(),
            [](const EngineModel3D::ControlPart& part) { return part.kind == EngineModel3D::ControlPart::Kind::wastegate; });
        require(flap != model.controlParts().end(), "a turbocharger carries its wastegate flap");
        ScenePoseInput input;
        model.pose(input, posed);
        const auto shut = localY(posed[flap->part].transform);
        input.wastegateOpening = 1.0;
        model.pose(input, posed);
        const auto open = localY(posed[flap->part].transform);
        const auto turned = std::acos(std::clamp(dot(shut, open), -1.0F, 1.0F)) * 180.0F / std::numbers::pi_v<float>;
        require(std::abs(turned - 45.0F) < 1.0F, "the wastegate flap lifts 45 degrees wide open");
        // Its actuator's rod runs outside the drawn housings, open or shut
        // (it crossed the turbine's, owner report 2026-11-19): along it, no
        // housing vertex at the same place along the shaft and the same
        // bearing lies farther out than the rod.
        const auto& turbo = model.turbos()[static_cast<std::size_t>(flap->turbo)];
        const auto shaft = turbo.axis;
        const auto across = normalise(cross(shaft, std::abs(shaft.y) < 0.9F ? Vec3 { 0.0F, 1.0F, 0.0F } : Vec3 { 1.0F, 0.0F, 0.0F }));
        const auto cylindrical = [&](Vec3 p) {
            const auto r = p - turbo.turbineCentre;
            const auto along = dot(r, shaft);
            const auto radial = r - shaft * along;
            return std::array<float, 3> { along, length(radial),
                                          std::atan2(dot(radial, cross(shaft, across)), dot(radial, across)) };
        };
        int rods = 0;
        for (std::uint16_t part = 0; part < model.parts().size(); ++part) {
            if (!model.controlPiece(part) || part == flap->part || part == flap->body) continue;
            if (model.identify(part).role != PartRole::turbo || model.parts()[part].mesh.vertices.size() > 64U) continue;
            ++rods;
            for (const auto opening : { 0.0, 1.0 }) {
                input.wastegateOpening = opening;
                model.pose(input, posed);
                Vec3 low {}, high {};
                float lowAlong = 1.0e9F, highAlong = -1.0e9F;
                for (const auto& vertex : model.parts()[part].mesh.vertices) {
                    const auto p = posed[part].transform.transformPoint(vertex.position);
                    if (dot(p, shaft) < lowAlong) { lowAlong = dot(p, shaft); low = p; }
                    if (dot(p, shaft) > highAlong) { highAlong = dot(p, shaft); high = p; }
                }
                float clearance = 1.0e9F;
                for (int s = 0; s <= 40; ++s) {
                    const auto rod = cylindrical(low + (high - low) * (static_cast<float>(s) / 40.0F));
                    for (std::uint16_t housing = 0; housing < model.parts().size(); ++housing) {
                        if (model.parts()[housing].material != SceneMaterial::turboHousing || model.controlPiece(housing)
                            || model.identify(housing).turbo != flap->turbo)
                            continue;
                        for (const auto& vertex : model.parts()[housing].mesh.vertices) {
                            const auto h = cylindrical(posed[housing].transform.transformPoint(vertex.position));
                            if (std::abs(h[0] - rod[0]) > 6.0F
                                || std::abs(std::remainder(h[2] - rod[2], 2.0F * std::numbers::pi_v<float>)) > 0.17F)
                                continue;
                            clearance = std::min(clearance, rod[1] - h[1]);
                        }
                    }
                }
                std::cout << "EngineModel3D: 2JZ wastegate rod " << clearance << " mm outside its housings\n";
                require(clearance > 0.0F, "the wastegate's rod runs outside the turbocharger's housings");
            }
        }
        require(rods == 1, "the wastegate's actuator has its rod");
    }
    {
        // A radial's valve train (it drew none, owner report 2026-11-19): a
        // cam ring at the crankcase's nose whose lobe meets each cylinder's
        // tappet at that valve's peak lift, a pushrod and a rocker per valve
        // that move with it.
        const auto& config = named("Radial");
        const EngineModel3D model(config);
        std::vector<std::uint16_t> rings, rockers;
        for (std::size_t part = 0; part < model.parts().size(); ++part) {
            const auto identity = model.identify(static_cast<std::uint16_t>(part));
            if (identity.role != PartRole::camshaft) continue;
            (identity.cylinder < 0 ? rings : rockers).push_back(static_cast<std::uint16_t>(part));
        }
        require(rings.size() == 2U, "a radial has an intake and an exhaust cam track");
        require(rockers.size() == 4U * model.cylinderCount(), "a radial has a pushrod and a rocker per valve");
        const auto centre = (model.probe(0, 0.0).bigEnd + model.probe(0, 180.0).bigEnd) * 0.5F;
        for (const auto ring : rings) {
            const auto exhaust = model.identify(ring).exhaust;
            for (std::size_t c = 0; c < model.cylinderCount(); ++c) {
                const auto& cams = model.camshaftsOf(c);
                const auto peak = exhaust ? 360.0 - cams.exhaustCenterlineDegrees : 360.0 + cams.intakeCenterlineDegrees;
                ScenePoseInput input;
                input.crankAngleDegrees = config.cylinders[c].crankOffsetDegrees + peak;
                model.pose(input, posed);
                float reach = 0.0F, best = -1.0F;
                for (const auto& vertex : model.parts()[ring].mesh.vertices) {
                    const auto p = posed[ring].transform.transformPoint(vertex.position) - centre;
                    reach = std::max(reach, std::hypot(p.x, p.y));
                }
                const auto axis = model.probe(c, 0.0).axis;
                for (const auto& vertex : model.parts()[ring].mesh.vertices) {
                    const auto p = posed[ring].transform.transformPoint(vertex.position) - centre;
                    if (std::hypot(p.x, p.y) < 0.999F * reach) continue;
                    best = std::max(best, dot(normalise(Vec3 { p.x, p.y, 0.0F }), normalise(Vec3 { axis.x, axis.y, 0.0F })));
                }
                require(best > std::cos(5.0F * std::numbers::pi_v<float> / 180.0F),
                        "a radial's cam lobe meets cylinder " + std::to_string(c + 1U) + "'s tappet at its peak lift");
            }
        }
        ScenePoseInput shut, open;
        const auto& cams = model.camshaftsOf(0);
        shut.crankAngleDegrees = config.cylinders.front().crankOffsetDegrees;
        open.crankAngleDegrees = config.cylinders.front().crankOffsetDegrees + 360.0 + cams.intakeCenterlineDegrees;
        std::vector<SceneInstance> openPose;
        model.pose(shut, posed);
        model.pose(open, openPose);
        int moved = 0;
        for (const auto part : rockers)
            if (model.identify(part).cylinder == 0
                && length(openPose[part].transform.transformPoint(model.parts()[part].mesh.vertices.front().position)
                          - posed[part].transform.transformPoint(model.parts()[part].mesh.vertices.front().position)) > 1.0F)
                ++moved;
        require(moved >= 2, "a radial's intake pushrod and rocker move as its valve opens");
    }
}

} // namespace

/** A two-stroke is drawn as one is built (owner's report 2026-10-24: its
    exhaust left from the head, its carburettor faced the barrel and a pipe ran
    from it to the crankcase). The exhaust leaves from its window in the
    barrel; a reed on the crankcase feeds it below the barrel, a cylinder port
    through the barrel's back; the transfers rise in the flanks; a power valve
    is a blade that drops into the port's roof as it shuts. */
void checkTwoStrokeDrawing(EngineConfig config) {
    const auto label = config.name + ": ";
    config.twoStroke.powerValveClosedExhaustPortOpenDegrees = config.twoStroke.exhaustPortOpenDegrees + 10.0;
    config.twoStroke.powerValveOpeningStartRpm = 5'000.0;
    config.twoStroke.powerValveFullyOpenRpm = 8'000.0;
    for (const auto intake : { TwoStrokeIntake::crankcaseReed, TwoStrokeIntake::cylinderPort }) {
        config.twoStroke.intake = intake;
        const EngineModel3D model(config);
        for (std::size_t c = 0; c < model.cylinderCount(); ++c) {
            const auto bore = static_cast<float>(config.cylinders[c].boreMm);
            const auto stroke = static_cast<float>(config.cylinders[c].strokeMm);
            const auto probe = model.probe(c, 0.0);
            const auto crank = (probe.bigEnd + model.probe(c, 180.0).bigEnd) * 0.5F;
            const auto axis = probe.axis;
            const auto deck = dot(probe.deckCentre - crank, axis);
            const auto& exhaust = model.exhaustPorts()[c];
            const auto& port = model.intakePorts()[c];
            const auto side = normalise(exhaust.inner - crank - axis * dot(exhaust.inner - crank, axis));
            require(dot(exhaust.inner - probe.deckCentre, axis) < -0.25F * stroke,
                    label + "the exhaust leaves from its window in the barrel, not from the head");
            const auto window = port.inner - crank - axis * dot(port.inner - crank, axis);
            require(std::abs(dot(normalise(window), side)) < 0.5F, label + "the transfers open on the bore's flanks");
            const auto height = dot(port.position - crank, axis);
            if (intake == TwoStrokeIntake::crankcaseReed) {
                require(height < 0.5F * deck && dot(port.position - crank, side) < 0.0F,
                        label + "the reed is on the crankcase's back, under the barrel");
            } else {
                require(height > 0.5F * deck && dot(port.position - crank, side) < -0.6F * bore,
                        label + "a cylinder port's carburettor is on the barrel's back");
            }
            const auto blade = model.powerValvePart(c);
            require(blade < model.parts().size() && model.identify(blade).role == PartRole::powerValve,
                    label + "a fitted power valve is drawn and named by a click");
            std::vector<SceneInstance> open, shut;
            ScenePoseInput pose;
            model.pose(pose, open);
            pose.powerValveOpening = 0.0;
            model.pose(pose, shut);
            const auto& a = open[blade].transform.m;
            const auto& b = shut[blade].transform.m;
            const auto travel = dot(Vec3 { b[12] - a[12], b[13] - a[13], b[14] - a[14] }, axis);
            require(travel < -1.0F, label + "shut, the power valve's blade drops into the port's roof");
            // Its housing is cast with the barrel (owner 2026-11-14: a grey
            // box floated over the pipe): every solid the valve adds reaches
            // into the barrel's wall (0.70 bore from the axis).
            auto bare = config;
            bare.twoStroke.powerValveClosedExhaustPortOpenDegrees = 0.0;
            const EngineModel3D unvalved(bare);
            int added = 0;
            for (const auto& solid : model.solids()) {
                const auto known = std::any_of(unvalved.solids().begin(), unvalved.solids().end(),
                    [&solid](const EngineSolid& other) { return length(other.centre - solid.centre) < 0.01F; });
                if (known || solid.shape != EngineSolid::Shape::box) continue;
                const auto offset = solid.centre - crank;
                const auto radial = offset - axis * dot(offset, axis);
                if (length(radial) < 1.0e-3F) continue;
                const auto outward = normalise(radial);
                auto innermost = length(radial);
                for (int k = 0; k < 3; ++k)
                    innermost -= std::abs(dot(solid.axes[static_cast<std::size_t>(k)], outward))
                        * (k == 0 ? solid.half.x : k == 1 ? solid.half.y : solid.half.z);
                // Only this cylinder's: a twin's other barrel stands 1.5 bores
                // along the crank, a V's other bank elsewhere.
                const auto along = normalise(cross(axis, side));
                if (length(radial) > 2.0F * bore || std::abs(dot(offset, axis)) > 3.0F * bore
                    || std::abs(dot(offset, along)) > 0.6F * bore)
                    continue;
                ++added;
                require(innermost < 0.70F * bore, label + "the power valve's housing is cast with the barrel ("
                        + std::to_string(innermost / bore) + " bore from the axis)");
            }
            require(added > 0, label + "the power valve's housing is drawn");
        }
    }
    config.twoStroke.powerValveClosedExhaustPortOpenDegrees = 0.0;
    const EngineModel3D without(config);
    require(without.powerValvePart(0) == 0xFFFFU, label + "without a power valve no blade is drawn");
    // Its plugs stand in its heads (they were left out, owner report 2026-11-19).
    if (config.fuel != FuelType::diesel) {
        bool plug = false;
        for (std::size_t part = 0; part < without.parts().size(); ++part)
            plug = plug || without.identify(static_cast<std::uint16_t>(part)).role == PartRole::sparkPlug;
        require(plug, label + "a two-stroke's spark plugs are drawn");
    }
}

/** An H-pipe is drawn as an H: each side's pipe keeps its lane through its
 *  junction, and the balance pipe crosses between them. Its side branch was
 *  laid out as a fork and a collector: the left pipe stepped aside and the
 *  right one ran down the middle (owner report 2026-10-30). */
/** A rotary's ducts go through its housing: each port starts on the track the
    rotor runs on, exhaust on one side and intake on the other, both by the
    waist opposite the plugs, and comes out of the shell (2026-12-26: they were
    placed over a piston engine's deck, 6 mm above the housing). */
void checkRotaryPorts(const EngineModel3D& model) {
    const auto& config = model.config();
    const auto radius = static_cast<float>(config.rotary.generatingRadiusMm);
    const auto e = static_cast<float>(config.rotary.eccentricityMm);
    const auto offTrack = [&](Vec3 p) {
        float nearest = std::numeric_limits<float>::max();
        for (int step = 0; step < 1'440; ++step) {
            const auto t = std::numbers::pi_v<float> * static_cast<float>(step) / 720.0F;
            const auto x = e * std::cos(3.0F * t) + radius * std::cos(t) - p.x;
            const auto y = e * std::sin(3.0F * t) + radius * std::sin(t) - p.y;
            nearest = std::min(nearest, std::sqrt(x * x + y * y));
        }
        return nearest;
    };
    const auto check = [&](const std::vector<PortAnchor>& ports, float side, const char* what) {
        require(ports.size() == config.cylinders.size() / 3U, config.name + ": one " + what + " port a rotor");
        for (const auto& port : ports) {
            require(offTrack(port.inner) < 1.0F, config.name + ": the " + what + " port opens on the rotor's track ("
                                                     + std::to_string(offTrack(port.inner)) + " mm off it)");
            require(port.inner.x * side > 0.0F && port.inner.y > 0.0F && port.direction.x * side > 0.5F,
                    config.name + ": the " + what + " port is on its own side, away from the plugs");
            require(std::abs(port.position.x) > 1.14F * (radius + e),
                    config.name + ": the " + what + " port comes out of the housing");
        }
    };
    check(model.exhaustPorts(), 1.0F, "exhaust");
    check(model.intakePorts(), -1.0F, "intake");
}

/** No drawn part is mirrored by its pose: the view tells a surface's inside
    from its outside by the winding of its triangles, which a mirror turns. The
    flames are lit the same from both sides. */
void checkPosesKeepHandedness(const EngineModel3D& model) {
    std::vector<SceneInstance> instances;
    for (int step = 0; step < 12; ++step) {
        ScenePoseInput input;
        input.crankAngleDegrees = 90.0 * step;
        model.pose(input, instances);
        for (const auto& instance : instances) {
            if (model.parts()[instance.part].material == SceneMaterial::flame) continue;
            const auto x = instance.transform.transformDirection({ 1.0F, 0.0F, 0.0F });
            const auto y = instance.transform.transformDirection({ 0.0F, 1.0F, 0.0F });
            const auto z = instance.transform.transformDirection({ 0.0F, 0.0F, 1.0F });
            require(dot(cross(x, y), z) >= 0.0F,
                    model.config().name + ": part " + std::to_string(instance.part) + " is not drawn mirrored");
        }
    }
}

/** A prism's round flank is lit as round, its corners as corners. */
void checkSmoothExtrusion() {
    std::vector<Vec2> circle;
    for (int step = 0; step < 48; ++step) {
        const auto a = 2.0F * std::numbers::pi_v<float> * static_cast<float>(step) / 48.0F;
        circle.push_back({ 10.0F * std::cos(a), 10.0F * std::sin(a) });
    }
    Mesh round, square;
    appendConvexExtrusion(round, Mat4::identity(), circle, 4.0F);
    appendConvexExtrusion(square, Mat4::identity(), { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } }, 4.0F);
    for (const auto& vertex : round.vertices) {
        if (std::abs(vertex.normal.z) > 0.5F) continue;
        const Vec3 out = normalise(Vec3 { vertex.position.x, vertex.position.y, 0.0F });
        require(dot(vertex.normal, out) > 0.99999F, "a round prism's flank is lit as round");
    }
    for (const auto& vertex : square.vertices) {
        const auto largest = std::max({ std::abs(vertex.normal.x), std::abs(vertex.normal.y), std::abs(vertex.normal.z) });
        require(largest > 0.99999F, "a square prism keeps its corners");
    }
}

/** A rotor's faces open onto one port: its pipe leaves from that port, with
    no junction out in the air holding a feeder (owner report 2026-10-30). */
void checkRotaryExhaust(const EngineConfig& config) {
    const EngineModel3D model(config);
    const auto& name = config.name;
    checkDucts(model);
    for (const auto& duct : model.ducts())
        require(duct.kind != DuctKind::exhaustFeeder, name + ": no rotor port is fed into a junction");
    for (std::size_t rotor = 0; rotor < config.cylinders.size() / 3U; ++rotor) {
        const auto face = config.cylinders[3U * rotor].id;
        const auto port = std::find_if(model.exhaustPorts().begin(), model.exhaustPorts().end(),
            [face](const PortAnchor& anchor) { return anchor.cylinderId == face; });
        require(port != model.exhaustPorts().end(), name + ": each rotor has an exhaust port");
        const auto leaves = std::any_of(model.ducts().begin(), model.ducts().end(), [&](const SceneDuct& duct) {
            return duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::pipe
                && !duct.centreline.empty() && length(duct.centreline.front() - port->position) < port->diameterMm;
        });
        require(leaves, name + ": rotor " + std::to_string(rotor + 1) + "'s pipe leaves from its port");
    }
    checkRotaryPorts(model);
}

/** The exhaust port is drawn at the diameter the port editor shows, on a
 *  four-stroke, a rotary and a two-stroke, and its primary flares from it to
 *  its own bore (owner 2026-11-30: a 36 mm primary on a port read 25 mm, a
 *  step where they met, a two-stroke's and a rotary's ports drawn at a share
 *  of the bore whatever was set). */
void checkExhaustPortsMeetTheirPipes(const EngineCatalogLoadResult& catalogue) {
    const auto engine = [&catalogue](const std::string& name) -> const EngineConfig* {
        for (const auto& entry : catalogue.entries)
            if (entry.config.name.find(name) != std::string::npos) return &entry.config;
        return nullptr;
    };
    const auto* k20 = engine("K20A");
    require(k20 != nullptr, "the catalogue has the K20A");
    {
        const EngineModel3D model(*k20);
        const auto port = exhaustPortDiameterMm(*k20);
        require(port.has_value(), "the K20A's port reads a diameter");
        const auto& anchor = model.exhaustPorts().front();
        require(std::abs(anchor.diameterMm - *port) < 0.01, "the K20A's port is drawn at the diameter shown");
        const auto primary = std::find_if(model.ducts().begin(), model.ducts().end(), [&](const SceneDuct& duct) {
            return duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::pipe
                && duct.centreline.size() >= 2U && duct.radii.size() == duct.centreline.size()
                && length(duct.centreline.front() - anchor.position) < 1.0F;
        });
        require(primary != model.ducts().end(), "the K20A's primary starts on its port");
        std::cout << "EngineModel3D: K20A port " << anchor.diameterMm << " mm, primary " << 2.0F * primary->radii.back()
                  << " mm, drawn from " << 2.0F * primary->radii.front() << " mm\n";
        require(std::abs(primary->radii.back() - 0.5F * anchor.diameterMm) > 2.0F,
                "the K20A's primary is not the port's size (else nothing is checked)");
        require(std::abs(primary->radii.front() - 0.5F * anchor.diameterMm) < 0.2F,
                "the primary starts at its port's bore, no step");
        for (std::size_t k = 1; k < primary->radii.size(); ++k)
            require(std::abs(primary->radii[k] - primary->radii[k - 1U]) < 0.25F * primary->radii.back(),
                    "and flares smoothly to its own");
    }
    const auto* rotary = engine("13B");
    require(rotary != nullptr, "the catalogue has the 13B");
    {
        const auto port = exhaustPortDiameterMm(*rotary);
        require(port.has_value(), "a rotary's port reads a diameter");
        auto narrower = *rotary;
        require(setExhaustPortDiameterMm(narrower, 0.9 * *port).empty(), "a rotary's port is set as a four-stroke's");
        const EngineModel3D before(*rotary);
        const EngineModel3D after(narrower);
        require(std::abs(before.exhaustPorts().front().diameterMm - *port) < 0.01
                    && std::abs(after.exhaustPorts().front().diameterMm - 0.9 * *port) < 0.01,
                "a rotary's port is drawn at the diameter set");
    }
    for (const auto& entry : catalogue.entries) {
        if (entry.config.cycle != EngineCycle::twoStroke || entry.config.cylinders.empty()) continue;
        const EngineModel3D model(entry.config);
        if (model.exhaustPorts().empty()) continue;
        const auto& cylinder = entry.config.cylinders.front();
        const auto round = std::sqrt(4.0 * exhaustPortsGeometricAreaMm2(entry.config.twoStroke, cylinder)
            / std::numbers::pi);
        const auto drawn = static_cast<double>(model.exhaustPorts().front().diameterMm);
        require(std::abs(drawn - std::clamp(round, 0.2 * cylinder.boreMm, 0.8 * cylinder.boreMm)) < 0.05,
                entry.config.name + ": a two-stroke's port is drawn as the round hole of its window");
    }
}

void checkRotaryExhausts(const EngineCatalogLoadResult& catalogue) {
    for (const auto& entry : catalogue.entries)
        if (entry.config.cycle == EngineCycle::rotary) checkRotaryExhaust(entry.config);
    EngineSpec spec;
    spec.name = "Designed three-rotor";
    spec.cycle = EngineCycle::rotary;
    spec.use = EngineUse::sportCar;
    spec.cylinderCount = 3;
    spec.displacementLitres = 1.962;
    const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value(), "a three-rotor designs: " + designed.error);
    checkRotaryExhaust(*designed.config);
}

/** A single has no collector: its turbo is drawn where the one primary ends,
    where the simulator puts its turbine, and clicks as a turbocharger (it was
    not drawn at all, so its settings could not be reached). */
void checkSingleCylinderTurbo() {
    EngineSpec spec;
    spec.name = "Designed turbo single";
    spec.use = EngineUse::roadMotorcycle;
    spec.cylinderCount = 1;
    spec.displacementLitres = 0.5;
    spec.induction = Induction::turbocharged;
    const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value(), "a turbo single designs: " + designed.error);
    const EngineModel3D model(*designed.config);
    require(model.turbos().size() == 1U && model.turbo().placed, "a single's turbo is drawn");
    const auto& turbo = model.turbo();
    // The primary, the duct its port opens into, ends on the turbine's inlet.
    const auto primary = std::find_if(model.ducts().begin(), model.ducts().end(), [&](const SceneDuct& duct) {
        return duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::pipe
            && duct.centreline.size() >= 2U && length(duct.centreline.front() - model.exhaustPorts().front().position) < 1.0F;
    });
    require(primary != model.ducts().end(), "the single's primary is drawn from its port");
    require(!turbo.scroll.empty() && length(primary->centreline.back() - turbo.scroll.front()) < 2.0F,
            "the single's primary ends on the turbine");
    auto clickable = 0;
    for (std::uint16_t part = 0; part < model.parts().size(); ++part)
        if (model.identify(part).role == PartRole::turbo) ++clickable;
    require(clickable > 0, "a click on the single's turbo names it");
    const auto invalid = validateEngineConfig(*designed.config);
    require(!invalid, "the turbo single is valid (" + invalid.value_or("") + ")");
}

void checkHPipeDrawing() {
    EngineSpec spec;
    spec.name = "Designed H-pipe V8";
    spec.use = EngineUse::sportCar;
    spec.layout = EngineLayout::vLayout;
    spec.cylinderCount = 8;
    spec.displacementLitres = 5.0;
    spec.exhaustSystem = ExhaustSystem::dualHPipe;
    const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value(), "an H-pipe V8 designs: " + designed.error);
    const EngineModel3D model(*designed.config);
    const auto duct = [&](std::uint32_t id) -> const SceneDuct& {
        const auto found = std::find_if(model.ducts().begin(), model.ducts().end(), [id](const SceneDuct& candidate) {
            return candidate.kind == DuctKind::exhaustComponent && candidate.elementId == id
                && candidate.centreline.size() >= 2U;
        });
        require(found != model.ducts().end(), "the H's pipe " + std::to_string(id) + " is drawn");
        return *found;
    };
    const auto across = [](Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y); };
    const auto& leftFront = duct(400);
    const auto& rightFront = duct(401);
    const auto& leftRear = duct(500);
    const auto& rightRear = duct(501);
    const auto& balance = duct(460);
    const auto lanes = across(leftFront.centreline.back(), rightFront.centreline.back());
    const auto bore = 2.0F * rightRear.radii.front();
    const auto leftStep = across(leftFront.centreline.back(), leftRear.centreline.front());
    const auto rightStep = across(rightFront.centreline.back(), rightRear.centreline.front());
    const auto crossing = across(balance.centreline.front(), balance.centreline.back());
    std::cout << "  H-pipe: lanes " << lanes << " mm apart, rear pipes step " << leftStep << " / " << rightStep
              << " mm, balance pipe spans " << crossing << " mm\n";
    require(lanes > 2.0F * bore, "the two sides run in lanes of their own");
    require(leftStep < 0.25F * bore && rightStep < 0.25F * bore, "each side's pipe keeps its lane through the H");
    require(crossing > lanes - 2.0F * bore, "the balance pipe crosses from one side to the other");
}

/** A truck's engine brake cracks the drawn exhaust valve open around firing
    TDC on the cylinders it holds (owner's report 2026-11-09: the valves did
    not move), and leaves the others on their cam. */
void checkEngineBrakeValves() {
    EngineSpec spec;
    spec.name = "Designed truck six";
    spec.fuel = FuelType::diesel;
    spec.use = EngineUse::truck;
    spec.cylinderCount = 6;
    spec.boreMm = 131.0;
    spec.strokeMm = 158.0;
    spec.induction = Induction::turbocharged;
    const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value() && designed.config->engineBrake.fitted,
            "a truck six designs with an engine brake: " + designed.error);
    const EngineModel3D model(*designed.config);
    const auto exhaustValveOffset = [&model](const ScenePoseInput& pose, std::size_t cylinder) {
        std::vector<SceneInstance> instances;
        model.pose(pose, instances);
        const auto part = model.exhaustValvePart(cylinder);
        for (const auto& instance : instances)
            if (instance.part == part) return length(instance.transform.transformPoint({}));
        return -1.0F;
    };
    // The most the brake moves each cylinder's valve over a cycle.
    std::array<float, 6> moved {};
    for (int degree = 0; degree < 720; ++degree) {
        ScenePoseInput plain;
        plain.crankAngleDegrees = degree;
        auto braking = plain;
        braking.engineBrakeCylinders = 2;
        for (std::size_t c = 0; c < 6; ++c)
            moved[c] = std::max(moved[c], exhaustValveOffset(braking, c) - exhaustValveOffset(plain, c));
    }
    std::cout << "  engine brake: exhaust valve opened " << moved[0] << " / " << moved[1] << " mm more on the two "
              << "braking cylinders, " << moved[2] << " on the third\n";
    const auto lift = static_cast<float>(designed.config->engineBrake.valveLiftMm);
    require(std::abs(moved[0] - lift) < 0.05F && std::abs(moved[1] - lift) < 0.05F,
            "a braking cylinder's drawn exhaust valve opens by the brake's lift");
    for (std::size_t c = 2; c < 6; ++c) require(moved[c] < 1.0e-4F, "the others stay on their cam");
}

/**
 * The valves drawn are the valves the simulator runs (review D07, owner's
 * note N16): as many as a side has, up to the four an engine file allows (a
 * fourth was not drawn), at the simulator's diameter, written or derived (the
 * view had its own smaller defaults). Three or four a side stand inside the
 * bore without touching each other or the other side's.
 */
void checkValveHeads() {
    const auto catalogue = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    const auto selected = selectSingleEngineCatalogEntry(catalogue.entries, "K20A");
    require(static_cast<bool>(selected), "the catalogue's K20A");
    struct Head final {
        Vec3 centre;
        float diameter {};
        std::uint32_t sideCount {};
    };
    // Each valve is the same three solids: the vertices of one.
    std::size_t perValve = 0;
    for (const auto& [intakeCount, exhaustCount] : std::array<std::pair<std::uint32_t, std::uint32_t>, 7> {
             { { 1U, 1U }, { 2U, 2U }, { 3U, 3U }, { 4U, 4U }, { 3U, 2U }, { 4U, 1U }, { 2U, 4U } } }) {
        auto config = selected.entry->config;
        for (auto& cylinder : config.cylinders) {
            cylinder.intakeValveCount = intakeCount;
            cylinder.exhaustValveCount = exhaustCount;
        }
        // A written diameter is drawn as written.
        if (intakeCount == 4U && exhaustCount == 1U) config.cylinders.front().exhaustValveDiameterMm = 26.0;
        const EngineModel3D model(config);
        const auto probe = model.probe(0, 0.0);
        const auto bore = static_cast<float>(config.cylinders.front().boreMm);
        std::vector<Head> heads;
        for (const auto intake : { true, false }) {
            const auto& cylinder = config.cylinders.front();
            const auto count = intake ? intakeCount : exhaustCount;
            const auto expected = static_cast<float>(intake ? intakeValveDiameterMm(cylinder)
                                                            : exhaustValveDiameterMm(cylinder));
            const auto& mesh = model.parts()[intake ? model.intakeValvePart(0) : model.exhaustValvePart(0)].mesh;
            if (perValve == 0) perValve = mesh.vertices.size();
            require(mesh.vertices.size() == count * perValve,
                    std::to_string(count) + " valves a side are drawn as " + std::to_string(count));
            for (std::size_t valve = 0; valve < count; ++valve) {
                // The head: its seat ring is the widest of the valve's solids
                // near the deck (the spring retainer stands 0.62 bore up).
                float widest = 0.0F;
                Head head;
                for (std::size_t i = valve * perValve; i < (valve + 1U) * perValve; ++i)
                    for (std::size_t j = i + 1U; j < (valve + 1U) * perValve; ++j) {
                        const auto a = mesh.vertices[i].position;
                        const auto c = mesh.vertices[j].position;
                        if (dot(a - probe.deckCentre, probe.axis) > 0.6F + 0.12F * bore
                            || dot(c - probe.deckCentre, probe.axis) > 0.6F + 0.12F * bore)
                            continue;
                        if (length(a - c) > widest) {
                            widest = length(a - c);
                            head = { (a + c) * 0.5F, widest };
                        }
                    }
                require(std::abs(head.diameter - expected) < 0.01F * expected,
                        "a drawn valve is the simulator's diameter: " + std::to_string(head.diameter) + " mm for "
                            + std::to_string(expected));
                head.sideCount = count;
                heads.push_back(head);
            }
        }
        std::cout << "  valves " << intakeCount << "/" << exhaustCount << " a side: heads "
                  << heads.front().diameter << " / " << heads.back().diameter << " mm on an " << bore << " mm bore\n";
        if (intakeCount <= 2U && exhaustCount <= 2U) continue;
        // On the deck, seen down the bore.
        const auto flat = [&probe](Vec3 point) {
            const auto offset = point - probe.deckCentre;
            return offset - probe.axis * dot(offset, probe.axis);
        };
        // One or two a side keep the row they always had (0.304 bore out at
        // two, so the simulator's 0.40-bore intakes reach 0.504 bore).
        for (std::size_t i = 0; i < heads.size(); ++i) {
            require(heads[i].sideCount <= 2U
                        || length(flat(heads[i].centre)) + 0.5F * heads[i].diameter < 0.5F * bore,
                    "three or four valves a side stand inside the bore");
            for (std::size_t j = i + 1U; j < heads.size(); ++j)
                require(length(flat(heads[i].centre) - flat(heads[j].centre))
                            > 0.5F * (heads[i].diameter + heads[j].diameter),
                        "two valve heads do not overlap");
        }
    }
}

/**
 * No pipe, collector, turbo or intake box is drawn through the engine or its
 * gearbox, whatever the layout and the exhaust: an X12's 12-into-1 ran its
 * primaries through the block and its collector into the gearbox (owner
 * 2026-11-18). Designed engines over the layouts and the designer's exhaust
 * systems, with and without a turbo; a pipe too short to go round is drawn
 * longer (a stretch), never through the engine.
 */
void checkEngineEnvelope() {
    struct Shape final {
        const char* name;
        EngineLayout layout;
        std::uint32_t cylinders;
        double bankAngle;
        std::vector<double> banks;
        EngineUse use;
        double bore;
        double stroke;
    };
    const std::vector<Shape> shapes {
        { "I4", EngineLayout::inlineLayout, 4, 0.0, {}, EngineUse::roadCar, 86.0, 86.0 },
        { "I6", EngineLayout::inlineLayout, 6, 0.0, {}, EngineUse::sportCar, 86.0, 86.0 },
        { "V8", EngineLayout::vLayout, 8, 90.0, {}, EngineUse::sportCar, 100.0, 92.0 },
        { "V12", EngineLayout::vLayout, 12, 60.0, {}, EngineUse::sportCar, 89.0, 80.0 },
        { "flat-6", EngineLayout::flat, 6, 0.0, {}, EngineUse::sportCar, 102.0, 76.0 },
        { "flat-12", EngineLayout::flat, 12, 0.0, {}, EngineUse::sportCar, 80.0, 74.0 },
        { "X8", EngineLayout::custom, 8, 0.0, { -135.0, -45.0, 45.0, 135.0 }, EngineUse::sportCar, 86.0, 86.0 },
        { "X12", EngineLayout::custom, 12, 0.0, { -135.0, -45.0, 45.0, 135.0 }, EngineUse::sportCar, 86.0, 86.0 },
        { "X16", EngineLayout::custom, 16, 0.0, { -135.0, -45.0, 45.0, 135.0 }, EngineUse::sportCar, 86.0, 86.0 },
        { "W8", EngineLayout::custom, 8, 0.0, { -52.5, -37.5, 37.5, 52.5 }, EngineUse::sportCar, 84.0, 90.0 },
        { "W12", EngineLayout::custom, 12, 0.0, { -60.0, 0.0, 60.0 }, EngineUse::sportCar, 84.0, 90.0 },
        { "V4 motorcycle", EngineLayout::vLayout, 4, 65.0, {}, EngineUse::sportMotorcycle, 81.0, 53.5 },
    };
    const std::array systems { ExhaustSystem::automatic, ExhaustSystem::single, ExhaustSystem::dual,
                               ExhaustSystem::dualHPipe, ExhaustSystem::dualXPipe };
    std::size_t drawn = 0, stretched = 0, failing = 0, implausible = 0;
    for (const auto& shape : shapes)
        for (const auto system : systems)
            for (const auto induction : { Induction::natural, Induction::turbocharged }) {
                // A turbo on the one pipe and on the family's (the owner's X12-2: 12-into-1, one turbo).
                if (induction == Induction::turbocharged && system != ExhaustSystem::single
                    && system != ExhaustSystem::automatic)
                    continue;
                EngineSpec spec;
                spec.name = std::string("Designed ") + shape.name;
                spec.use = shape.use;
                spec.layout = shape.layout;
                spec.cylinderCount = shape.cylinders;
                spec.bankAngleDegrees = shape.bankAngle;
                spec.bankAnglesDegrees = shape.banks;
                spec.boreMm = shape.bore;
                spec.strokeMm = shape.stroke;
                spec.induction = induction;
                spec.exhaustSystem = system;
                const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
                // A system a layout has no use for (two pipes on one bank's motorcycle) is refused.
                if (!designed.config) continue;
                const EngineModel3D model(*designed.config);
                const auto routes = checkRoutes(model);
                ++drawn;
                stretched += routes.count(RouteIssueKind::stretched);
                // Placed as fitted to a vehicle, the two banks' pipes mirror
                // images: an H's far end crossed to the other bank, an X
                // came in from two heights (owner 2026-11-18; 9 of 80).
                const auto placement = checkPlausibility(model);
                if (!placement.plausible()) {
                    ++implausible;
                    std::cout << "EngineModel3D: " << shape.name << " exhaust " << static_cast<int>(system)
                              << (induction == Induction::turbocharged ? " turbo" : "") << " implausible: beside "
                              << placement.besideMm << ", below " << placement.belowMm << ", above "
                              << placement.aboveMm << ", ahead " << placement.aheadMm << ", behind "
                              << placement.behindMm << ", coiled "
                              << placement.coiled << ", astray " << placement.astray << ", asymmetry "
                              << placement.asymmetryMm << " mm\n";
                }
                const auto inside = routes.count(RouteIssueKind::engineClash);
                if (inside == 0U) continue;
                ++failing;
                std::cout << "EngineModel3D: " << shape.name << " exhaust " << static_cast<int>(system)
                          << (induction == Induction::turbocharged ? " turbo" : "") << ": " << inside
                          << " pieces through the engine\n";
                for (const auto& issue : routes.issues) {
                    if (issue.kind != RouteIssueKind::engineClash) continue;
                    std::cout << "    ";
                    if (issue.duct >= 0) {
                        const auto& duct = model.ducts()[static_cast<std::size_t>(issue.duct)];
                        std::cout << "duct kind " << static_cast<int>(duct.kind) << " path " << duct.pathId
                                  << " element " << duct.elementId;
                    } else {
                        std::cout << "a body";
                    }
                    std::cout << " in solid " << issue.other << " by " << issue.value << " mm at (" << issue.where.x
                              << ", " << issue.where.y << ", " << issue.where.z << ")\n";
                }
            }
    std::cout << "EngineModel3D: envelope: " << drawn << " designed engines, " << failing << " with a pipe through the "
              << "engine, " << stretched << " pipes drawn longer\n";
    require(drawn >= 60U, "most layouts design with most exhaust systems (" + std::to_string(drawn) + ")");
    require(failing == 0U, "no designed engine has a pipe, collector or turbo through its engine or gearbox ("
                               + std::to_string(failing) + " do)");
    require(implausible == 0U, "every designed engine's exhaust is placed as on a vehicle, its banks mirrored ("
                                   + std::to_string(implausible) + " are not)");
}

/**
 * A collector's place follows its primaries' length: kept behind the last
 * port whatever their length, a 4 m primary spent it in a hairpin 1.5 m out
 * (owner 2026-11-18, chord a twelfth of its length). Designed engines with
 * every primary set to 1.5 and 4 m: each primary's chord is at least 0.6 of
 * its length.
 */
/** A two-stroke V4 whose banks share their pins (its cylinders a rod width
    apart along the crank) stands its four carburettors side by side in the
    valley, none in another (owner 2026-11-19: a V4 two-stroke's were "laid
    out anyhow"). Each slide closes its whole bore, and its needle, rising
    with it, is still in its jet at full lift (owner 2026-11-19: the slide
    left the bore open). */
void checkValleyCarburettors() {
    EngineSpec spec;
    spec.name = "Designed V4 two-stroke";
    spec.cycle = EngineCycle::twoStroke;
    spec.use = EngineUse::sportMotorcycle;
    spec.layout = EngineLayout::vLayout;
    spec.cylinderCount = 4U;
    spec.bankAngleDegrees = 90.0;
    spec.boreMm = 54.0;
    spec.strokeMm = 54.5;
    spec.crankPins = CrankPins::shared;
    const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
    require(designed.config.has_value(), "a V4 two-stroke designs: " + designed.error);
    const auto fitted = withFuelSystem(*designed.config, FuelSystem::carburettor, ENGINELAB_CATALOG_ROOT);
    require(fitted.config.has_value(), "a V4 two-stroke takes carburettors: " + fitted.error);
    auto config = *fitted.config;
    config.intake.carburettor.fixedVenturi = false;
    for (auto& path : config.intakePaths) path.geometry.carburettor.fixedVenturi = false;
    const EngineModel3D model(config);
    std::vector<SceneInstance> posed;
    ScenePoseInput input;
    model.pose(input, posed);

    std::vector<std::array<Vec3, 2>> boxes;
    for (const auto& duct : model.ducts()) {
        if (duct.kind != DuctKind::intakeThrottle) continue;
        constexpr auto big = std::numeric_limits<float>::max();
        Vec3 low { big, big, big }, high { -big, -big, -big };
        for (const auto& vertex : model.parts()[duct.part].mesh.vertices) {
            const auto p = posed[duct.part].transform.transformPoint(vertex.position);
            low = { std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z) };
            high = { std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z) };
        }
        boxes.push_back({ low, high });
    }
    float worst = 0.0F;
    for (std::size_t a = 0; a < boxes.size(); ++a)
        for (std::size_t b = a + 1U; b < boxes.size(); ++b) {
            const auto x = std::min(boxes[a][1].x, boxes[b][1].x) - std::max(boxes[a][0].x, boxes[b][0].x);
            const auto y = std::min(boxes[a][1].y, boxes[b][1].y) - std::max(boxes[a][0].y, boxes[b][0].y);
            const auto z = std::min(boxes[a][1].z, boxes[b][1].z) - std::max(boxes[a][0].z, boxes[b][0].z);
            worst = std::max(worst, std::min({ x, y, z }));
        }
    std::cout << "EngineModel3D: V4 two-stroke, " << boxes.size() << " carburettors, deepest overlap " << worst << " mm\n";
    require(boxes.size() == 4U, "a V4 two-stroke has a carburettor for each crankcase");
    require(worst < 1.0F, "a crowded valley's carburettors stand side by side, none in another");

    const auto bore = static_cast<float>(config.intakePaths.front().geometry.throttleDiameterMm);
    int slides = 0;
    for (const auto& control : model.controlParts()) {
        if (control.kind != EngineModel3D::ControlPart::Kind::throttleSlide) continue;
        ++slides;
        float widest = 0.0F, lowest = 0.0F;
        for (const auto& vertex : model.parts()[control.part].mesh.vertices) {
            const auto offset = vertex.position - control.centre;
            const auto along = dot(offset, control.normal);
            widest = std::max(widest, length(offset - control.normal * along));
            lowest = std::min(lowest, along);
        }
        input.throttle = 1.0;
        model.pose(input, posed);
        const auto lift = dot(posed[control.part].transform.transformPoint(control.centre) - control.centre, control.normal);
        std::cout << "EngineModel3D: slide " << widest / (0.5F * bore) << " of the bore's radius, lift " << lift / bore
                  << " bores, needle tip " << (lowest + lift) / bore << " bores from the floor at full lift\n";
        require(widest >= 0.5F * bore, "a carburettor's slide closes its whole bore");
        require(lift >= 0.9F * bore, "a slide lifts clear of most of its bore at full throttle");
        require(lowest + lift < 0.0F, "a slide's needle stays in its jet at full lift");
    }
    require(slides == 4, "each carburettor carries its slide");
}

void checkCollectorFollowsPrimaries() {
    struct Case final {
        const char* name;
        EngineLayout layout;
        std::uint32_t cylinders;
        double bankAngle;
        ExhaustSystem system;
    };
    const std::array cases { Case { "I6", EngineLayout::inlineLayout, 6, 0.0, ExhaustSystem::single },
                             Case { "V8", EngineLayout::vLayout, 8, 90.0, ExhaustSystem::dual } };
    for (const auto& shape : cases)
        for (const auto lengthMm : { 1500.0, 4000.0 }) {
            EngineSpec spec;
            spec.name = std::string("Designed ") + shape.name;
            spec.use = EngineUse::sportCar;
            spec.layout = shape.layout;
            spec.cylinderCount = shape.cylinders;
            spec.bankAngleDegrees = shape.bankAngle;
            spec.boreMm = 86.0;
            spec.strokeMm = 86.0;
            spec.exhaustSystem = shape.system;
            auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
            require(designed.config.has_value(), std::string("a ") + shape.name + " designs: " + designed.error);
            auto config = *designed.config;
            std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> primaries;
            for (auto& path : config.exhaustPaths) {
                auto network = path.network ? *path.network : makeEditableExhaustNetwork(path, config.cylinders);
                for (const auto& mapping : network.cylinderConnections)
                    for (auto& component : network.components)
                        if (component.id == mapping.componentId && component.type == ExhaustComponentType::pipe) {
                            component.lengthMm = lengthMm;
                            primaries[path.id].push_back(component.id);
                        }
                path.network = network;
            }
            const EngineModel3D model(config);
            float tightest = 1.0F;
            std::size_t seen = 0;
            for (const auto& duct : model.ducts()) {
                if (duct.kind != DuctKind::exhaustComponent || duct.centreline.size() < 2U) continue;
                const auto& ids = primaries[duct.pathId];
                if (std::find(ids.begin(), ids.end(), duct.elementId) == ids.end()) continue;
                float drawn = 0.0F;
                for (std::size_t i = 1; i < duct.centreline.size(); ++i)
                    drawn += length(duct.centreline[i] - duct.centreline[i - 1U]);
                tightest = std::min(tightest, length(duct.centreline.back() - duct.centreline.front()) / drawn);
                ++seen;
            }
            std::cout << "  " << shape.name << " primaries of " << lengthMm << " mm: " << seen
                      << " drawn, the slackest's chord " << tightest << " of its length\n";
            require(seen >= shape.cylinders, "every primary is drawn");
            require(tightest >= 0.6F, std::string("no primary of a ") + shape.name
                                          + " is drawn as a hairpin: its collector moves with their length");
        }
}

/** An odd V's shorter bank stands centred between the longer one's (owner
    2026-11-22): a V3's lone cylinder between the other two, a V5's two in
    the gaps of the three. */
void checkOddVCentred() {
    for (const auto count : { 3U, 5U }) {
        EngineSpec spec;
        spec.name = "Designed odd V";
        spec.use = EngineUse::sportMotorcycle;
        spec.layout = EngineLayout::vLayout;
        spec.cylinderCount = count;
        spec.bankAngleDegrees = 90.0;
        spec.displacementLitres = 0.2 * count;
        const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
        require(designed.config.has_value(), "an odd V designs: " + designed.error);
        const auto& config = *designed.config;
        const EngineModel3D model(config);
        const auto zOf = [&](std::uint32_t id) {
            for (std::size_t i = 0; i < config.cylinders.size(); ++i)
                if (config.cylinders[i].id == id) return model.probe(i, 0.0).deckCentre.z;
            return 0.0F;
        };
        const auto& longer = config.banks[0].cylinderIds;
        const auto& shorter = config.banks[1].cylinderIds;
        for (std::size_t k = 0; k < shorter.size(); ++k) {
            const auto between = 0.5F * (zOf(longer[k]) + zOf(longer[k + 1]));
            std::cout << "EngineModel3D: V" << count << " cylinder " << shorter[k] << " at " << zOf(shorter[k])
                      << " mm along, " << between << " between its neighbours\n";
            require(std::abs(zOf(shorter[k]) - between) < 0.05F * static_cast<float>(config.cylinders[0].boreMm),
                    "an odd V's shorter bank stands centred between the longer one's cylinders");
        }
    }
}

/**
 * What follows a turned collector spreads across the trunk: the turned mouth
 * lays its inputs along the trunk, and the junctions after it inherited that
 * spread, which a lane (across the trunk) cannot hold. A designed I6's dual
 * and X drew both pipes and both silencers in one place (114 mm deep), and a
 * Hayabusa-like 4-2-1's merge took its two secondaries one behind the other,
 * one slot inside its own body (41 mm deep; audit R01, 2026-12-12).
 */
void checkSpreadAfterTurnedCollectors(const EngineCatalogLoadResult& catalogue) {
    const auto silencerClashes = [](const EngineModel3D& model) {
        std::size_t count = 0;
        const auto& ducts = model.ducts();
        const auto silencer = [&](int d) {
            return d >= 0 && ducts[static_cast<std::size_t>(d)].kind == DuctKind::exhaustComponent
                && ducts[static_cast<std::size_t>(d)].componentType == ExhaustComponentType::muffler;
        };
        for (const auto& issue : checkRoutes(model).issues)
            if (issue.kind == RouteIssueKind::ductClash && silencer(issue.duct) && silencer(issue.other)) ++count;
        return count;
    };
    for (const auto system : { ExhaustSystem::dual, ExhaustSystem::dualXPipe }) {
        EngineSpec spec;
        spec.name = "Designed I6";
        spec.use = EngineUse::sportCar;
        spec.layout = EngineLayout::inlineLayout;
        spec.cylinderCount = 6;
        spec.boreMm = 86.0;
        spec.strokeMm = 86.0;
        spec.exhaustSystem = system;
        const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
        require(designed.config.has_value(), "an I6 designs with two pipes: " + designed.error);
        const EngineModel3D model(*designed.config);
        const auto clashes = silencerClashes(model);
        std::cout << "EngineModel3D: I6 " << (system == ExhaustSystem::dual ? "dual" : "X-pipe") << ": " << clashes
                  << " silencers through each other\n";
        require(clashes == 0U, "a one-bank engine's two silencers stand apart");
    }
    // An X whose inputs share a lane spreads its outputs: a designed V4
    // motorcycle's two collectors stand one behind the other along the
    // trunk, and its X sent both pipes and silencers down one lane (84 mm).
    {
        EngineSpec spec;
        spec.name = "Designed V4 motorcycle";
        spec.use = EngineUse::sportMotorcycle;
        spec.layout = EngineLayout::vLayout;
        spec.cylinderCount = 4;
        spec.bankAngleDegrees = 65.0;
        spec.boreMm = 81.0;
        spec.strokeMm = 53.5;
        spec.exhaustSystem = ExhaustSystem::dualXPipe;
        const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
        require(designed.config.has_value(), "a V4 motorcycle designs with an X: " + designed.error);
        const EngineModel3D model(*designed.config);
        const auto clashes = silencerClashes(model);
        std::cout << "EngineModel3D: V4 motorcycle X-pipe: " << clashes << " silencers through each other\n";
        require(clashes == 0U, "an X fed down one lane sends its two silencers apart");
    }
    for (const auto& entry : catalogue.entries) {
        if (entry.config.name.find("Hayabusa") == std::string::npos) continue;
        const EngineModel3D model(entry.config);
        const auto clashes = checkRoutes(model).count(RouteIssueKind::ductClash);
        std::cout << "EngineModel3D: " << entry.config.name << ": " << clashes << " duct clashes\n";
        require(clashes == 0U, "a 4-2-1's two secondaries come into their merge side by side");
        return;
    }
    require(false, "the catalogue has its Hayabusa-like 4-2-1");
}

/** Each exhaust outlet flames with the afterfire of the gas that leaves by
    it, not with the engine's total: a bank whose gas did not pop stays dark
    (S26). Over the catalogue and the designer's two-bank exhausts: every
    outlet flame is bound to its solver outlet, every cylinder's gas reaches
    an outlet, and the shares follow the mean flow (an X's mixed crossover
    sends both banks to both tips; a separate bank, or one an H's balance
    pipe joins, only to its own). */
void checkOutletFlames(const EngineCatalogLoadResult& catalogue) {
    std::vector<EngineConfig> engines;
    for (const auto& entry : catalogue.entries) engines.push_back(entry.config);
    for (const auto system : { ExhaustSystem::dual, ExhaustSystem::dualHPipe, ExhaustSystem::dualXPipe }) {
        EngineSpec spec;
        spec.name = "Designed V8 outlets";
        spec.use = EngineUse::sportCar;
        spec.layout = EngineLayout::vLayout;
        spec.cylinderCount = 8;
        spec.displacementLitres = 5.0;
        spec.exhaustSystem = system;
        const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
        require(designed.config.has_value(), "a two-bank V8 designs: " + designed.error);
        engines.push_back(*designed.config);
        engines.back().name += system == ExhaustSystem::dual ? " (dual)"
            : system == ExhaustSystem::dualHPipe ? " (H)" : " (X)";
    }
    for (const auto& config : engines) {
        const EngineModel3D model(config);
        Bench bench(config);
        bench.simulator->captureGasFieldNow();
        const auto& field = bench.simulator->gasField();
        const auto layout = gasdynamics::ExhaustNetworkLayout::compile(
            ExhaustGraph::makeForEngine(config), gasdynamics::realtimeExhaustFeedbackDiscretisation());
        require(layout.valid(), config.name + ": the exhaust compiles");
        const auto outletCount = layout.outlets().size();
        require(field.outlets.size() == outletCount, config.name + ": the snapshot lists every solver outlet");
        const auto shares = gasdynamics::exhaustOutletShares(layout);
        const auto elementCount = layout.ducts().size() + layout.junctions().size();
        require(shares.size() == elementCount * outletCount, config.name + ": one row of shares per element");
        const auto rowOf = [&](const gasdynamics::ExhaustEndpoint& endpoint) {
            return endpoint.type == gasdynamics::ExhaustEndpointType::junction
                ? layout.ducts().size() + endpoint.elementIndex : endpoint.elementIndex;
        };
        for (std::size_t element = 0; element < elementCount; ++element) {
            double sum = 0.0;
            for (std::size_t o = 0; o < outletCount; ++o) sum += shares[element * outletCount + o];
            require(std::abs(sum) < 1.0e-12 || std::abs(sum - 1.0) < 1.0e-9,
                    config.name + ": an element's gas leaves whole, or by no outlet");
        }
        std::string reaches;
        for (const auto& port : layout.cylinderPorts()) {
            const auto row = rowOf(port.networkEndpoint);
            double sum = 0.0;
            reaches += " c" + std::to_string(port.cylinderId) + ":";
            for (std::size_t o = 0; o < outletCount; ++o) {
                sum += shares[row * outletCount + o];
                if (shares[row * outletCount + o] > 0.0) {
                    char text[32];
                    std::snprintf(text, sizeof text, "%zu=%.2f,", o, shares[row * outletCount + o]);
                    reaches += text;
                }
            }
            require(std::abs(sum - 1.0) < 1.0e-9,
                    config.name + ": cylinder " + std::to_string(port.cylinderId) + "'s gas reaches an outlet");
            // A path of its own never sends its gas out by another path's outlet.
            for (std::size_t o = 0; o < outletCount; ++o)
                if (layout.outlets()[o].pathIndex != port.pathIndex)
                    require(shares[row * outletCount + o] == 0.0,
                            config.name + ": a cylinder's gas leaves only by its own path's outlets");
        }
        const auto binding = bindOutletFlames(model, field);
        std::size_t bound = 0;
        for (std::size_t flame = 0; flame < binding.size(); ++flame) {
            if (binding[flame] >= 0) ++bound;
            for (std::size_t other = flame + 1; other < binding.size(); ++other)
                require(binding[flame] < 0 || binding[flame] != binding[other],
                        config.name + ": two outlet flames are bound to one solver outlet");
        }
        std::cout << "  outlets " << config.name << ": " << outletCount << " solver, " << binding.size()
                  << " drawn, " << bound << " bound;" << reaches << '\n';
        require(bound == binding.size(), config.name + ": every outlet flame has its own solver outlet");
        require(binding.size() <= 16U, config.name + ": the pose carries every outlet flame");
    }

    // The X-pipe V8's crossover is one well-mixed volume: both banks leave by
    // both tips. Its separate dual sends each bank only to its own tip.
    const auto bankShares = [](const EngineConfig& config) {
        const auto layout = gasdynamics::ExhaustNetworkLayout::compile(
            ExhaustGraph::makeForEngine(config), gasdynamics::realtimeExhaustFeedbackDiscretisation());
        const auto shares = gasdynamics::exhaustOutletShares(layout);
        std::size_t outletsReached = 0;
        const auto outletCount = layout.outlets().size();
        for (const auto& port : layout.cylinderPorts()) {
            const auto row = port.networkEndpoint.type == gasdynamics::ExhaustEndpointType::junction
                ? layout.ducts().size() + port.networkEndpoint.elementIndex : port.networkEndpoint.elementIndex;
            std::size_t reached = 0;
            for (std::size_t o = 0; o < outletCount; ++o)
                if (shares[row * outletCount + o] > 0.0) ++reached;
            outletsReached = std::max(outletsReached, reached);
        }
        return std::pair { outletCount, outletsReached };
    };
    const auto& dual = engines[engines.size() - 3];
    const auto& balanced = engines[engines.size() - 2];
    const auto& crossed = engines[engines.size() - 1];
    const auto [dualOutlets, dualReach] = bankShares(dual);
    const auto [balancedOutlets, balancedReach] = bankShares(balanced);
    const auto [crossedOutlets, crossedReach] = bankShares(crossed);
    require(dualOutlets == 2 && dualReach == 1, "a dual exhaust's banks each leave by their own tip");
    // The H's balance pipe joins two like banks: no mean flow crosses it.
    require(balancedOutlets == 2 && balancedReach == 1, "an H-pipe's banks each leave by their own tip");
    require(crossedOutlets == 2 && crossedReach == 2, "an X-pipe sends both banks to both tips");

    // The flames themselves: one outlet's afterfire lights its flame and
    // leaves the other dark; the total alone lit both (the defect).
    const EngineModel3D model(dual);
    Bench bench(dual);
    bench.simulator->captureGasFieldNow();
    auto field = bench.simulator->gasField();
    require(field.outlets.size() == 2, "the dual V8 has two solver outlets");
    field.afterfireHeatReleaseKw = 40.0;
    field.outlets[0].afterfireHeatReleaseKw = 40.0;
    field.outlets[1].afterfireHeatReleaseKw = 0.0;
    GasFieldView view;
    view.update(model, field);
    ScenePoseInput input;
    input.afterfire = view.afterfire();
    input.outletAfterfire = view.outletAfterfire();
    std::vector<SceneInstance> posed;
    model.pose(input, posed);
    const auto binding = bindOutletFlames(model, field);
    require(model.outletFlameParts().size() == 2 && binding.size() == 2, "the dual V8 draws two outlet flames");
    for (std::size_t flame = 0; flame < 2; ++flame) {
        const auto intensity = posed[model.outletFlameParts()[flame]].intensity;
        const auto lit = binding[flame] == 0;
        std::cout << "  outlet flame " << flame << " (solver outlet " << binding[flame] << "): " << intensity << '\n';
        require(lit ? intensity > 0.9F : intensity == 0.0F,
                "an outlet flames with its own afterfire, and only with it");
    }
    // A single outlet reads exactly as the total did.
    const auto& single = catalogue.entries.front().config;
    const EngineModel3D singleModel(single);
    Bench singleBench(single);
    singleBench.simulator->captureGasFieldNow();
    auto singleField = singleBench.simulator->gasField();
    if (singleField.outlets.size() == 1 && singleModel.outletFlameParts().size() == 1) {
        singleField.afterfireHeatReleaseKw = 7.0;
        singleField.outlets[0].afterfireHeatReleaseKw = 7.0;
        GasFieldView singleView;
        singleView.update(singleModel, singleField);
        require(singleView.outletAfterfire()[0] == singleView.afterfire(),
                "a single outlet flames as the total did");
    }
}

int main(int argc, char** argv) {
    // `gearbox` alone looks at the gearboxes only, in a few seconds.
    if (argc > 1 && std::string_view(argv[1]) == "gearbox") {
        checkGearboxKinds();
        std::cout << "EngineModel3D: gearboxes pass\n";
        return EXIT_SUCCESS;
    }
    checkValveHeads();
    checkOddVCentred();
    checkValleyCarburettors();
    checkCollectorFollowsPrimaries();
    checkEngineBrakeValves();
    checkHPipeDrawing();
    checkSingleCylinderTurbo();
    checkTubeContact();
    checkRouter();
    const auto catalogue = loadEngineCatalog(ENGINELAB_CATALOG_ROOT);
    require(catalogue.errors.empty() && !catalogue.entries.empty(), "the shipped catalogue loads");
    for (const auto& entry : catalogue.entries) checkEngine(entry.config);
    checkCycleAndControls(catalogue);
    checkOutletFlames(catalogue);
    {
        // A geometry-only exhaust with a mid pipe: the binding the catalogue's
        // authored networks never reach (audit RENDER-01).
        auto scalar = catalogue.entries.front().config;
        scalar.exhaust.midpipeLengthMm = 200.0;
        for (auto& path : scalar.exhaustPaths) {
            path.network.reset();
            path.geometry.midpipeLengthMm = 200.0;
        }
        const EngineModel3D drawn(scalar);
        const auto midpipeDrawn = std::any_of(drawn.ducts().begin(), drawn.ducts().end(), [&](const SceneDuct& duct) {
            return duct.kind == DuctKind::exhaustComponent && duct.componentType == ExhaustComponentType::pipe
                && duct.elementId == editableMidpipeId(scalar.exhaustPaths.front());
        });
        require(midpipeDrawn, scalar.name + ": a geometry-only path draws its mid pipe");
        checkGasFieldBinding(drawn);
    }
    // The compression ratio moves the head: above the crown at top dead
    // centre stands the clearance volume over the bore's area (owner
    // 2026-11-14: a new ratio changed nothing in the picture).
    for (const auto ratio : { 8.0, 12.0 }) {
        auto config = catalogue.entries.front().config;
        for (auto& cylinder : config.cylinders) cylinder.compressionRatio = ratio;
        const EngineModel3D model(config);
        const auto& cylinder = config.cylinders.front();
        double topDeadCentre = 0.0;
        float lowest = std::numeric_limits<float>::max();
        for (int step = 0; step < 7200; ++step) {
            const auto probe = model.probe(0, 0.1 * step);
            const auto gap = dot(probe.deckCentre - probe.crownCentre, probe.axis);
            if (gap < lowest) { lowest = gap; topDeadCentre = 0.1 * step; }
        }
        const auto expected = static_cast<float>(cylinder.strokeMm / (ratio - 1.0));
        std::cout << "EngineModel3D: compression " << ratio << ":1, crown to head at TDC " << lowest << " mm (flat "
                  << expected << " mm, at " << topDeadCentre << " deg)\n";
        require(std::abs(lowest - expected) < 0.02F * expected + 0.1F,
                "the head stands the clearance volume's height above the crown at top dead centre");
    }
    // A designed V8 with one pin per row: the two rods side by side on it put
    // its banks one rod width apart, not a whole throw's (owner 2026-11-14:
    // "one per row (shared)", the left bank stood off the right one). With a
    // pin per cylinder (a 90 deg V6's, split to fire evenly), a throw's width.
    for (const auto pins : { CrankPins::shared, CrankPins::separate }) {
        EngineSpec spec;
        spec.name = "Designed V";
        spec.cycle = EngineCycle::fourStroke;
        spec.use = EngineUse::roadCar;
        spec.layout = EngineLayout::vLayout;
        spec.cylinderCount = pins == CrankPins::shared ? 8U : 6U;
        spec.bankAngleDegrees = 90.0;
        spec.boreMm = 100.0;
        spec.strokeMm = 92.0;
        spec.crankPins = pins;
        const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
        require(designed.config.has_value(), "a V8 designs: " + designed.error);
        const EngineModel3D model(*designed.config);
        const auto bore = static_cast<float>(designed.config->cylinders.front().boreMm);
        float widest = 0.0F, narrowest = std::numeric_limits<float>::max();
        for (std::size_t a = 0; a < model.cylinderCount(); ++a)
            for (std::size_t b = a + 1U; b < model.cylinderCount(); ++b) {
                const auto apart = std::abs(model.probe(a, 0.0).bigEnd.z - model.probe(b, 0.0).bigEnd.z);
                // Neighbours of one row: well under a cylinder pitch apart.
                if (apart < 0.6F * bore) {
                    widest = std::max(widest, apart);
                    narrowest = std::min(narrowest, apart);
                }
            }
        const auto shared = pins == CrankPins::shared;
        std::cout << "EngineModel3D: V" << model.cylinderCount() << " " << (shared ? "shared" : "separate") << " pins, banks stand "
                  << widest / bore << " bore apart\n";
        require(shared ? widest > 0.0F && widest < 0.3F * bore && narrowest > 0.22F * bore
                       : narrowest > 0.45F * bore,
                shared ? "a V8's banks stand one rod width apart on their shared pins"
                       : "a V6's banks stand a throw apart on pins of their own");
    }
    // A designed V4 two-stroke: each chamber has its own path, two to a side,
    // and they ran through each other along their whole length, parted only
    // by their header cones' width (owner 2026-11-14). Past the ports, where
    // the headers cross, nothing touches.
    for (const auto use : { EngineUse::sportMotorcycle, EngineUse::roadMotorcycle }) {
        EngineSpec spec;
        spec.name = "Designed V4 two-stroke";
        spec.cycle = EngineCycle::twoStroke;
        spec.use = use;
        spec.layout = EngineLayout::vLayout;
        spec.cylinderCount = 4U;
        spec.bankAngleDegrees = 90.0;
        spec.boreMm = 54.0;
        spec.strokeMm = 54.0;
        const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
        require(designed.config.has_value(), "a V4 two-stroke designs: " + designed.error);
        const EngineModel3D model(*designed.config);
        const auto routes = checkRoutes(model);
        float portsEnd = -std::numeric_limits<float>::max();
        for (std::size_t c = 0; c < model.cylinderCount(); ++c)
            portsEnd = std::max(portsEnd, model.probe(c, 0.0).bigEnd.z);
        std::size_t chambers = 0;
        for (const auto& issue : routes.issues)
            if (issue.kind == RouteIssueKind::ductClash && issue.where.z > portsEnd + 2.0F * spec.boreMm) ++chambers;
        std::cout << "EngineModel3D: V4 two-stroke (" << (use == EngineUse::sportMotorcycle ? "sport" : "road")
                  << "): " << chambers << " clashes past the ports, " << routes.count(RouteIssueKind::ductClash)
                  << " in all\n";
        require(chambers == 0, "a V4 two-stroke's expansion chambers clear each other");
    }
    checkEngineEnvelope();
    checkSmoothExtrusion();
    checkRoundedShapes();
    for (const auto& entry : catalogue.entries) {
        checkPosesKeepHandedness(EngineModel3D(entry.config));
        checkCastingsInSolids(entry.config);
    }
    checkSpreadAfterTurnedCollectors(catalogue);
    checkRotaryExhausts(catalogue);
    checkExhaustPortsMeetTheirPipes(catalogue);
    for (const auto& entry : catalogue.entries)
        if (entry.config.cycle == EngineCycle::twoStroke) checkTwoStrokeDrawing(entry.config);
    // Both kinds of injection are checked, on a direct-injection copy of the first engine if the catalogue has none.
    if (directInjectorsDrawn == 0 || portInjectorsDrawn == 0) {
        auto other = catalogue.entries.front().config;
        other.injection.mode = portInjectorsDrawn == 0 ? InjectionMode::port : InjectionMode::direct;
        checkInjectors(EngineModel3D(other));
    }
    require(portInjectorsDrawn > 0 && directInjectorsDrawn > 0, "port and direct injectors are both checked");
    require(injectorsBehindDucts > 0, "an injector behind a runner wall was clicked (else this proves nothing)");
    // A motorcycle's gearbox stands behind the crank, clear of every barrel:
    // behind a V's front bank stands its rear one (owner's report 2026-10-24,
    // a designed V's box inside its cylinders).
    {
        std::vector<EngineConfig> motorcycles;
        for (const auto& entry : catalogue.entries)
            if (entry.config.vehicle.massKg < 500.0) motorcycles.push_back(entry.config);
        const auto design = [](EngineCycle cycle, EngineLayout layout, std::uint32_t cylinders, double bankAngle,
                               double bore, double stroke) {
            EngineSpec spec;
            spec.name = "Designed " + std::to_string(cylinders) + "-cylinder at " + std::to_string(bankAngle) + " deg";
            spec.cycle = cycle;
            spec.use = EngineUse::sportMotorcycle;
            spec.layout = layout;
            spec.cylinderCount = cylinders;
            spec.bankAngleDegrees = bankAngle;
            spec.boreMm = bore;
            spec.strokeMm = stroke;
            const auto designed = designCatalogueEngine(spec, ENGINELAB_CATALOG_ROOT);
            require(designed.config.has_value(), "a motorcycle V designs: " + designed.error);
            return *designed.config;
        };
        motorcycles.push_back(design(EngineCycle::fourStroke, EngineLayout::vLayout, 2, 90.0, 88.0, 66.0));
        motorcycles.push_back(design(EngineCycle::fourStroke, EngineLayout::vLayout, 2, 45.0, 98.0, 96.0));
        motorcycles.push_back(design(EngineCycle::fourStroke, EngineLayout::vLayout, 4, 65.0, 81.0, 53.5));
        motorcycles.push_back(design(EngineCycle::fourStroke, EngineLayout::inlineLayout, 4, 0.0, 76.0, 55.0));
        motorcycles.push_back(design(EngineCycle::twoStroke, EngineLayout::vLayout, 4, 90.0, 54.0, 54.0));
        for (const auto& motorcycle : motorcycles) {
            const EngineModel3D model(motorcycle);
            const auto clearance = gearboxBarrelClearance(model);
            std::cout << "EngineModel3D: " << motorcycle.name << " gearbox clears its barrels by " << clearance
                      << " mm\n";
            require(clearance >= 0.0F, motorcycle.name + ": the gearbox case clears every barrel ("
                                           + std::to_string(clearance) + " mm)");
        }
    }
    for (const auto& entry : catalogue.entries) checkListenerFrame(entry.config);
    for (const auto& entry : catalogue.entries) checkSoundSources(entry.config);
    require(listenersChecked >= 12, "most catalogue engines have a drawn tailpipe to listen behind ("
                                        + std::to_string(listenersChecked) + ")");
    // 2JZ, EJ25, I5 and TDI; the Merlin's supercharger is not a turbo.
    require(turbosDrawn == 4, "the four catalogue turbochargers are drawn (" + std::to_string(turbosDrawn) + ")");
    require(superchargersDrawn == 1, "the Merlin's supercharger is drawn (" + std::to_string(superchargersDrawn) + ")");
    // A turbo fitted to an engine without forced induction is drawn the same
    // way where one exhaust path takes every cylinder through a collector.
    // Measured 2026-10-13: the Aircooled's two banks get a turbine each in the
    // simulation and the view draws the first (both since 2026-10-23, with two
    // units: below); the LS3's X-pipe and the Big
    // Twin's two pipes have no collector, so the turbine sits at the outlets
    // and is not drawn.
    auto turbosFitted = 0, turbosFittedDrawn = 0, turbosPiped = 0;
    for (const auto& entry : catalogue.entries) {
        // A two-stroke refuses forced induction (validation; TurboFit).
        if (entry.config.forcedInduction.enabled || entry.config.cycle == EngineCycle::twoStroke) continue;
        const EngineModel3D fitted(withTurbocharger(entry.config));
        ++turbosFitted;
        if (!fitted.turbo().placed) {
            std::cout << "EngineModel3D: a fitted turbo is not drawn on " << entry.config.name << '\n';
            continue;
        }
        ++turbosFittedDrawn;
        // Its charge pipes too, unless the intake is several bare throttles
        // (no one mouth to join) or no way round the engine is found.
        if (fitted.chargePiping().pipes.empty())
            std::cout << "EngineModel3D: a fitted turbo's charge pipe is not drawn on " << entry.config.name << '\n';
        else ++turbosPiped;
        auto cooled = fitted.config();
        cooled.forcedInduction.intercoolerEffectiveness = 0.7;
        const EngineModel3D through(cooled);
        require(through.chargePiping().pipes.empty() == fitted.chargePiping().pipes.empty(),
                entry.config.name + ": a cooler does not take the charge pipes away");
        if (!through.chargePiping().cooler)
            std::cout << "EngineModel3D: no room for a charge-air cooler on " << entry.config.name << '\n';
        if (entry.config.exhaustPaths.size() == 1U) checkTurbo(fitted);
    }
    require(turbosFitted >= 10 && turbosFittedDrawn >= turbosFitted - 2,
            "a fitted turbo is drawn on all but two of the engines without one (" + std::to_string(turbosFittedDrawn)
                + " of " + std::to_string(turbosFitted) + ")");
    std::cout << "EngineModel3D: charge pipes on " << turbosPiped << " of " << turbosFittedDrawn << " fitted turbos\n";
    // Two turbochargers on the Aircooled's two banks: each unit sits on its
    // own bank's collector, where the simulator puts its turbine, and both
    // are drawn and clickable. With one unit, one turbo.
    {
        const auto selected = selectSingleEngineCatalogEntry(catalogue.entries, "Aircooled");
        require(static_cast<bool>(selected), "the catalogue has the Aircooled flat six");
        const auto& flatSix = selected.entry->config;
        const EngineModel3D single(withTurbocharger(flatSix));
        const EngineModel3D twin(withTurbochargerCount(withTurbocharger(flatSix), 2U));
        const auto& turbos = twin.turbos();
        std::cout << "EngineModel3D: Aircooled with two turbochargers draws " << turbos.size() << '\n';
        require(single.turbos().size() == 1U, "one turbocharger is drawn once");
        require(turbos.size() == 2U && turbos[0].placed && turbos[1].placed
                    && turbos[0].unit != turbos[1].unit && turbos[0].pathId != turbos[1].pathId
                    && length(turbos[0].turbineCentre - turbos[1].turbineCentre) > 50.0F,
            "two turbochargers on two banks are both drawn, each on its own bank");
        auto clickable = 0;
        for (std::uint16_t part = 0; part < twin.parts().size(); ++part)
            if (const auto identity = twin.identify(part); identity.role == PartRole::turbo && identity.turbo == 1)
                // Its wastegate flap, canister and rod identify as it too.
                clickable += twin.controlPiece(part) ? 0 : 1;
        require(clickable == 4, "the second turbocharger's housings and wheels identify as it");
    }
    // The Aircooled's two 3-into-1 banks joined into one 6-into-1: each
    // cylinder of the second bank gets a copy of the first's primary into the
    // first's collector, the second path goes, and the engine is drawn, bound
    // to its solver and idles. Pipes that meet no other, or a turbocharger
    // that would lose its path, are refused and change nothing.
    {
        const auto selected = selectSingleEngineCatalogEntry(catalogue.entries, "Aircooled");
        require(static_cast<bool>(selected), "the catalogue has the Aircooled flat six");
        const auto& flatSix = selected.entry->config;
        require(flatSix.exhaustPaths.size() == 2U, "the Aircooled has one exhaust path per bank");
        const auto keptId = flatSix.exhaustPaths[0].id;
        const auto joinedId = flatSix.exhaustPaths[1].id;
        auto joined = flatSix;
        const auto error = joinExhaustPaths(joined, keptId, joinedId);
        require(error.empty(), "the Aircooled's banks join: " + error);
        const auto invalid = validateEngineConfig(joined);
        require(!invalid, "the joined Aircooled is valid: " + invalid.value_or(""));
        require(joined.exhaustPaths.size() == 1U && joined.exhaustPaths.front().cylinderIds.size() == 6U
                    && joined.exhaustPaths.front().network
                    && joined.exhaustPaths.front().network->cylinderConnections.size() == 6U,
                "one path with six primaries");
        std::size_t intoJunction = 0;
        const auto& network = *joined.exhaustPaths.front().network;
        const auto& original = *flatSix.exhaustPaths.front().network;
        std::unordered_map<std::uint32_t, std::size_t> incoming;
        for (const auto& connection : network.connections) ++incoming[connection.toComponentId];
        for (const auto& [id, count] : incoming) intoJunction = std::max(intoJunction, count);
        require(intoJunction == 6U && network.components.size() > original.components.size(),
                "six pipes meet at one collector");
        const EngineModel3D drawn(joined);
        auto exhaustPieces = 0;
        for (const auto& duct : drawn.ducts())
            if (duct.kind == DuctKind::exhaustComponent || duct.kind == DuctKind::exhaustFeeder) {
                require(duct.pathId == keptId, "every drawn exhaust piece is the joined path's");
                ++exhaustPieces;
            }
        require(exhaustPieces > 0, "the joined exhaust is drawn");
        checkGasFieldBinding(drawn);
        Bench bench(joined);
        EngineState state;
        for (auto frame = 0; frame < 4 * 240; ++frame) {
            EngineControls controls;
            controls.ignitionEnabled = true;
            controls.starterEngaged = frame < 360;
            state = bench.simulator->step(1.0 / 240.0, controls).state;
        }
        std::cout << "EngineModel3D: Aircooled 6-into-1 idles at " << state.rpm << " rpm (idle "
                  << joined.idleRpm << ")\n";
        require(state.rpm > 0.5 * joined.idleRpm, "the 6-into-1 Aircooled idles");

        auto same = flatSix;
        require(!joinExhaustPaths(same, keptId, keptId).empty(), "a path is not joined to itself");
        auto twinTurbo = withTurbochargerCount(withTurbocharger(flatSix), 2U);
        const auto before = twinTurbo.exhaustPaths.size();
        require(!joinExhaustPaths(twinTurbo, keptId, joinedId).empty() && twinTurbo.exhaustPaths.size() == before,
                "two turbochargers keep their two paths");
        auto singleTurbo = withTurbocharger(flatSix);
        require(joinExhaustPaths(singleTurbo, keptId, joinedId).empty() && !validateEngineConfig(singleTurbo),
                "one turbocharger takes the joined path");
        const auto bigTwin = selectSingleEngineCatalogEntry(catalogue.entries, "Big Twin");
        require(static_cast<bool>(bigTwin) && bigTwin.entry->config.exhaustPaths.size() == 2U,
                "the catalogue has the Big Twin and its two pipes");
        auto pipes = bigTwin.entry->config;
        require(!joinExhaustPaths(pipes, pipes.exhaustPaths[0].id, pipes.exhaustPaths[1].id).empty()
                    && pipes.exhaustPaths.size() == 2U,
                "a pipe that meets no other has no collector to join into");
    }
    const auto withGears = std::count_if(catalogue.entries.begin(), catalogue.entries.end(),
        [](const auto& entry) { return entry.config.transmission.gearRatios.size() >= 2U; });
    require(gearboxesDrawn == static_cast<int>(withGears) && gearboxesDrawn >= 10,
            "every catalogue engine with gears has its gearbox drawn (" + std::to_string(gearboxesDrawn) + ")");
    {
        // A ratio the configuration accepts (down to 0.05) is drawn as itself
        // (audit RENDER-02: 0.1 was drawn 9/41).
        auto overdrive = catalogue.entries.front().config;
        overdrive.transmission.gearRatios = { 1.0, 0.1 };
        checkGearbox(EngineModel3D(overdrive));
    }
    checkGearboxKinds();
    // The catalogue compiles every exhaust path into a network at load; a
    // path authored as scalar geometry (an imported file) on a copy.
    auto scalar = catalogue.entries.front().config;
    for (auto& path : scalar.exhaustPaths) path.network.reset();
    checkExhaustResize(EngineModel3D(scalar));
    checkSoundSources(scalar);
    require(sourcesChecked == static_cast<int>(catalogue.entries.size()) + 1,
            "every catalogue engine sounds from its drawn openings");
    require(inletDuctsChecked > 0, "an inlet duct's mouth was checked (else this proves nothing)");
    require(silencersKept > 0, "a scalar silencer narrowed to its outlet is refused");
    require(lengthsGiven > 0, "a collector or an outlet with no length was given one");
    // Measured 2026-10-05: the four 140 mm pipes of the X of the LS3, which
    // must cross between the banks, the end primary of the I5, and the two
    // end primaries of the 2JZ, whose 430 mm cannot reach a collector they
    // must enter along its axis. 2026-11-14: 6, the I5's collector turned to
    // face its primaries. 2026-11-18: 4, the 2JZ's turned to face its
    // primaries, which then reach it.
    require(stretchedPipes <= 4, "no more exhaust pipes are drawn longer than authored than when measured ("
                                     + std::to_string(stretchedPipes) + ")");
    // Some catalogue pipe is drawn broken (the K20A's tail, 2026-11-18), so
    // the marking above is checked on something.
    require(markedFolds > 0, "some catalogue pipe is drawn broken");
    // Route check over the catalogue, measured 2026-10-05 with the router
    // (before it: 107 clashes, 51 self-clashes, 0, 259 tight bends, 6).
    // 2026-10-07: 43 tight bends once a branch leaving an X turns away at
    // once (the LS3's 1,070 mm pipes ran through each other otherwise).
    // 2026-10-15: the rest of the catalogue at 5 clashes and 42 tight bends;
    // the RD350LC-like adds 4 and 6, its two 110 mm expansion-chamber
    // bellies laid side by side at the cylinder pitch (the real bike spreads
    // them apart under the frame).
    // 2026-10-24: its barrels 1.5 bores apart for the transfers in their
    // flanks, its ports leaving from their windows: those bellies touch at 6
    // places, and it has 2 tight bends instead of 6.
    // 2026-10-29: the 13B-like adds 2 and 9: each rotor's port feeds its
    // passage (a merge drawn beside the housing, not inside it) through the
    // passage's own body, and the rear rotor's primary winds to its length.
    // 2026-10-30: the passage is the port inside the housing and the
    // collector stands back: the 13B-like at 0 clashes and 7 tight bends.
    // 2026-11-14: 4, 4, 0, 46, 6. The heads stand on their real combustion
    // chambers (2JZ +2 clashes, +1 bend); the I5's and the TDI's collectors
    // turn to face their primaries (I5 2, 4, 1 -> 0; TDI 1 clash, 1 bend
    // -> 0); the RD350's chambers part by their bellies' width (6 -> 0).
    // 2026-11-17 (audit R01-R03): 4, 4, 0, 21, 6. A plenum's face stands out
    // as far as one arc of three runner diameters leaves room for (the CP2's,
    // CP3's, CP4's and LS3's runners, 21 -> 0); a merge sits at its routed
    // inputs' mean target within the earliest's reach (the 4-2-1s' later
    // secondary no longer coils through the other: Hayabusa 21 -> 4.5 mm,
    // CP4 37 -> 14 mm deep, 4 bends fewer).
    // 2026-11-18: 0, 4, 0, 9, 4. Each routed pipe starts from the clearest
    // of 36 shapes bent as a tube bender would (straights and arcs of 1.5
    // diameters), and a collector with ports beyond its mouth turns to face
    // them even where its end primaries fall short (2JZ 3, 0, 0, 4, 2 -> 0).
    // 2026-11-18: 0, 2, 0, 7, 4. A collector sits as far out as its
    // primaries reach, back along the trunk or turned below the engine,
    // whichever leaves the slackest the least to spend (LS3 0, 2, 0, 6, 4
    // -> 0, 0, 0, 4, 4).
    // 2026-11-18 (owner): 3, 0, 0, 16, 2. Each collector in its corridor,
    // low and back, primaries folded rather than coiled: plausible 17 of 18
    // (was 1). The cost: the 2JZ's turbo against its head on 430 mm
    // primaries (+2 clashes, +5 bends), the Hayabusa's 4-2-1 dropped down
    // the front (+1 clash), the I5's collector (+3 bends), the CP4's (+1);
    // the Hayabusa's and CP4's self-clashes gone (-2), the LS3's stretch
    // halved (-2).
    // 2026-12-12 (audit R01): 2, 0, 0, 15, 2. What follows a turned
    // collector spreads across the trunk, not along it: the Hayabusa's 4-2-1
    // merge takes its secondaries side by side (1 clash, 1 bend fewer).
    const std::array<std::size_t, 5> measured { 2, 0, 0, 15, 2 };
    const std::array<const char*, 5> names { "duct clashes", "self-clashes", "engine clashes", "tight bends",
                                             "stretched pipes" };
    for (std::size_t k = 0; k < measured.size(); ++k)
        require(routeIssues[k] <= measured[k], std::string("no more ") + names[k] + " than when measured ("
                                                   + std::to_string(routeIssues[k]) + ")");
    // 2026-11-18: the EJ25's alone, its one collector fed by both banks
    // hung towards its turbo (asymmetry 120 mm).
    require(implausibleEngines <= 1U, "no more implausible exhausts than when measured ("
                                          + std::to_string(implausibleEngines) + ")");
    checkCrankClock();
    checkGasFieldCapture(catalogue.entries.front().config);
    checkGasProbe(catalogue.entries.front().config);
    for (const auto& entry : catalogue.entries)
        checkStoppedIntakeAtRest(entry.config, entry.config.name.find("CP2") != std::string::npos
                                                   || entry.config.name.find("LS3") != std::string::npos);
    std::cout << "EngineModel3D: routes: " << routeIssues[0] << " clashes, " << routeIssues[1] << " self-clashes, "
              << routeIssues[2] << " engine clashes, " << routeIssues[3] << " tight bends, " << routeIssues[4]
              << " stretched\n";
    std::cout << "EngineModel3D: " << catalogue.entries.size() << " engines checked; " << stretchedPipes << " of "
              << checkedPipes << " exhaust pipes drawn more than 3% longer than authored\n";
    return 0;
}
