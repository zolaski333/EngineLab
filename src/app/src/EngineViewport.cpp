#include <enginelab/app/EngineViewport.hpp>
#include <enginelab/app/FuelEditing.hpp>
#include <enginelab/app/GraphicsProbe.hpp>
#include <enginelab/catalog/EngineDesign.hpp>
#include <enginelab/exhaust/ExhaustComponentResize.hpp>
#include <enginelab/foundation/CrankTiming.hpp>
#include <enginelab/foundation/CylinderResize.hpp>
#include <enginelab/foundation/IntakeResize.hpp>
#include <enginelab/foundation/TurboSizing.hpp>
#include <enginelab/foundation/TwoStrokePorts.hpp>
#include <enginelab/foundation/ValveSizing.hpp>
#include <enginelab/render/ListenerFrame.hpp>
#include <enginelab/runtime/VariatorControl.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>
#include <enginelab/simulation/SimulationAccuracy.hpp>
#include <enginelab/exhaust/LegacyExhaustNetwork.hpp>

#include <enginelab/app/Theme.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <utility>

namespace enginelab::ui {
namespace {
[[nodiscard]] double crankThrowMmFor(const EngineConfig& config, const CylinderConfig& cylinder) noexcept {
    if (cylinder.crankJournalId != 0) {
        const auto journal = std::find_if(config.crankJournals.begin(), config.crankJournals.end(),
            [&cylinder](const CrankJournalConfig& item) { return item.id == cylinder.crankJournalId; });
        if (journal != config.crankJournals.end()) return journal->throwMm;
    }
    return cylinder.strokeMm * 0.5;
}

[[nodiscard]] double crankOffsetDegreesFor(const EngineConfig& config, const CylinderConfig& cylinder) noexcept {
    (void)config;
    return cylinder.crankOffsetDegrees;
}

[[nodiscard]] double mechanicalCrankOffsetDegreesFor(const EngineConfig& config,
                                                      const CylinderConfig& cylinder) noexcept {
    if (config.layout == EngineLayout::radial) return cylinder.bankOffsetDegrees;
    if (cylinder.crankJournalId != 0) {
        const auto journal = std::find_if(config.crankJournals.begin(), config.crankJournals.end(),
            [&cylinder](const CrankJournalConfig& item) { return item.id == cylinder.crankJournalId; });
        if (journal != config.crankJournals.end()) return journal->angleDegrees;
    }
    return cylinder.crankOffsetDegrees;
}
} // namespace

EngineCutawayView::EngineCutawayView(const DashboardModel& model) : model_(model) {
    setWantsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);
}

void EngineCutawayView::setLayer(int layer) {
    layer_ = std::clamp(layer, 0, 3);
    repaint();
}

void EngineCutawayView::paint(juce::Graphics& g) {
    const auto area = getLocalBounds().toFloat().reduced(24.0F, 0.0F).withTrimmedTop(56.0F)
        .withTrimmedBottom(40.0F);
    const auto centre = area.getCentre();
    g.addTransform(juce::AffineTransform::translation(-centre.x, -centre.y)
        .scaled(zoom_)
        .translated(centre.x + pan_.x, centre.y + pan_.y));
    drawEngine(g, area);
}

void EngineCutawayView::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) {
    if (wheelModifierActive && wheelModifierActive()) {
        juce::Component::mouseWheelMove(event, wheel);
        return;
    }
    zoom_ = std::clamp(zoom_ * std::exp(wheel.deltaY * 0.55F), 0.45F, 3.5F);
    repaint();
}

void EngineCutawayView::mouseDown(const juce::MouseEvent&) { dragStartPan_ = pan_; }

void EngineCutawayView::mouseDrag(const juce::MouseEvent& event) {
    pan_ = dragStartPan_ + event.getOffsetFromDragStart().toFloat() / zoom_;
    repaint();
}

void EngineCutawayView::mouseDoubleClick(const juce::MouseEvent&) {
    pan_ = {};
    zoom_ = 1.0F;
    repaint();
}

void EngineCutawayView::drawEngine(juce::Graphics& g, juce::Rectangle<float> area) const {
    const auto& config = model_.config;
    const auto& state = model_.state;
    const auto count = static_cast<int>(config.cylinders.size());
    if (count <= 0) return;
    const auto showFlow = layer_ == 0 || layer_ == 3;
    const auto showCombustion = layer_ == 0 || layer_ == 1;
    const auto showValvetrain = layer_ == 0 || layer_ == 1;
    if (config.layout == EngineLayout::radial) {
        auto body = area.reduced(10.0F);
        const auto diameter = std::min(body.getWidth(), body.getHeight());
        const auto radius = diameter * 0.30F;
        const auto strokeTravel = diameter * 0.13F;
        const auto cylinderWidth = std::clamp(diameter * 0.115F, 42.0F, 72.0F);
        const auto cylinderHeight = std::clamp(diameter * 0.245F, 88.0F, 138.0F);
        const auto center = body.getCentre();
        g.setColour(colours::panelRaised);
        g.fillEllipse(center.x - radius * 0.72F, center.y - radius * 0.72F, radius * 1.44F, radius * 1.44F);
        g.setColour(colours::lineStrong);
        g.drawEllipse(center.x - radius * 0.72F, center.y - radius * 0.72F, radius * 1.44F, radius * 1.44F, 1.4F);
        g.setColour(colours::intake.withAlpha(0.20F));
        g.drawEllipse(center.x - radius * 1.13F, center.y - radius * 1.13F, radius * 2.26F, radius * 2.26F, 5.0F);
        g.setColour(colours::accent.withAlpha(0.27F));
        g.drawEllipse(center.x - radius * 1.34F, center.y - radius * 1.34F, radius * 2.68F, radius * 2.68F, 5.0F);

        for (int index = 0; index < count; ++index) {
            const auto& cylinder = config.cylinders[static_cast<std::size_t>(index)];
            const auto* liveCylinder = static_cast<std::size_t>(index) < state.cylinderStateCount
                ? &state.cylinderStates[static_cast<std::size_t>(index)] : nullptr;
            const auto mechanicalPhase = std::fmod(state.crankAngleDegrees
                - mechanicalCrankOffsetDegreesFor(config, cylinder) + 720.0, 360.0);
            const auto pistonAngle = mechanicalPhase * std::numbers::pi / 180.0;
            const auto crankRadius = crankThrowMmFor(config, cylinder);
            const auto rodLength = std::max(cylinder.connectingRodMm, crankRadius + 0.1);
            const auto sliderTravel = crankRadius * (1.0 - std::cos(pistonAngle)) + rodLength
                - std::sqrt(std::max(0.0, rodLength * rodLength
                    - crankRadius * crankRadius * std::sin(pistonAngle) * std::sin(pistonAngle)));
            const auto travel = static_cast<float>(std::clamp(liveCylinder != nullptr
                ? liveCylinder->pistonTravelMm / cylinder.strokeMm : sliderTravel / cylinder.strokeMm, 0.0, 1.0));
            const auto angle = -std::numbers::pi * 0.5
                + cylinder.bankOffsetDegrees * std::numbers::pi / 180.0;
            const auto unitX = static_cast<float>(std::cos(angle));
            const auto unitY = static_cast<float>(std::sin(angle));
            // The barrel belongs to the crankcase and must remain fixed. Only
            // the piston/wrist pin travels on the cylinder axis. The previous
            // code reused the live wrist-pin point as the chamber centre, which
            // made the complete radial cylinder follow its connecting rod.
            const auto cylinderCenterX = center.x
                + unitX * (radius + strokeTravel * 0.5F);
            const auto cylinderCenterY = center.y
                + unitY * (radius + strokeTravel * 0.5F);
            auto pistonCenterX = center.x + unitX * (radius + travel * strokeTravel);
            auto pistonCenterY = center.y + unitY * (radius + travel * strokeTravel);
            const auto sharedCrankAngle = state.crankAngleDegrees * std::numbers::pi / 180.0;
            auto crankPinX = center.x + static_cast<float>(std::cos(sharedCrankAngle)) * diameter * 0.060F;
            auto crankPinY = center.y + static_cast<float>(std::sin(sharedCrankAngle)) * diameter * 0.060F;
            if (liveCylinder != nullptr) {
                const auto mechanicalScale = radius / static_cast<float>(rodLength + crankRadius);
                crankPinX = center.x + static_cast<float>(liveCylinder->crankPinXMm) * mechanicalScale;
                crankPinY = center.y + static_cast<float>(liveCylinder->crankPinYMm) * mechanicalScale;
                pistonCenterX = center.x + static_cast<float>(liveCylinder->wristPinXMm) * mechanicalScale;
                pistonCenterY = center.y + static_cast<float>(liveCylinder->wristPinYMm) * mechanicalScale;
            }
            if (showFlow && liveCylinder != nullptr) {
                const auto intakePulse = static_cast<float>(std::clamp(liveCylinder->intakeFlowMgPerCycle / 55.0, 0.0, 1.0));
                const auto exhaustPulse = static_cast<float>(std::clamp(liveCylinder->exhaustFlowMgPerCycle / 55.0, 0.0, 1.0));
                g.setColour(colours::intake.withAlpha(0.18F + intakePulse * 0.52F));
                g.drawLine(center.x + unitX * radius * 1.13F, center.y + unitY * radius * 1.13F,
                           cylinderCenterX, cylinderCenterY, 1.4F + intakePulse * 3.4F);
                g.setColour(colours::accent.withAlpha(0.18F + exhaustPulse * 0.52F));
                g.drawLine(center.x + unitX * radius * 1.34F, center.y + unitY * radius * 1.34F,
                           cylinderCenterX, cylinderCenterY, 1.4F + exhaustPulse * 3.4F);
            }
            g.setColour(colours::label);
            g.drawLine(pistonCenterX, pistonCenterY, crankPinX, crankPinY, 4.0F);
            g.saveState();
            g.addTransform(juce::AffineTransform::rotation(static_cast<float>(angle + std::numbers::pi * 0.5),
                                                           cylinderCenterX, cylinderCenterY));
            const auto chamber = juce::Rectangle<float>(cylinderCenterX - cylinderWidth * 0.5F,
                                                        cylinderCenterY - cylinderHeight * 0.5F,
                                                        cylinderWidth, cylinderHeight);
            g.setColour(colours::panel);
            g.fillRoundedRectangle(chamber, 3.0F);
            g.setColour(colours::lineHover);
            g.drawRoundedRectangle(chamber, 3.0F, 1.0F);
            if (showCombustion && liveCylinder != nullptr && liveCylinder->combustionActive && liveCylinder->combustionPulse > 0.08) {
                g.setColour(liveCylinder->misfiring ? colours::critical.withAlpha(0.53F) : colours::accentLight.withAlpha(0.60F));
                g.fillEllipse(chamber.reduced(8.0F, cylinderHeight * 0.35F));
            }
            g.setColour(colours::intake);
            g.drawLine(chamber.getX() + cylinderWidth * 0.30F, chamber.getY() + 5.0F,
                       chamber.getX() + cylinderWidth * 0.30F, chamber.getY() + 23.0F, 3.0F);
            g.setColour(colours::accent);
            g.drawLine(chamber.getX() + cylinderWidth * 0.70F, chamber.getY() + 5.0F,
                       chamber.getX() + cylinderWidth * 0.70F, chamber.getY() + 23.0F, 3.0F);
            g.setColour(colours::muted);
            g.fillRoundedRectangle(chamber.getX() + 5.0F, chamber.getBottom() - 28.0F - travel * 18.0F,
                                   cylinderWidth - 10.0F, 20.0F, 3.0F);
            g.restoreState();
            if (liveCylinder != nullptr) {
                g.setColour(liveCylinder->misfireProbability > 0.2 ? colours::critical : colours::label);
                g.setFont(monoFont(11.0F));
                g.drawFittedText("C" + juce::String(liveCylinder->id) + "  "
                    + model_.units.text(units::Quantity::pressure, liveCylinder->pressureEstimateBar * 100.0),
                    juce::Rectangle<float>(cylinderCenterX - 38.0F, cylinderCenterY - 8.0F, 76.0F, 16.0F).toNearestInt(),
                    juce::Justification::centred, 1);
            }
        }
        const auto crankNeedle = state.crankAngleDegrees * std::numbers::pi / 180.0;
        g.setColour(colours::text);
        g.fillEllipse(center.x - 11.0F, center.y - 11.0F, 22.0F, 22.0F);
        g.drawLine(center.x, center.y,
                   center.x + static_cast<float>(std::cos(crankNeedle)) * diameter * 0.085F,
                   center.y + static_cast<float>(std::sin(crankNeedle)) * diameter * 0.085F, 4.0F);
        return;
    }
    const auto bankCount = std::max<std::size_t>(1, config.banks.size());
    int columns = config.banks.empty() ? count : 1;
    for (const auto& bank : config.banks)
        columns = std::max(columns, static_cast<int>(bank.cylinderIds.size()));
    const auto spacing = 14.0F;
    const auto cylinderWidth = std::clamp((area.getWidth() - spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns), 46.0F, 112.0F);
    const auto totalWidth = cylinderWidth * static_cast<float>(columns) + spacing * static_cast<float>(columns - 1);
    const auto startX = area.getCentreX() - totalWidth * 0.5F;
    const auto bankGap = bankCount > 1 ? 14.0F : 0.0F;
    const auto bankHeight = bankCount > 1
        ? std::max(54.0F, (area.getHeight() * 0.90F - bankGap * static_cast<float>(bankCount - 1))
            / static_cast<float>(bankCount))
        : area.getHeight() * 0.72F;

    const auto runnerTop = area.getY() + 10.0F;
    g.setColour(colours::intake.withAlpha(0.20F));
    g.fillRoundedRectangle(area.withY(runnerTop).withHeight(11.0F).reduced(12.0F, 0.0F), 2.0F);
    g.setColour(colours::accent.withAlpha(0.27F));
    g.fillRoundedRectangle(area.withY(area.getBottom() - 18.0F).withHeight(11.0F).reduced(12.0F, 0.0F), 2.0F);

    for (int index = 0; index < count; ++index) {
        const auto& cylinder = config.cylinders[static_cast<std::size_t>(index)];
        const auto* liveCylinder = static_cast<std::size_t>(index) < state.cylinderStateCount
            ? &state.cylinderStates[static_cast<std::size_t>(index)] : nullptr;
        std::size_t bankIndex = 0;
        int column = index;
        const CylinderBankConfig* bankConfig = nullptr;
        for (std::size_t candidate = 0; candidate < config.banks.size(); ++candidate) {
            const auto found = std::find(config.banks[candidate].cylinderIds.begin(),
                                         config.banks[candidate].cylinderIds.end(), cylinder.id);
            if (found != config.banks[candidate].cylinderIds.end()) {
                bankIndex = candidate;
                column = static_cast<int>(std::distance(config.banks[candidate].cylinderIds.begin(), found));
                bankConfig = &config.banks[candidate];
                break;
            }
        }
        const auto phase = std::fmod(state.crankAngleDegrees
            - crankOffsetDegreesFor(config, cylinder) + 720.0, 720.0);
        const auto mechanicalPhase = std::fmod(state.crankAngleDegrees
            - mechanicalCrankOffsetDegreesFor(config, cylinder) + 720.0, 360.0);
        const auto pistonAngle = mechanicalPhase * std::numbers::pi / 180.0;
        const auto crankRadius = crankThrowMmFor(config, cylinder);
        const auto rodLength = std::max(cylinder.connectingRodMm, crankRadius + 0.1);
        const auto sliderTravel = crankRadius * (1.0 - std::cos(pistonAngle)) + rodLength
            - std::sqrt(std::max(0.0, rodLength * rodLength
                - crankRadius * crankRadius * std::sin(pistonAngle) * std::sin(pistonAngle)));
        const auto travel = static_cast<float>(std::clamp(liveCylinder != nullptr
            ? liveCylinder->pistonTravelMm / cylinder.strokeMm : sliderTravel / cylinder.strokeMm, 0.0, 1.0));
        const auto x = startX + static_cast<float>(column) * (cylinderWidth + spacing);
        const auto top = area.getY() + 20.0F + static_cast<float>(bankIndex) * (bankHeight + bankGap);
        const auto height = bankHeight - 18.0F;
        const auto pistonY = top + 43.0F + travel * (height - 92.0F);
        const auto centerX = x + cylinderWidth * 0.5F;
        const auto crankY = top + height - 18.0F;
        g.saveState();
        if (bankConfig != nullptr && std::abs(bankConfig->angleDegrees) > 0.1) {
            const auto visualDegrees = std::clamp(bankConfig->angleDegrees * 0.12, -12.0, 12.0);
            g.addTransform(juce::AffineTransform::rotation(static_cast<float>(visualDegrees * std::numbers::pi / 180.0),
                                                           centerX, crankY));
        }
        g.setColour(colours::panel); g.fillRoundedRectangle(x, top, cylinderWidth, height, 3.0F);
        g.setColour(colours::lineHover); g.drawRoundedRectangle(x, top, cylinderWidth, height, 3.0F, 1.0F);
        const auto valves = config.cycle != EngineCycle::twoStroke;
        const auto fallbackIntakeLift = !valves ? 0.0 : profiledValveLiftMm(phase, 360.0 + config.camshafts.intakeCenterlineDegrees,
            config.camshafts.intakeDurationDegrees, config.camshafts.intakeLiftMm, config.camshafts.intakeLiftProfile);
        const auto fallbackExhaustLift = !valves ? 0.0 : profiledValveLiftMm(phase, 360.0 - config.camshafts.exhaustCenterlineDegrees,
            config.camshafts.exhaustDurationDegrees, config.camshafts.exhaustLiftMm, config.camshafts.exhaustLiftProfile);
        const auto intakeLift = liveCylinder != nullptr ? liveCylinder->intakeValveLiftMm : fallbackIntakeLift;
        const auto exhaustLift = liveCylinder != nullptr ? liveCylinder->exhaustValveLiftMm : fallbackExhaustLift;
        const auto intakeDrop = static_cast<float>(intakeLift
            / std::max({ 1.0, config.camshafts.intakeLiftMm, config.camshafts.highIntakeLiftMm }) * 17.0);
        const auto exhaustDrop = static_cast<float>(exhaustLift
            / std::max({ 1.0, config.camshafts.exhaustLiftMm, config.camshafts.highExhaustLiftMm }) * 17.0);
        if (showValvetrain) {
            g.setColour(colours::intake); g.drawLine(x + cylinderWidth * 0.30F, top + 5.0F, x + cylinderWidth * 0.30F, top + 22.0F + intakeDrop, 3.0F);
            g.fillEllipse(x + cylinderWidth * 0.21F, top + 18.0F + intakeDrop, cylinderWidth * 0.18F, 4.0F);
            g.setColour(colours::accent); g.drawLine(x + cylinderWidth * 0.70F, top + 5.0F, x + cylinderWidth * 0.70F, top + 22.0F + exhaustDrop, 3.0F);
            g.fillEllipse(x + cylinderWidth * 0.61F, top + 18.0F + exhaustDrop, cylinderWidth * 0.18F, 4.0F);
        }
        if (showCombustion && liveCylinder != nullptr && liveCylinder->combustionActive && liveCylinder->combustionPulse > 0.08) {
            g.setColour(liveCylinder->misfiring ? colours::critical.withAlpha(0.53F) : colours::accentLight.withAlpha(0.60F));
            g.fillEllipse(x + 9.0F, top + 30.0F, cylinderWidth - 18.0F, 22.0F);
        }
        if (showFlow && liveCylinder != nullptr) {
            const auto intakePulse = static_cast<float>(std::clamp(liveCylinder->intakeFlowMgPerCycle / 45.0, 0.0, 1.0));
            const auto exhaustPulse = static_cast<float>(std::clamp(liveCylinder->exhaustFlowMgPerCycle / 45.0, 0.0, 1.0));
            g.setColour(colours::intake.withAlpha(0.20F + intakePulse * 0.58F));
            g.drawLine(centerX, runnerTop + 9.0F, centerX, top + 25.0F, 2.0F + intakePulse * 4.0F);
            g.setColour(colours::accent.withAlpha(0.20F + exhaustPulse * 0.58F));
            g.drawLine(centerX, top + height - 24.0F, centerX, area.getBottom() - 13.0F, 2.0F + exhaustPulse * 4.0F);
        }
        g.setColour(colours::muted); g.fillRoundedRectangle(x + 5.0F, pistonY, cylinderWidth - 10.0F, 22.0F, 3.0F);
        const auto crankX = centerX + static_cast<float>(std::sin(pistonAngle)) * 14.0F;
        g.setColour(colours::label); g.drawLine(centerX, pistonY + 18.0F, crankX, crankY, 4.0F);
        g.setColour(colours::text); g.fillEllipse(crankX - 4.0F, crankY - 4.0F, 8.0F, 8.0F);
        if (liveCylinder != nullptr) {
            const auto& cylinderState = *liveCylinder;
            g.setColour(cylinderState.misfireProbability > 0.2 ? colours::critical : colours::label);
            g.setFont(monoFont(11.0F));
            g.drawFittedText("C" + juce::String(cylinderState.id) + "  "
                + model_.units.text(units::Quantity::pressure, cylinderState.pressureEstimateBar * 100.0),
                juce::Rectangle<float>(x + 3.0F, top + height - 14.0F, cylinderWidth - 6.0F, 12.0F).toNearestInt(),
                juce::Justification::centred, 1);
        }
        g.restoreState();
    }
}


// ------------------------------------------------------------------ settings
juce::File ViewSettings::file() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("EngineLab").getChildFile("view.json");
}

void ViewSettings::load() {
    const auto parsed = juce::JSON::parse(file());
    const auto* object = parsed.getDynamicObject();
    if (object == nullptr) return;
    const auto flag = [object](const char* name, bool fallback) {
        return object->hasProperty(name) ? static_cast<bool>(object->getProperty(name)) : fallback;
    };
    renderer3d = object->getProperty("renderer").toString() != "2d";
    if (object->hasProperty("frameRateCap"))
        frameRateCap = std::clamp(static_cast<int>(object->getProperty("frameRateCap")), 0, 1000);
    vsync = flag("vsync", vsync);
    motionBlur = flag("motionBlur", motionBlur);
    antiAliasing = flag("antiAliasing", antiAliasing);
    shadows = flag("shadows", shadows);
    fineExhaustWaves = flag("fineExhaustWaves", fineExhaustWaves);
    // Saved under a new key since it is on by default: every view.json
    // written while it was off by default holds "cameraMicrophone": false
    // without anyone having chosen it.
    cameraMicrophone = flag("microphoneOnCamera", cameraMicrophone);
    const auto waves = object->getProperty("pressureWaves").toString();
    if (waves == "strength") pressureWaves = PressureWaves::strength;
    else if (waves == "live") pressureWaves = PressureWaves::live;
    else pressureWaves = PressureWaves::hidden;
}

void ViewSettings::save() const {
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty("renderer", renderer3d ? "3d" : "2d");
    object->setProperty("frameRateCap", frameRateCap);
    object->setProperty("vsync", vsync);
    object->setProperty("motionBlur", motionBlur);
    object->setProperty("antiAliasing", antiAliasing);
    object->setProperty("shadows", shadows);
    object->setProperty("fineExhaustWaves", fineExhaustWaves);
    object->setProperty("microphoneOnCamera", cameraMicrophone);
    object->setProperty("pressureWaves", pressureWaves == PressureWaves::strength ? "strength"
                                         : pressureWaves == PressureWaves::live   ? "live"
                                                                                  : "hidden");
    const auto target = file();
    (void)target.getParentDirectory().createDirectory();
    (void)target.replaceWithText(juce::JSON::toString(juce::var(object.release())));
}

// --------------------------------------------------------------- cycle panel
namespace {
constexpr int cycleRowHeight = 17;
constexpr std::size_t cycleMaximumRows = 8;
const std::array<const char*, 4> strokeNames { "Power", "Exhaust", "Intake", "Compression" };
// Functions, not tables: the theme's colours are themselves initialised at
// start-up, in another order.
[[nodiscard]] juce::Colour strokeColour(std::size_t stroke) {
    const std::array<juce::Colour, 4> text { colours::accent, colours::exhaust, colours::intake, colours::label };
    return text[stroke];
}
[[nodiscard]] juce::Colour strokeBand(std::size_t stroke) {
    const std::array<juce::Colour, 4> bands { colours::accent.withAlpha(0.33F), colours::exhaust.withAlpha(0.40F),
                                              colours::intake.withAlpha(0.27F), colours::lineHover };
    return bands[stroke];
}
} // namespace

void CyclePanel::setCylinders(std::vector<juce::String> labels, EngineCycle cycle) {
    labels_ = std::move(labels);
    cycle_ = cycle;
    repaint();
}

int CyclePanel::idealHeight() const {
    const auto rows = std::min(labels_.size(), cycleMaximumRows) + (labels_.size() > cycleMaximumRows ? 1U : 0U);
    return static_cast<int>(rows) * cycleRowHeight + 16;
}

void CyclePanel::paint(juce::Graphics& g) {
    const auto bounds = getLocalBounds().toFloat().reduced(0.5F);
    g.setColour(colours::background.withAlpha(0.84F));
    g.fillRoundedRectangle(bounds, cornerRadius);
    g.setColour(colours::lineStrong);
    g.drawRoundedRectangle(bounds, cornerRadius, 1.0F);
    if (!phaseOf) return;
    auto area = getLocalBounds().reduced(12, 8);
    const auto rows = std::min(labels_.size(), cycleMaximumRows);
    for (std::size_t i = 0; i < rows; ++i) {
        auto row = area.removeFromTop(cycleRowHeight).toFloat();
        // A two-stroke has two strokes: power (with exhaust and transfer), then
        // compression.
        const auto twoStroke = cycle_ == EngineCycle::twoStroke;
        const auto cycleDegrees = cycleDegreesOf(cycle_);
        const auto phase = std::clamp(phaseOf(i), 0.0, cycleDegrees - 0.001);
        const auto stroke = strokeIndexOf(cycle_, phase);
        g.setFont(monoFont(11.0F));
        g.setColour(colours::muted);
        g.drawText(labels_[i], row.removeFromLeft(cycle_ == EngineCycle::rotary ? 40.0F : 28.0F),
                   juce::Justification::centredLeft, false);
        g.setColour(strokeColour(stroke));
        g.drawText(strokeNames[stroke], row.removeFromRight(78.0F), juce::Justification::centredRight, false);
        const auto track = row.withSizeKeepingCentre(row.getWidth() - 8.0F, 6.0F);
        juce::Path clip;
        clip.addRoundedRectangle(track, 1.0F);
        g.saveState();
        g.reduceClipRegion(clip);
        const auto bands = twoStroke ? std::size_t { 2 } : std::size_t { 4 };
        const auto bandWidth = 1.0F / static_cast<float>(bands);
        for (std::size_t band = 0; band < bands; ++band) {
            g.setColour(strokeBand(twoStroke && band == 1 ? 3 : band));
            g.fillRect(track.withX(track.getX() + track.getWidth() * static_cast<float>(band) * bandWidth)
                           .withWidth(track.getWidth() * bandWidth));
        }
        g.restoreState();
        g.setColour(colours::text);
        g.fillRect(juce::Rectangle<float>(track.getX() + track.getWidth() * static_cast<float>(phase / cycleDegrees) - 1.0F,
                                          track.getY() - 2.0F, 2.0F, 10.0F));
    }
    if (labels_.size() > cycleMaximumRows) {
        g.setFont(uiFont(11.5F));
        g.setColour(colours::label);
        g.drawText("+" + juce::String(static_cast<int>(labels_.size() - cycleMaximumRows))
                       + (cycle_ == EngineCycle::rotary ? " more faces" : " more cylinders"),
                   area.removeFromTop(cycleRowHeight), juce::Justification::centredLeft, false);
    }
}

// --------------------------------------------------------------- wave legend
namespace {
/** The scale as the legend prints it. juce::String(float, 0) means "default
    precision", not "no decimals". */
juce::String legendFigure(float pascals) {
    return pascals < 10'000.0F ? juce::String(pascals / 1'000.0F, 1) : juce::String(juce::roundToInt(pascals / 1'000.0F));
}
} // namespace

void WaveLegend::setScale(float pascals) {
    // Repaint only when the shown figure changes.
    if (legendFigure(pascals) == legendFigure(scalePa_)) return;
    scalePa_ = pascals;
    repaint();
}

void WaveLegend::setStrength(bool strength) {
    if (strength == strength_) return;
    strength_ = strength;
    repaint();
}

void WaveLegend::paint(juce::Graphics& g) {
    auto area = getLocalBounds().toFloat();
    g.setColour(colours::background.withAlpha(0.84F));
    g.fillRoundedRectangle(area, cornerRadius);
    g.setColour(colours::lineStrong);
    g.drawRoundedRectangle(area.reduced(0.5F), cornerRadius, 1.0F);
    area = area.reduced(12.0F, 8.0F);

    auto header = area.removeFromTop(14.0F);
    g.setFont(sectionFont());
    g.setColour(colours::muted);
    g.drawText(strength_ ? utf8("Pulsation strength") : utf8("Pressure waves"), header,
               juce::Justification::centredLeft, false);
    g.setFont(monoFont(10.5F, false));
    g.drawText(strength_ ? legendFigure(scalePa_) + " kPa rms" : utf8("±") + legendFigure(scalePa_) + " kPa",
               header, juce::Justification::centredRight, false);

    // The Test cell scale, as render::pressureColour paints the ducts: violet,
    // grey at the mean, amber, pale yellow.
    const auto pressureNeutral = juce::Colour(0xff5d5f63);
    // The strength bar starts at the grey: a root mean square is never
    // negative.
    const auto bar = area.removeFromTop(14.0F).withSizeKeepingCentre(area.getWidth(), 8.0F);
    juce::ColourGradient gradient(strength_ ? pressureNeutral : colours::pressureLow, bar.getX(), 0.0F,
                                  colours::accentLight, bar.getRight(), 0.0F, false);
    if (!strength_) gradient.addColour(0.5, pressureNeutral);
    gradient.addColour(strength_ ? 0.7 : 0.85, colours::accent);
    g.setGradientFill(gradient);
    g.fillRoundedRectangle(bar, 1.0F);

    g.setFont(uiFont(11.0F));
    g.setColour(colours::muted);
    const auto ticks = area.removeFromTop(14.0F);
    if (strength_) {
        g.drawText(utf8("still"), ticks, juce::Justification::centredLeft, false);
        g.drawText(utf8("strong pulses"), ticks, juce::Justification::centredRight, false);
        return;
    }
    g.drawText(utf8("below mean"), ticks, juce::Justification::centredLeft, false);
    g.drawText(utf8("cycle mean"), ticks, juce::Justification::centred, false);
    g.drawText(utf8("above mean"), ticks, juce::Justification::centredRight, false);
}

// ------------------------------------------------------------ part inspector
namespace {
constexpr int inspectorRowHeight = 19;
constexpr int inspectorHeader = 46;
constexpr int inspectorScopeHeight = 118;
constexpr int inspectorEditRow = 26;
constexpr int inspectorEditButtons = 30;
constexpr int inspectorEditHeader = 24;
constexpr int inspectorStepperWidth = 26;
constexpr int inspectorValueWidth = 78;
constexpr int inspectorWidth = 280;
constexpr int inspectorScrollBarWidth = 8;
} // namespace

PartInspector::Field& PartInspector::Edit::length(juce::String label, double millimetres, double step,
                                                  double fineStep, double minimum, double maximum) {
    auto& field = fields.emplace_back();
    field.label = std::move(label);
    field.unit = " mm";
    field.quantity = units::Quantity::length;
    field.value = millimetres;
    field.step = step;
    field.fineStep = fineStep;
    field.minimum = minimum;
    field.maximum = maximum;
    return field;
}

PartInspector::Field& PartInspector::Edit::value(juce::String label, double value, juce::String unit, int decimals,
                                                 double step, double fineStep, double minimum, double maximum) {
    auto& field = fields.emplace_back();
    field.label = std::move(label);
    field.unit = std::move(unit);
    field.decimals = decimals;
    field.value = value;
    field.step = step;
    field.fineStep = fineStep;
    field.minimum = minimum;
    field.maximum = maximum;
    return field;
}

namespace {

/** The current option, marked as a list that opens. */
[[nodiscard]] juce::String choiceText(const PartInspector::Edit::Choice& choice) {
    return choice.options[static_cast<std::size_t>(choice.index)] + juce::String::fromUTF8(" \xe2\x96\xbe");
}

} // namespace

PartInspector::PartInspector() {
    for (auto* button : { &resetEdit_, &choiceEdit_, &secondChoiceEdit_ }) addChildComponent(button);
    // A click opens the list of options (it used to step to the next one, so
    // reaching the fourth gearbox meant three restyles of the running box).
    choiceEdit_.onClick = [this] { openChoice(false); };
    secondChoiceEdit_.onClick = [this] { openChoice(true); };
    valueEditor_.setJustification(juce::Justification::centred);
    valueEditor_.setFont(monoFont(11.5F, false));
    valueEditor_.setIndents(4, 3);
    valueEditor_.setInputRestrictions(9, "-0123456789.,");
    valueEditor_.setColour(juce::TextEditor::backgroundColourId, colours::panelRaised);
    valueEditor_.setColour(juce::TextEditor::textColourId, colours::text);
    valueEditor_.setColour(juce::TextEditor::outlineColourId, colours::accent);
    valueEditor_.setColour(juce::TextEditor::focusedOutlineColourId, colours::accent);
    valueEditor_.onReturnKey = [this] { endTyping(true); };
    valueEditor_.onEscapeKey = [this] { endTyping(false); };
    valueEditor_.onFocusLost = [this] { endTyping(false); };
    addChildComponent(valueEditor_);
    resetEdit_.setTooltip("Back to the values this part had when you selected it");
    resetEdit_.onClick = [this] {
        if (!edit_) return;
        pending_ = origin_;
        setEditStatus({});
        updateEditButtons();
        sendEdit();
    };
}

void PartInspector::timerCallback() { sendEdit(); }

void PartInspector::sendEdit() {
    stopTimer();
    if (!edit_ || !onApplyEdit || pending_.size() != edit_->fields.size()) return;
    auto changed = false;
    for (std::size_t index = 0; index < pending_.size(); ++index)
        changed = changed || std::abs(pending_[index] - edit_->fields[index].value) >= 1.0e-6;
    if (changed) onApplyEdit(pending_);
}

void PartInspector::setEdit(std::optional<Edit> edit) {
    const auto sameValues = [](const Edit& left, const Edit& right) {
        if (left.fields.size() != right.fields.size()) return false;
        for (std::size_t index = 0; index < left.fields.size(); ++index)
            if (left.fields[index].value != right.fields[index].value) return false;
        return true;
    };
    const auto keep = edit && edit_ && edit->key == edit_->key && sameValues(*edit, *edit_);
    const auto layoutOf = [](const std::optional<Edit>& candidate) {
        juce::String layout;
        if (!candidate) return layout;
        for (const auto& field : candidate->fields) layout << (field.editable ? "e" : "r");
        return layout << candidate->note;
    };
    const auto resize = layoutOf(edit) != layoutOf(edit_);
    // A live edit comes back as the same part with its new values: the
    // origin stays, so Reset still knows where the editing started.
    const auto samePart = edit && edit_ && edit->key == edit_->key && edit->fields.size() == edit_->fields.size();
    if (!keep && edit) {
        pending_.clear();
        for (const auto& field : edit->fields) pending_.push_back(field.value);
        if (!samePart) origin_ = pending_;
    }
    if (!keep) {
        editStatus_.clear();
        stopTimer();
        if (typing_ >= 0) {
            typing_ = -1;
            valueEditor_.setVisible(false);
        }
    }
    edit_ = std::move(edit);
    const auto fieldCount = edit_ ? edit_->fields.size() : 0U;
    // One stepper pair per field, made once and kept: a gearbox of many
    // gears makes many (no cap, owner 2026-11-14).
    while (downButtons_.size() < fieldCount) {
        const auto index = downButtons_.size();
        auto& down = downButtons_.emplace_back(std::make_unique<ActionButton>("-", ActionButton::Style::compact));
        auto& up = upButtons_.emplace_back(std::make_unique<ActionButton>("+", ActionButton::Style::compact));
        down->onClick = [this, index] { stepEdit(index, -1.0); };
        up->onClick = [this, index] { stepEdit(index, 1.0); };
        addChildComponent(*down);
        addChildComponent(*up);
    }
    for (std::size_t index = 0; index < downButtons_.size(); ++index) {
        const auto shown = index < fieldCount && edit_->fields[index].editable;
        downButtons_[index]->setVisible(shown);
        upButtons_[index]->setVisible(shown);
        if (!shown) continue;
        const auto& field = edit_->fields[index];
        const auto tip = [&](double sign) {
            return field.label + (sign > 0.0 ? " +" : utf8(" \xe2\x88\x92")) + formatValue(index, field.step, true, true)
                + " (Shift: " + formatValue(index, field.fineStep, true, true) + ")";
        };
        downButtons_[index]->setTooltip(tip(-1.0));
        upButtons_[index]->setTooltip(tip(1.0));
    }
    resetEdit_.setVisible(edit_.has_value());
    const auto showChoice = [this](std::optional<Edit::Choice>* choice, ActionButton& button) {
        const auto shown = edit_.has_value() && choice->has_value() && !(*choice)->options.empty();
        button.setVisible(shown);
        if (!shown) return;
        auto& current = **choice;
        current.index = std::clamp(current.index, 0, static_cast<int>(current.options.size()) - 1);
        button.setButtonText(choiceText(current));
        button.setTooltip(current.tooltip);
    };
    std::optional<Edit::Choice> none;
    showChoice(edit_ ? &edit_->choice : &none, choiceEdit_);
    showChoice(edit_ ? &edit_->secondChoice : &none, secondChoiceEdit_);
    updateEditButtons();
    if (resize) setSize(getWidth(), idealHeight());
    resized();
    if (resize && onHeightChanged) onHeightChanged();
}

juce::String PartInspector::formatValue(std::size_t index, double value, bool withUnit, bool difference) const {
    if (!edit_ || index >= edit_->fields.size()) return {};
    const auto& field = edit_->fields[index];
    // A field with a quantity in a unit other than its own: the viewer's
    // unit and its precision.
    if (field.quantity && units_ != nullptr
        && &units_->preferences.of(*field.quantity) != units::unitsOf(*field.quantity).data()) {
        const auto& unit = units_->preferences.of(*field.quantity);
        const auto shown = value * unit.scale + (difference ? 0.0 : unit.offset);
        return juce::String(shown, unit.decimals)
            + (withUnit ? " " + units_->symbol(*field.quantity) : juce::String());
    }
    const auto decimals = field.decimals >= 0 ? field.decimals
                                              : (std::abs(value - std::round(value)) > 1.0e-6 ? 1 : 0);
    return juce::String(value, decimals) + (withUnit ? field.unit : juce::String());
}

void PartInspector::setEditStatus(juce::String status) {
    if (status == editStatus_) return;
    editStatus_ = std::move(status);
    setSize(getWidth(), idealHeight());
    resized();
    repaint();
    if (onHeightChanged) onHeightChanged();
}

void PartInspector::stepEdit(std::size_t index, double direction) {
    if (!edit_ || index >= edit_->fields.size() || index >= pending_.size()) return;
    const auto& field = edit_->fields[index];
    const auto fine = juce::ModifierKeys::currentModifiers.isShiftDown();
    auto& value = pending_[index];
    const auto step = fine ? field.fineStep : field.step;
    // Snap to the step, so a 452 mm pipe goes to 460 then 470.
    value = direction > 0.0 ? std::floor(value / step + 1.0e-6) * step + step
                            : std::ceil(value / step - 1.0e-6) * step - step;
    value = std::clamp(value, field.minimum, field.maximum);
    setEditStatus({});
    updateEditButtons();
    startTimer(editSettleMs);
}

void PartInspector::updateEditButtons() {
    auto changed = false;
    for (std::size_t index = 0; index < pending_.size() && index < origin_.size(); ++index)
        changed = changed || std::abs(pending_[index] - origin_[index]) > 1.0e-6;
    resetEdit_.setEnabled(edit_.has_value() && changed);
    repaint();
}

bool PartInspector::hasSecondChoice() const noexcept {
    return edit_ && edit_->secondChoice && !edit_->secondChoice->options.empty();
}

void PartInspector::openChoice(bool second) {
    if (!edit_) return;
    auto& slot = second ? edit_->secondChoice : edit_->choice;
    if (!slot || slot->options.empty()) return;
    auto& button = second ? secondChoiceEdit_ : choiceEdit_;
    juce::PopupMenu menu;
    for (std::size_t option = 0; option < slot->options.size(); ++option)
        menu.addItem(static_cast<int>(option) + 1, slot->options[option], true,
                     static_cast<int>(option) == slot->index);
    const auto key = edit_->key;
    menu.showMenuAsync(juce::PopupMenu::Options {}.withTargetComponent(&button).withMinimumWidth(button.getWidth()),
        [safe = juce::Component::SafePointer<PartInspector>(this), key, second](int result) {
            if (safe == nullptr || result <= 0) return;
            // The part may have changed while the menu was open.
            if (!safe->edit_ || safe->edit_->key != key) return;
            auto& current = second ? safe->edit_->secondChoice : safe->edit_->choice;
            if (!current) return;
            const auto picked = result - 1;
            if (picked >= static_cast<int>(current->options.size()) || picked == current->index) return;
            current->index = picked;
            (second ? safe->secondChoiceEdit_ : safe->choiceEdit_).setButtonText(choiceText(*current));
            const auto& callback = second ? safe->onSecondChoice : safe->onChoice;
            if (callback) callback(picked);
        });
}

int PartInspector::editHeight() const {
    if (!edit_) return 0;
    const auto width = static_cast<float>((getWidth() > 0 ? getWidth() : 280) - 24);
    auto height = inspectorEditHeader + inspectorEditRow * static_cast<int>(edit_->fields.size())
        + inspectorEditButtons * (hasSecondChoice() ? 2 : 1);
    for (const auto* text : { &edit_->note, &editStatus_ })
        if (text->isNotEmpty())
            height += 4 + static_cast<int>(std::ceil(noteLayout(*text, colours::faint, width).getHeight()));
    return height;
}

void PartInspector::resized() {
    if (!edit_) return;
    auto area = getLocalBounds().reduced(12, 8);
    area = area.removeFromBottom(editHeight());
    area.removeFromTop(inspectorEditHeader);
    for (std::size_t index = 0; index < edit_->fields.size(); ++index) {
        auto row = area.removeFromTop(inspectorEditRow).reduced(0, 2);
        if (index >= downButtons_.size()) continue;
        upButtons_[index]->setBounds(row.removeFromRight(inspectorStepperWidth));
        row.removeFromRight(inspectorValueWidth);
        downButtons_[index]->setBounds(row.removeFromRight(inspectorStepperWidth));
    }
    if (typing_ >= 0) valueEditor_.setBounds(valueArea(static_cast<std::size_t>(typing_)));
    if (hasSecondChoice())
        secondChoiceEdit_.setBounds(area.removeFromTop(inspectorEditButtons).withTrimmedTop(4).removeFromRight(160));
    auto buttons = area.removeFromTop(inspectorEditButtons).withTrimmedTop(4);
    resetEdit_.setBounds(buttons.removeFromRight(64));
    buttons.removeFromRight(6);
    choiceEdit_.setBounds(buttons.removeFromRight(128));
}

void PartInspector::paintEdit(juce::Graphics& g, juce::Rectangle<int> area) const {
    auto header = area.removeFromTop(inspectorEditHeader);
    g.setColour(colours::line);
    g.drawHorizontalLine(header.getY() + 6, static_cast<float>(header.getX()), static_cast<float>(header.getRight()));
    g.setFont(uiFont(10.5F, true).withExtraKerningFactor(0.06F));
    g.setColour(colours::muted);
    g.drawText(edit_->heading, header.withTrimmedTop(8), juce::Justification::centredLeft, false);
    // Whether the engine keeps running through the edit, or restarts.
    g.setColour(edit_->restarts ? colours::warn : colours::ok);
    g.drawText(edit_->restarts ? "RESTARTS" : "LIVE", header.withTrimmedTop(8), juce::Justification::centredRight,
               false);
    for (std::size_t index = 0; index < edit_->fields.size(); ++index) {
        const auto& field = edit_->fields[index];
        auto line = area.removeFromTop(inspectorEditRow);
        g.setColour(colours::muted);
        g.setFont(uiFont(12.0F));
        g.drawText(field.label, line, juce::Justification::centredLeft, true);
        line.removeFromRight(inspectorStepperWidth);
        const auto valueArea = line.removeFromRight(inspectorValueWidth);
        const auto value = index < pending_.size() ? pending_[index] : field.value;
        const auto original = index < origin_.size() ? origin_[index] : field.value;
        // A faint box: the value can be clicked and typed.
        if (field.editable) {
            g.setColour(colours::line);
            g.drawRoundedRectangle(valueArea.reduced(2, 3).toFloat(), cornerRadius, 1.0F);
        }
        g.setColour(std::abs(value - original) > 1.0e-6 ? colours::accentLight
                                                         : (field.editable ? colours::text : colours::muted));
        g.setFont(monoFont(11.5F, false));
        g.drawText(formatValue(index, value), valueArea, juce::Justification::centred, false);
    }
    // The button rows `resized` lays out: two with a second choice (audit APP-13).
    area.removeFromTop(inspectorEditButtons * (hasSecondChoice() ? 2 : 1));
    for (const auto* text : { &edit_->note, &editStatus_ }) {
        if (text->isEmpty()) continue;
        area.removeFromTop(4);
        const auto layout = noteLayout(*text, text == &editStatus_ ? colours::critical : colours::faint,
                                       static_cast<float>(area.getWidth()));
        layout.draw(g, area.removeFromTop(static_cast<int>(std::ceil(layout.getHeight()))).toFloat());
    }
}

void PartInspector::setScope(std::optional<Scope> scope) {
    const auto resize = scope.has_value() != scope_.has_value();
    scope_ = std::move(scope);
    if (resize) setSize(getWidth(), idealHeight());
    repaint();
    if (resize && onHeightChanged) onHeightChanged();
}

void PartInspector::show(juce::String title, juce::String subtitle, std::vector<Row> rows, juce::String note) {
    const auto resize = rows.size() != rows_.size() || note != note_;
    title_ = std::move(title);
    subtitle_ = std::move(subtitle);
    rows_ = std::move(rows);
    note_ = std::move(note);
    if (resize) setSize(getWidth(), idealHeight());
    repaint();
    if (resize && onHeightChanged) onHeightChanged();
}

juce::TextLayout PartInspector::noteLayout(const juce::String& note, juce::Colour colour, float width) const {
    juce::AttributedString text;
    text.append(note, uiFont(11.0F), colour);
    text.setWordWrap(juce::AttributedString::byWord);
    juce::TextLayout layout;
    layout.createLayout(text, width);
    return layout;
}

int PartInspector::idealHeight() const {
    const auto rows = inspectorHeader + inspectorRowHeight * static_cast<int>(rows_.size()) + 10
        + (scope_ ? inspectorScopeHeight : 0) + editHeight();
    if (note_.isEmpty()) return rows;
    // The viewport gives the inspector 280 px; before that, assume it.
    const auto width = static_cast<float>((getWidth() > 0 ? getWidth() : 280) - 24);
    return rows + 6 + static_cast<int>(std::ceil(noteLayout(note_, colours::faint, width).getHeight()));
}

juce::Rectangle<int> PartInspector::closeArea() const { return { getWidth() - 30, 6, 24, 24 }; }

void PartInspector::mouseUp(const juce::MouseEvent& event) {
    if (closeArea().contains(event.getPosition()) && onClose) onClose();
    if (!edit_ || event.mouseWasDraggedSinceMouseDown()) return;
    for (std::size_t index = 0; index < edit_->fields.size(); ++index) {
        if (edit_->fields[index].editable && valueArea(index).contains(event.getPosition())) {
            beginTyping(index);
            return;
        }
    }
}

void PartInspector::mouseMove(const juce::MouseEvent& event) {
    auto overValue = false;
    if (edit_)
        for (std::size_t index = 0; index < edit_->fields.size(); ++index)
            overValue = overValue || (edit_->fields[index].editable && valueArea(index).contains(event.getPosition()));
    setMouseCursor(overValue ? juce::MouseCursor::IBeamCursor : juce::MouseCursor::NormalCursor);
}

juce::Rectangle<int> PartInspector::valueArea(std::size_t index) const {
    if (!edit_ || index >= edit_->fields.size()) return {};
    auto area = getLocalBounds().reduced(12, 8);
    area = area.removeFromBottom(editHeight());
    area.removeFromTop(inspectorEditHeader);
    area.removeFromTop(inspectorEditRow * static_cast<int>(index));
    auto row = area.removeFromTop(inspectorEditRow).reduced(0, 2);
    row.removeFromRight(inspectorStepperWidth);
    return row.removeFromRight(inspectorValueWidth);
}

void PartInspector::beginTyping(std::size_t index) {
    if (!edit_ || index >= pending_.size()) return;
    stopTimer();
    sendEdit();
    // The edit just sent can rebuild the fields (fewer gears): the old last
    // ratio is gone (audit APP-12).
    if (!edit_ || index >= pending_.size()) return;
    typing_ = static_cast<int>(index);
    valueEditor_.setText(formatValue(index, pending_[index], false), false);
    valueEditor_.setBounds(valueArea(index));
    valueEditor_.setVisible(true);
    valueEditor_.grabKeyboardFocus();
    valueEditor_.selectAll();
    repaint();
}

void PartInspector::endTyping(bool apply) {
    // Hiding the editor takes its focus, which calls this again.
    if (typing_ < 0) return;
    const auto index = static_cast<std::size_t>(typing_);
    typing_ = -1;
    const auto text = valueEditor_.getText().replaceCharacter(',', '.').trim();
    valueEditor_.setVisible(false);
    if (apply && edit_ && index < pending_.size() && text.containsAnyOf("0123456789")) {
        const auto& field = edit_->fields[index];
        auto typed = text.getDoubleValue();
        // Typed in the viewer's unit: back to the field's own.
        if (field.quantity && units_ != nullptr) {
            const auto& unit = units_->preferences.of(*field.quantity);
            typed = (typed - unit.offset) / unit.scale;
        }
        pending_[index] = std::clamp(typed, field.minimum, field.maximum);
        setEditStatus({});
        updateEditButtons();
        sendEdit();
    }
    repaint();
    if (onDoneTyping) onDoneTyping();
}

void PartInspector::paint(juce::Graphics& g) {
    auto area = getLocalBounds().toFloat();
    g.setColour(colours::background.withAlpha(0.92F));
    g.fillRoundedRectangle(area, cornerRadius);
    g.setColour(colours::lineStrong);
    g.drawRoundedRectangle(area.reduced(0.5F), cornerRadius, 1.0F);

    const auto close = closeArea().toFloat().reduced(7.0F);
    g.setColour(colours::muted);
    g.drawLine({ close.getTopLeft(), close.getBottomRight() }, 1.4F);
    g.drawLine({ close.getTopRight(), close.getBottomLeft() }, 1.4F);

    auto content = getLocalBounds().reduced(12, 8);
    g.setColour(colours::text);
    g.setFont(uiFont(13.5F, true));
    g.drawText(title_, content.removeFromTop(18).withTrimmedRight(24), juce::Justification::centredLeft, true);
    g.setColour(colours::label);
    g.setFont(uiFont(11.5F));
    g.drawText(subtitle_, content.removeFromTop(16).withTrimmedRight(24), juce::Justification::centredLeft, true);
    content.removeFromTop(4);
    for (const auto& row : rows_) {
        auto line = content.removeFromTop(inspectorRowHeight);
        g.setColour(colours::muted);
        g.setFont(uiFont(12.0F));
        g.drawText(row.label, line, juce::Justification::centredLeft, true);
        g.setColour(colours::text);
        g.setFont(monoFont(11.5F, false));
        g.drawText(row.value, line, juce::Justification::centredRight, true);
    }
    if (scope_) paintScope(g, content.removeFromTop(inspectorScopeHeight).toFloat());
    if (edit_) paintEdit(g, content.removeFromBottom(editHeight()));
    if (note_.isNotEmpty()) {
        content.removeFromTop(6);
        noteLayout(note_, colours::label, static_cast<float>(content.getWidth())).draw(g, content.toFloat());
    }
}

void PartInspector::paintScope(juce::Graphics& g, juce::Rectangle<float> area) const {
    area.removeFromTop(6.0F);
    g.setFont(uiFont(11.0F));
    g.setColour(colours::muted);
    g.drawText(scope_->caption, area.removeFromTop(15.0F), juce::Justification::centredLeft, true);
    const auto ticks = area.removeFromBottom(14.0F);
    auto plot = area.reduced(0.0F, 3.0F);
    g.setColour(colours::well);
    g.fillRoundedRectangle(plot, 1.0F);
    g.setColour(colours::line);
    g.drawRoundedRectangle(plot, 1.0F, 1.0F);
    plot = plot.reduced(4.0F, 6.0F);

    const auto& kpa = scope_->kpa;
    float low = 0.0F, high = 0.0F;
    for (const auto value : kpa)
        if (std::isfinite(value)) {
            low = std::min(low, value);
            high = std::max(high, value);
        }
    // At least 1 kPa either side of ambient, so a quiet duct is not magnified.
    low = std::min(low, -1.0F);
    high = std::max(high, 1.0F);
    const auto yOf = [&](float value) { return plot.getBottom() - (value - low) / (high - low) * plot.getHeight(); };
    const auto bins = static_cast<float>(std::max<std::size_t>(1U, kpa.size()));
    const auto xOf = [&](std::size_t bin) { return plot.getX() + (static_cast<float>(bin) + 0.5F) / bins * plot.getWidth(); };

    // Ambient, and the crank revolutions.
    g.setColour(colours::lineStrong);
    g.drawHorizontalLine(juce::roundToInt(yOf(0.0F)), plot.getX(), plot.getRight());
    const auto revolutions = juce::roundToInt(scope_->cycleDegrees / 360.0);
    for (int r = 1; r < revolutions; ++r) {
        const auto x = plot.getX() + plot.getWidth() * static_cast<float>(r) / static_cast<float>(revolutions);
        g.drawVerticalLine(juce::roundToInt(x), plot.getY(), plot.getBottom());
    }
    juce::Path trace;
    bool open = false;
    for (std::size_t bin = 0; bin < kpa.size(); ++bin) {
        if (!std::isfinite(kpa[bin])) {
            open = false;
            continue;
        }
        const juce::Point<float> point { xOf(bin), yOf(kpa[bin]) };
        if (open) trace.lineTo(point);
        else trace.startNewSubPath(point);
        open = true;
    }
    g.setColour(colours::accentLight);
    g.strokePath(trace, juce::PathStrokeType(1.4F, juce::PathStrokeType::curved));
    if (scope_->latestBin >= 0 && static_cast<std::size_t>(scope_->latestBin) < kpa.size()) {
        const auto x = xOf(static_cast<std::size_t>(scope_->latestBin));
        g.setColour(colours::text.withAlpha(0.5F));
        g.drawVerticalLine(juce::roundToInt(x), plot.getY(), plot.getBottom());
    }
    g.setFont(monoFont(10.0F, false));
    g.setColour(colours::faint);
    const auto kpaText = [](float value) { return (value >= 0.0F ? "+" : "") + juce::String(value, 1) + " kPa"; };
    g.drawText(kpaText(high), plot.withHeight(12.0F), juce::Justification::topRight, false);
    g.drawText(kpaText(low), plot.withTrimmedTop(plot.getHeight() - 12.0F), juce::Justification::bottomRight, false);
    g.setFont(uiFont(10.5F));
    g.drawText(utf8("0°"), ticks, juce::Justification::centredLeft, false);
    g.drawText(utf8("crank angle"), ticks, juce::Justification::centred, false);
    g.drawText(juce::String(juce::roundToInt(scope_->cycleDegrees)) + utf8("°"), ticks,
               juce::Justification::centredRight, false);
}

// ------------------------------------------------------------------ viewport
namespace {
constexpr float fieldOfViewRadians = 32.0F * std::numbers::pi_v<float> / 180.0F;
constexpr std::array<int, 6> frameRateCaps { 30, 60, 120, 144, 240, 0 };
constexpr std::array<double, 4> playbackFactors { 1.0, 1.0 / 50.0, 1.0 / 250.0, 0.0 };
constexpr std::array<double, 3> simulationSpeeds { 0.25, 0.5, 1.0 };

[[nodiscard]] double wallSeconds() noexcept { return juce::Time::getMillisecondCounterHiRes() * 1.0e-3; }

/** The setting applies to the All layer; the Gas flow layer exists to show
    the gas, so it falls back to the steady strength instead of nothing. The
    other layers draw no waves. */
[[nodiscard]] ViewSettings::PressureWaves effectivePressureWaves(ViewSettings::PressureWaves setting,
                                                                 SceneLayerMode layer) noexcept {
    if (layer == SceneLayerMode::gasFlow && setting == ViewSettings::PressureWaves::hidden)
        return ViewSettings::PressureWaves::strength;
    if (layer != SceneLayerMode::all && layer != SceneLayerMode::gasFlow) return ViewSettings::PressureWaves::hidden;
    return setting;
}

[[nodiscard]] juce::Path settingsIcon() {
    // Three sliders.
    return juce::Drawable::parseSVGPath("M4 6h9M17 6h3M4 12h3M11 12h9M4 18h11M19 18h1"
                                        "M13 6a2 2 0 1 0 4 0a2 2 0 1 0 -4 0"
                                        "M7 12a2 2 0 1 0 4 0a2 2 0 1 0 -4 0"
                                        "M15 18a2 2 0 1 0 4 0a2 2 0 1 0 -4 0");
}

[[nodiscard]] render::Vec3 orbitEye(render::Vec3 target, float yaw, float pitch, float distance) noexcept {
    return target + render::Vec3 { std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw) }
        * distance;
}

[[nodiscard]] juce::String millimetres(const UnitFormat& unitFormat, double value) {
    if (unitFormat.preferences.of(units::Quantity::length).id != "mm")
        return unitFormat.text(units::Quantity::length, value);
    return juce::String(value, value < 100.0 ? 1 : 0) + " mm";
}

/** The standard atmosphere's pressure at `altitudeM`, and back. */
[[nodiscard]] double pressureKpaAtAltitude(double altitudeM) noexcept {
    return 101.325 * std::pow(1.0 - 2.25577e-5 * altitudeM, 5.25588);
}

[[nodiscard]] double altitudeForPressureKpa(double pressureKpa) noexcept {
    return (1.0 - std::pow(pressureKpa / 101.325, 1.0 / 5.25588)) / 2.25577e-5;
}

/** Moves `field` (and `highField`, the variable profile's, when given) of the
    engine's camshafts and of every bank's by `delta`. */
void shiftCamshafts(EngineConfig& config, double CamshaftConfig::*field, double CamshaftConfig::*highField,
                    double delta) {
    const auto shift = [&](CamshaftConfig& camshafts) {
        camshafts.*field += delta;
        if (highField != nullptr) camshafts.*highField += delta;
    };
    shift(config.camshafts);
    for (auto& bank : config.banks) shift(bank.camshafts);
}

[[nodiscard]] juce::String exhaustComponentName(ExhaustComponentType type) {
    switch (type) {
    case ExhaustComponentType::pipe: return "Pipe";
    case ExhaustComponentType::merge: return "Collector";
    case ExhaustComponentType::splitter: return "Splitter";
    case ExhaustComponentType::resonator: return "Resonator";
    case ExhaustComponentType::muffler: return "Muffler";
    case ExhaustComponentType::catalyst: return "Catalyst";
    case ExhaustComponentType::outlet: return "Outlet";
    case ExhaustComponentType::crossover: return "Crossover";
    }
    return "Component";
}
} // namespace

EngineViewport::EngineViewport(const DashboardModel& model) : model_(model), cutaway_(model) {
    safeThis_ = this;
    // Clicks orbit the camera; the keyboard stays with the main component.
    setWantsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);
    settings_.load();
    layers_.setOptionTooltip(0, utf8("Every layer"));
    layers_.setOptionTooltip(1, utf8("Combustion and valvetrain"));
    layers_.setOptionTooltip(2, utf8("Pistons, rods, crank and valves"));
    layers_.setOptionTooltip(3, utf8("Intake and exhaust flow, metal faded"));
    layers_.onChange = [this](int layer) {
        cutaway_.setLayer(layer);
        pushSettings();
    };
    views_.setOptionTooltip(0, utf8("Look along the crankshaft"));
    views_.setOptionTooltip(1, utf8("Look across the crankshaft"));
    views_.setOptionTooltip(2, utf8("Three-quarter view"));
    views_.setOptionTooltip(3, utf8("The whole exhaust and intake, laid out from the configuration"));
    views_.setOptionTooltip(4, utf8("The gearbox, from behind the engine (the 3/4 view when it has none)"));
    views_.setSelected(view_);
    views_.onChange = [this](int view) { applyView(view, true); };
    shading_.setOptionTooltip(0, utf8("See-through block and heads"));
    shading_.setOptionTooltip(1, utf8("Opaque block and heads"));
    shading_.onChange = [this](int) { pushSettings(); };
    speed_.setOptionTooltip(0, utf8("Simulate four times slower: the engine and its sound slow down"));
    speed_.setOptionTooltip(1, utf8("Simulate twice slower: the engine and its sound slow down"));
    speed_.setOptionTooltip(2, utf8("Simulate in real time"));
    speed_.onChange = [this](int index) {
        if (index >= 0 && onTimeScaleRequested) onTimeScaleRequested(simulationSpeeds[static_cast<std::size_t>(index)]);
    };
    speed_.setSelected(2);
    playback_.setOptionTooltip(0, utf8("The picture follows the simulation"));
    playback_.setOptionTooltip(1, utf8("Stroboscope: the picture turns fifty times slower; the engine and its sound "
                                       "do not change"));
    playback_.setOptionTooltip(2, utf8("Stroboscope: the picture turns 250 times slower; the engine and its sound "
                                       "do not change"));
    playback_.setOptionTooltip(3, utf8("Stroboscope: the picture holds the crank where it is; the engine keeps "
                                       "running"));
    playback_.onChange = [this](int) { pushSettings(); };
    settingsButton_.setIcon(settingsIcon());
    settingsButton_.setTooltip(utf8("Renderer, frame rate, VSync, motion blur, anti-aliasing"));
    settingsButton_.onClick = [this] { showSettingsMenu(); };
    cycle_.phaseOf = [this](std::size_t cylinder) {
        const auto angle = context_.getTargetComponent() != nullptr ? displayedAngle_.load()
                                                                    : model_.state.crankAngleDegrees;
        if (scene_ && cylinder < scene_->cylinderCount()) return scene_->cyclePhaseDegrees(cylinder, angle);
        return 0.0;
    };
    cycle_.setInterceptsMouseClicks(false, false);
    legend_.setInterceptsMouseClicks(false, false);
    inspector_.onClose = [this] { setSelectedPart(-1); };
    inspector_.setUnits(&model_.units);
    inspector_.onApplyEdit = [this](const std::vector<double>& values) { applyEdit(values); };
    inspector_.onChoice = [this](int index) { applyPartChoice(index); };
    inspector_.onSecondChoice = [this](int index) { applyPartChoice(index, true); };
    inspector_.onDoneTyping = [this] { if (onClaimKeyboard) onClaimKeyboard(); };
    inspector_.onHeightChanged = [this] { layoutInspector(); };
    // A gearbox of 16 gears (or a million) is taller than the view: its
    // last ratios scroll into reach instead of hanging below the window.
    inspectorScroll_.setViewedComponent(&inspector_, false);
    inspectorScroll_.setScrollBarsShown(true, false);
    inspectorScroll_.setScrollBarThickness(inspectorScrollBarWidth);
    // A click in the panel must not take the keys from the engine (a
    // juce::Viewport wants the focus, and its arrows would scroll).
    inspectorScroll_.setWantsKeyboardFocus(false);
    // setViewedComponent shows it; it waits for a part.
    inspector_.setVisible(false);

    addChildComponent(cutaway_);
    addChildComponent(legend_);
    addChildComponent(inspectorScroll_);
    for (auto* overlay : std::initializer_list<juce::Component*> { &layers_, &views_, &shading_, &speed_,
                                                                   &playback_, &settingsButton_, &cycle_ })
        addAndMakeVisible(overlay);

    context_.setRenderer(this);
    context_.setOpenGLVersionRequired(juce::OpenGLContext::openGL3_2);
    context_.setComponentPaintingEnabled(true);
    context_.setContinuousRepainting(false);
    pushSettings();
    applyRenderer();
}

EngineViewport::~EngineViewport() {
    stopPacing();
    context_.detach();
}

void EngineViewport::setWheelModifierCheck(std::function<bool()> check) {
    cutaway_.wheelModifierActive = check;
    wheelModifierActive_ = std::move(check);
}

void EngineViewport::setGasFieldSource(std::function<bool(double, GasFieldSnapshot&)> source) {
    gasFieldSource_ = std::move(source);
}

void EngineViewport::setGasProbeSource(std::function<bool(std::int32_t, std::uint8_t, GasProbeTrace&)> source) {
    gasProbeSource_ = std::move(source);
}

void EngineViewport::setConfigEditor(std::function<bool(const EngineConfig&)> editor) {
    configEditor_ = std::move(editor);
}

void EngineViewport::setCylinderEditor(std::function<bool(const EngineConfig&)> editor) {
    cylinderEditor_ = std::move(editor);
}

void EngineViewport::applyEdit(const std::vector<double>& values) {
    if (!scene_ || selectedPart_ < 0 || values.empty()) return;
    // Every edit has its own field count; a pair below is a length and a
    // diameter, a bore and a stroke...
    const auto first = values[0];
    const auto second = values.size() > 1 ? values[1] : values[0];
    const auto role = scene_->identify(static_cast<std::uint16_t>(selectedPart_)).role;
    const auto identity = scene_->identify(static_cast<std::uint16_t>(selectedPart_));
    if (role == render::PartRole::duct && identity.duct >= 0
        && scene_->ducts()[static_cast<std::size_t>(identity.duct)].kind == render::DuctKind::exhaustComponent)
        applyExhaustEdit(first, second);
    else if (role == render::PartRole::liner || role == render::PartRole::piston)
        applyCylinderEdit(values);
    else if (role == render::PartRole::rod && !partEditor_)
        applyRodEdit(first);
    else if (partEditor_ && (role == render::PartRole::head || role == render::PartRole::rod
                             || role == render::PartRole::intakeValve
                             || role == render::PartRole::exhaustValve))
        applyCamshaftEdit(values);
    else if (partEditor_)
        applyPartEdit(values);
}

void EngineViewport::applyCamshaftEdit(const std::vector<double>& values) {
    if (!scene_ || !cylinderEditor_ || !partEditor_ || selectedPart_ < 0) return;
    auto edited = editableConfig();
    sendCylinderEdit(edited, partEditor_(edited, values));
}

void EngineViewport::applyPartEdit(const std::vector<double>& values) {
    if (!scene_ || !configEditor_ || !partEditor_ || selectedPart_ < 0) return;
    auto edited = editableConfig();
    partEditSelects_.reset();
    if (const auto error = partEditor_(edited, values); !error.empty()) {
        inspector_.setEditStatus(juce::String::fromUTF8(error.c_str()));
        return;
    }
    if (const auto invalid = validateEngineConfig(edited)) {
        inspector_.setEditStatus(juce::String::fromUTF8(invalid->c_str()));
        return;
    }
    // The part keeps its index: these edits resize, they add nothing; one
    // that adds parts names the role to select again.
    reselect_ = partEditSelects_ ? Reselect { 0, 0, -1, partEditSelects_ } : Reselect { 0, 0, selectedPart_ };
    if (!configEditor_(edited)) {
        reselect_.reset();
        inspector_.setEditStatus("The engine did not take the edit.");
    }
}

void EngineViewport::applyPartChoice(int index, bool second) {
    const auto& choose = second ? partSecondChoice_ : partChoice_;
    if (!scene_ || !configEditor_ || !choose || selectedPart_ < 0) return;
    auto edited = editableConfig();
    // A choice that cannot be made says why by throwing.
    try {
        choose(edited, index);
    } catch (const std::exception& refused) {
        inspector_.setEditStatus(juce::String::fromUTF8(refused.what()));
        return;
    }
    if (const auto invalid = validateEngineConfig(edited)) {
        inspector_.setEditStatus(juce::String::fromUTF8(invalid->c_str()));
        return;
    }
    reselect_ = partChoiceSelects_ ? Reselect { 0, 0, -1, partChoiceSelects_ } : Reselect { 0, 0, selectedPart_ };
    if (partChoiceDeselects_) reselect_.reset();
    if (!configEditor_(edited)) {
        reselect_.reset();
        inspector_.setEditStatus("The engine did not take the edit.");
    }
}

void EngineViewport::applyCylinderEdit(const std::vector<double>& values) {
    if (!scene_ || !cylinderEditor_ || selectedPart_ < 0 || values.empty()) return;
    auto edited = editableConfig();
    // The ratio alone when the cylinders are not one size (cylinderEdit).
    const auto ratio = values.back();
    // Only what was edited: a chamber-geometry engine's ratio follows its
    // bore and stroke, and the field still holds the ratio from before.
    std::string error;
    if (const auto size = cylinderSize(edited);
        size && values.size() >= 3U && (values[0] != size->boreMm || values[1] != size->strokeMm))
        error = resizeCylinders(edited, values[0], values[1]);
    if (error.empty() && ratio != scene_->config().cylinders.front().compressionRatio)
        error = setCompressionRatio(edited, ratio);
    sendCylinderEdit(edited, error);
}

void EngineViewport::applyRodEdit(double rodMm) {
    if (!scene_ || !cylinderEditor_ || selectedPart_ < 0) return;
    auto edited = editableConfig();
    const auto error = resizeConnectingRods(edited, rodMm);
    sendCylinderEdit(edited, error);
}

void EngineViewport::sendCylinderEdit(const EngineConfig& edited, const std::string& error) {
    if (!error.empty()) {
        inspector_.setEditStatus(juce::String::fromUTF8(error.c_str()));
        return;
    }
    if (const auto invalid = validateEngineConfig(edited)) {
        inspector_.setEditStatus(juce::String::fromUTF8(invalid->c_str()));
        return;
    }
    reselect_ = Reselect { 0, 0, selectedPart_ };
    if (!cylinderEditor_(edited)) {
        reselect_.reset();
        inspector_.setEditStatus("The engine did not take the edit.");
    }
}

void EngineViewport::applyExhaustEdit(double lengthMm, double diameterMm) {
    if (!scene_ || !configEditor_ || selectedPart_ < 0) return;
    const auto identity = scene_->identify(static_cast<std::uint16_t>(selectedPart_));
    if (identity.role != render::PartRole::duct) return;
    // A copy: applying the edit replaces the scene.
    const auto duct = scene_->ducts()[static_cast<std::size_t>(identity.duct)];
    auto edited = editableConfig();
    if (const auto error = resizeExhaustComponent(edited, duct.pathId, duct.elementId, lengthMm, diameterMm);
        !error.empty()) {
        inspector_.setEditStatus(juce::String::fromUTF8(error.c_str()));
        return;
    }
    if (const auto invalid = validateEngineConfig(edited)) {
        inspector_.setEditStatus(juce::String::fromUTF8(invalid->c_str()));
        return;
    }
    reselect_ = Reselect { duct.pathId, duct.elementId };
    if (!configEditor_(edited)) {
        reselect_.reset();
        inspector_.setEditStatus("The engine did not take the edit.");
    }
}

namespace {
/** Shown before the view's hints while a loaded engine's scene is built. */
[[nodiscard]] juce::String buildingPrefix() { return juce::String::fromUTF8("building the 3-D view\xe2\x80\xa6  \xc2\xb7  "); }
} // namespace

void EngineViewport::setEngine(const EngineConfig& config) {
    // Nothing of the engine before is drawn, inspected or edited while this
    // one's scene is built: an edit there would apply that engine's config.
    reselect_.reset();
    keepCamera_ = false;
    latestConfig_ = config;
    buildingSinceWall_ = wallSeconds();
    showScene(nullptr, config);
    scenes_.request(config);
    if (!infoText_.startsWith(buildingPrefix())) infoText_ = buildingPrefix() + infoText_;
    repaint(infoArea());
}

void EngineViewport::setEditedEngine(const EngineConfig& config) {
    // Another valve diameter restarts the engine, and threw the camera and
    // the drawn engine away with it (owner 2026-12-23).
    const auto sameEngine = scene_ && scene_->config().cycle == config.cycle
        && scene_->config().layout == config.layout
        && scene_->config().banks.size() == config.banks.size()
        && scene_->config().cylinders.size() == config.cylinders.size();
    if (!sameEngine) {
        setEngine(config);
        return;
    }
    updateEngine(config);
    // The new runtime's exhaust network may be cut otherwise.
    gasField_ = {};
    gasFieldBinding_.clear();
    const std::lock_guard lock(sharedMutex_);
    shared_.gasField.reset();
}

void EngineViewport::updateEngine(const EngineConfig& config) {
    // While another engine's first scene is awaited there is no camera to keep.
    keepCamera_ = scene_ != nullptr;
    latestConfig_ = config;
    scenes_.request(config);
}

EngineConfig EngineViewport::editableConfig() const {
    return scenes_.pending() && latestConfig_ ? *latestConfig_ : scene_->config();
}

juce::Rectangle<int> EngineViewport::buildingArea() const {
    return getLocalBounds().withSizeKeepingCentre(std::min(getWidth(), 440), 84);
}

void EngineViewport::takeBuiltScene() {
    auto built = scenes_.take();
    if (!built) return;
    showScene(std::move(built->scene), built->config);
    repaint(buildingArea());
    if (infoText_.startsWith(buildingPrefix())) {
        infoText_ = infoText_.fromFirstOccurrenceOf(buildingPrefix(), false, false);
        repaint(infoArea());
    }
}

void EngineViewport::showScene(std::shared_ptr<const render::EngineModel3D> scene, const EngineConfig& config) {
    // After an edit made here, the camera stays and the part stays selected.
    const auto reselect = std::exchange(reselect_, std::nullopt);
    scene_ = std::move(scene);
    if (scene_) listenerFrame_ = render::ListenerFrame::of(*scene_);
    soundSources_ = scene_ ? listenerFrame_.sources(*scene_) : AcousticSourcePlacements {};
    ++soundSourcesVersion_;
    const auto& authored = config.acousticObserver;
    const auto spacing = std::hypot(authored.rightMicrophoneM.x - authored.leftMicrophoneM.x,
                                    authored.rightMicrophoneM.y - authored.leftMicrophoneM.y,
                                    authored.rightMicrophoneM.z - authored.leftMicrophoneM.z);
    microphoneSpacingM_ = std::isfinite(spacing) && spacing > 0.01 && spacing < 2.0 ? spacing : 0.36;
    // A rotary's rows are its rotors' faces, three a rotor in the order the
    // file lists them: named as the exhaust designer names them ("Rotor 1,
    // face 2"), shortened to fit the row.
    std::vector<juce::String> labels;
    for (std::size_t index = 0; index < config.cylinders.size(); ++index)
        labels.push_back(config.cycle == EngineCycle::rotary
            ? "R" + juce::String(static_cast<int>(index / 3) + 1) + " F" + juce::String(static_cast<int>(index % 3) + 1)
            : "C" + juce::String(config.cylinders[index].id));
    cycle_.setCylinders(std::move(labels), config.cycle);
    {
        const std::lock_guard lock(sharedMutex_);
        shared_.model = scene_;
        shared_.modelRevision = ++modelRevision_;
        shared_.gasField.reset();
        shared_.selectedPart = -1;
        if (scene_ && !reselect && !keepCamera_) {
            shared_.goal = presetOrbit(view_);
            shared_.smoothingSeconds = 0.0F;
        }
    }
    gasField_ = {};
    gasFieldBinding_.clear();
    selectedPart_ = -1;
    showInspector(false);
    pressureScalePa_ = 0.0F;
    // A context that has not drawn yet gets its grace from now: a large
    // engine's scene (a V16 two-stroke's sixteen chambers route for ~12 s)
    // holds the message thread, which is no sign of a missing OpenGL 3.2.
    if (framesRendered_.load() == 0) attachedAt_ = wallSeconds();
    resized();
    cutaway_.repaint();
    if (reselect && scene_ && reselect->role) {
        for (std::size_t part = 0; part < scene_->parts().size(); ++part)
            if (scene_->identify(static_cast<std::uint16_t>(part)).role == *reselect->role) {
                setSelectedPart(static_cast<int>(part));
                break;
            }
    } else if (reselect && scene_ && reselect->part >= 0) {
        if (reselect->part < static_cast<int>(scene_->parts().size())) setSelectedPart(reselect->part);
    } else if (reselect && scene_)
        for (const auto& duct : scene_->ducts())
            if (duct.kind == render::DuctKind::exhaustComponent && duct.pathId == reselect->pathId
                && duct.elementId == reselect->elementId) {
                setSelectedPart(static_cast<int>(duct.part));
                break;
            }
}

void EngineViewport::forceCutaway() {
    forcedCutaway_ = true;
    applyRenderer();
}

juce::String EngineViewport::rendererStatus() const {
    if (context_.getTargetComponent() != nullptr) return framesRendered_.load() > 0 ? "3d" : "3d, nothing drawn yet";
    const std::lock_guard lock(sharedMutex_);
    return glError_.isEmpty() ? juce::String("2d") : "2d: " + glError_.upToFirstOccurrenceOf("\n", false, false);
}

juce::String EngineViewport::graphicsCard() const {
    const std::lock_guard lock(sharedMutex_);
    return graphicsCard_;
}

void EngineViewport::stepLayer(int delta) {
    layers_.setSelected(std::clamp(layers_.selected() + delta, 0, 3), juce::sendNotificationSync);
}

void EngineViewport::setXray(bool xray) { shading_.setSelected(xray ? 0 : 1, juce::sendNotificationSync); }

void EngineViewport::setShadows(bool shadows) {
    settings_.shadows = shadows;
    pushSettings();
}

void EngineViewport::pushSettings() {
    const std::lock_guard lock(sharedMutex_);
    shared_.layer = static_cast<SceneLayerMode>(std::clamp(layers_.selected(), 0, 3));
    shared_.pressureWaves = settings_.pressureWaves;
    shared_.xray = shading_.selected() == 0;
    shared_.playbackFactor = playbackFactors[static_cast<std::size_t>(std::clamp(playback_.selected(), 0, 3))];
    shared_.motionBlur = settings_.motionBlur;
    shared_.antiAliasing = settings_.antiAliasing;
    shared_.shadows = settings_.shadows;
    shared_.vsync = settings_.vsync;
}

void EngineViewport::refuseDriverForTest() {
    const auto shortfall = graphicsShortfall(true);
    {
        const std::lock_guard lock(sharedMutex_);
        glError_ = shortfall;
    }
    glFailed_ = shortfall.isNotEmpty();
    applyRenderer();
}

void EngineViewport::applyRenderer() {
    if (settings_.renderer3d && !forcedCutaway_ && !std::exchange(graphicsChecked_, true)) {
        if (const auto shortfall = graphicsShortfall(); shortfall.isNotEmpty()) {
            const std::lock_guard lock(sharedMutex_);
            glError_ = shortfall;
            glFailed_ = true;
        }
    }
    const auto use3d = settings_.renderer3d && !glFailed_ && !forcedCutaway_;
    if (use3d) {
        if (context_.getTargetComponent() == nullptr) {
            framesRendered_ = 0;
            initialiseFailed_ = false;
            attachedAt_ = wallSeconds();
            context_.attachTo(*this);
            ui::markNativeView(*this, true);
        }
        cutaway_.setVisible(false);
        startPacing();
    } else {
        stopPacing();
        if (context_.getTargetComponent() != nullptr) context_.detach();
        ui::markNativeView(*this, false);
        cutaway_.setVisible(true);
    }
    updateOverlayVisibility();
    lastFpsWall_ = 0.0;
    repaint();
}

void EngineViewport::updateOverlayVisibility() {
    const auto use3d = context_.getTargetComponent() != nullptr;
    views_.setVisible(use3d);
    shading_.setVisible(use3d);
    playback_.setVisible(use3d);
    speed_.setVisible(use3d);
    updateLegend();
    if (!use3d) setSelectedPart(-1);
}

void EngineViewport::updateLegend() {
    const auto layer = static_cast<SceneLayerMode>(std::clamp(layers_.selected(), 0, 3));
    const auto waves = effectivePressureWaves(settings_.pressureWaves, layer);
    const auto show = context_.getTargetComponent() != nullptr && pressureScalePa_.load() > 0.0F
        && waves != ViewSettings::PressureWaves::hidden;
    legend_.setStrength(waves == ViewSettings::PressureWaves::strength);
    legend_.setScale(pressureScalePa_.load());
    if (show != legend_.isVisible()) {
        legend_.setVisible(show);
        repaint(infoArea().getUnion(infoArea().withY(getHeight() - 30)));
    }
}

void EngineViewport::startPacing() {
    const auto cap = settings_.frameRateCap;
    context_.setContinuousRepainting(cap == 0);
    if (cap == 0) {
        stopPacing();
        return;
    }
    pacerPeriodMicroseconds_ = 1'000'000 / cap;
    if (pacer_.joinable()) return;
    {
        const std::lock_guard lock(pacerMutex_);
        pacerStop_ = false;
    }
    pacer_ = std::thread([this] { pacingLoop(); });
}

void EngineViewport::visibilityChanged() {
    if (!isVisible()) {
        // Before JUCE detaches the context (it hears of this after): the
        // pacing thread calls it.
        stopPacing();
        return;
    }
    // The five seconds a context has to draw its first frame start now.
    attachedAt_ = wallSeconds();
    resumePacing_ = true;
}

void EngineViewport::stopPacing() {
    {
        const std::lock_guard lock(pacerMutex_);
        pacerStop_ = true;
    }
    pacerWake_.notify_all();
    if (pacer_.joinable()) pacer_.join();
}

void EngineViewport::pacingLoop() {
    using clock = std::chrono::steady_clock;
    auto next = clock::now();
    auto lastOverlay = next;
    std::unique_lock lock(pacerMutex_);
    while (!pacerStop_) {
        const auto period = std::chrono::microseconds(pacerPeriodMicroseconds_.load());
        next += period;
        // After a stall, restart the cadence instead of firing a burst.
        if (const auto now = clock::now(); next < now - std::chrono::milliseconds(50)) next = now;
        if (pacerWake_.wait_until(lock, next, [this] { return pacerStop_; })) break;
        // Repainting an overlay renders a frame by itself. Doing it on a tick,
        // instead of from the 30 Hz timer, keeps one frame per tick and an
        // even cadence.
        if (clock::now() - lastOverlay >= std::chrono::milliseconds(33) - period / 2) {
            lastOverlay = clock::now();
            juce::MessageManager::callAsync([safe = safeThis_] {
                if (safe == nullptr) return;
                if (safe->cycle_.isVisible()) safe->cycle_.repaint();
                else safe->context_.triggerRepaint();
            });
        } else {
            context_.triggerRepaint();
        }
    }
}

EngineViewport::Orbit EngineViewport::presetOrbit(int view) const {
    if (!scene_) return {};
    view = std::clamp(view, 0, 4);
    if (const auto& box = scene_->gearbox(); view == 4 && box.placed && box.casePart != box.none) {
        // From the flywheel end and the side the case reaches out to, clear of
        // the block in front of it.
        render::Vec3 low { 1.0e9F, 1.0e9F, 1.0e9F }, high { -1.0e9F, -1.0e9F, -1.0e9F };
        for (const auto& vertex : scene_->parts()[box.casePart].mesh.vertices) {
            low = { std::min(low.x, vertex.position.x), std::min(low.y, vertex.position.y), std::min(low.z, vertex.position.z) };
            high = { std::max(high.x, vertex.position.x), std::max(high.y, vertex.position.y), std::max(high.z, vertex.position.z) };
        }
        const auto side = box.outputAxis.x < box.inputAxis.x ? -1.0F : 1.0F;
        const auto direction = render::normalise(render::Vec3 { side, 0.55F, 0.75F });
        Orbit orbit;
        orbit.target = (low + high) * 0.5F;
        orbit.pitch = std::asin(direction.y);
        orbit.yaw = std::atan2(direction.x, direction.z);
        orbit.distance = 0.5F * length(high - low) / std::sin(0.5F * fieldOfViewRadians) * 1.25F;
        return orbit;
    }
    if (view == 4) view = 2;
    // Front looks at the crank nose (the flywheel is at +Z); the 3/4 view is
    // from the nose side too, so the exhaust runs away from the camera.
    static constexpr std::array<render::Vec3, 3> directions { render::Vec3 { -0.02F, 0.18F, -1.0F },
                                                              render::Vec3 { 1.0F, 0.18F, 0.02F },
                                                              render::Vec3 { 1.05F, 0.55F, -0.85F } };
    auto direction = view < 3 ? directions[static_cast<std::size_t>(view)] : render::Vec3 {};
    if (view == 3) {
        // The whole exhaust and intake, from the side the exhaust runs on.
        float sum = 0.0F;
        std::size_t count = 0;
        for (const auto& duct : scene_->ducts()) {
            if (duct.kind != render::DuctKind::exhaustComponent) continue;
            for (const auto& point : duct.centreline) sum += point.x;
            count += duct.centreline.size();
        }
        const auto side = count > 0 && sum / static_cast<float>(count) < scene_->bounds().centre().x - 1.0F ? -1.0F : 1.0F;
        direction = { side, 0.5F, 0.3F };
    }
    direction = render::normalise(direction);
    const auto& bounds = view == 3 ? scene_->exhaustViewBounds() : scene_->bounds();
    Orbit orbit;
    orbit.target = bounds.centre();
    orbit.pitch = std::asin(direction.y);
    orbit.yaw = std::atan2(direction.x, direction.z);
    orbit.distance = 0.5F * bounds.diagonal() / std::sin(0.5F * fieldOfViewRadians) * (view == 3 ? 0.8F : 0.9F);
    return orbit;
}

EngineViewport::Orbit EngineViewport::goal() const {
    const std::lock_guard lock(sharedMutex_);
    return shared_.goal;
}

void EngineViewport::setGoal(const Orbit& orbit, float smoothingSeconds) {
    const std::lock_guard lock(sharedMutex_);
    shared_.goal = orbit;
    shared_.smoothingSeconds = smoothingSeconds;
}

void EngineViewport::showView(int view) {
    views_.setSelected(view, juce::sendNotificationSync);
}

void EngineViewport::applyView(int view, bool animate) {
    view_ = std::clamp(view, 0, 4);
    if (!scene_) return;
    auto orbit = presetOrbit(view_);
    // Turn the short way round.
    const auto current = goal().yaw;
    constexpr auto twoPi = 2.0F * std::numbers::pi_v<float>;
    orbit.yaw += twoPi * std::round((current - orbit.yaw) / twoPi);
    setGoal(orbit, animate ? 0.22F : 0.0F);
}

void EngineViewport::mouseDown(const juce::MouseEvent& event) {
    // A field being typed in (a run name...) lets the keys go back to the
    // engine.
    if (onClaimKeyboard) onClaimKeyboard();
    dragStart_ = event.position;
    dragged_ = false;
    dragStartOrbit_ = goal();
    panning_ = event.mods.isRightButtonDown() || event.mods.isMiddleButtonDown();
}

void EngineViewport::mouseDrag(const juce::MouseEvent& event) {
    if (!scene_) return;
    const auto delta = event.position - dragStart_;
    if (delta.getDistanceFromOrigin() > 4.0F) dragged_ = true;
    if (!dragged_) return;
    auto orbit = dragStartOrbit_;
    if (panning_) {
        const auto forward = -render::normalise(orbitEye({}, orbit.yaw, orbit.pitch, 1.0F));
        const auto right = render::normalise(render::cross(forward, { 0.0F, 1.0F, 0.0F }));
        const auto up = render::cross(right, forward);
        const auto worldPerPixel = 2.0F * orbit.distance * std::tan(0.5F * fieldOfViewRadians)
            / static_cast<float>(std::max(1, getHeight()));
        orbit.target = orbit.target - right * (delta.x * worldPerPixel) + up * (delta.y * worldPerPixel);
    } else {
        orbit.yaw -= delta.x * 0.008F;
        orbit.pitch = std::clamp(orbit.pitch + delta.y * 0.008F, -1.45F, 1.45F);
    }
    setGoal(orbit, 0.06F);
}

void EngineViewport::mouseUp(const juce::MouseEvent& event) {
    // A click without a drag selects the part under the pointer.
    if (!dragged_ && !panning_ && event.mods.isLeftButtonDown() && context_.getTargetComponent() != nullptr)
        selectPartAt(event.position);
    panning_ = false;
}

void EngineViewport::selectPartAt(juce::Point<float> position) {
    if (!scene_ || getWidth() <= 0 || getHeight() <= 0) return;
    const auto orbit = goal();
    const auto eye = orbitEye(orbit.target, orbit.yaw, orbit.pitch, orbit.distance);
    const auto forward = render::normalise(orbit.target - eye);
    const auto right = render::normalise(render::cross(forward, { 0.0F, 1.0F, 0.0F }));
    const auto up = render::cross(right, forward);
    const auto halfHeight = std::tan(0.5F * fieldOfViewRadians);
    const auto aspect = static_cast<float>(getWidth()) / static_cast<float>(getHeight());
    const auto x = 2.0F * position.x / static_cast<float>(getWidth()) - 1.0F;
    const auto y = 1.0F - 2.0F * position.y / static_cast<float>(getHeight());
    const auto direction = render::normalise(forward + right * (x * halfHeight * aspect) + up * (y * halfHeight));

    render::ScenePoseInput pose;
    {
        const std::lock_guard lock(sharedMutex_);
        pose = shared_.pose;
    }
    pose.crankAngleDegrees = displayedAngle_.load();
    std::vector<render::SceneInstance> instances;
    scene_->pose(pose, instances);
    const auto layer = static_cast<SceneLayerMode>(std::clamp(layers_.selected(), 0, 3));
    const auto xray = shading_.selected() == 0;
    const auto hit = render::pickPart(*scene_, instances, eye, direction, [this, layer, xray](std::uint16_t part) {
        return scenePartPickable(scene_->parts()[part], layer, xray);
    });
    // The oscilloscope probes the duct where the click landed.
    probeStation_ = 0.5F;
    if (hit) {
        const auto point = eye + direction * hit->distance;
        for (const auto& duct : scene_->ducts()) {
            if (duct.part != hit->part || duct.centreline.size() < 2U) continue;
            float walked = 0.0F, at = 0.0F, nearest = std::numeric_limits<float>::max();
            for (std::size_t i = 0; i < duct.centreline.size(); ++i) {
                if (i > 0) walked += render::length(duct.centreline[i] - duct.centreline[i - 1U]);
                const auto distance = render::length(duct.centreline[i] - point);
                if (distance < nearest) {
                    nearest = distance;
                    at = walked;
                }
            }
            probeStation_ = walked > 0.0F ? at / walked : 0.5F;
        }
    }
    setSelectedPart(hit ? static_cast<int>(hit->part) : -1);
}

bool EngineViewport::showInjectors() {
    if (!scene_) return false;
    const auto part = scene_->injectorPart(0);
    if (part >= scene_->parts().size()) return false;
    const auto layer = static_cast<SceneLayerMode>(std::clamp(layers_.selected(), 0, 3));
    if (!scenePartPickable(scene_->parts()[part], layer, shading_.selected() == 0))
        layers_.setSelected(0, juce::sendNotificationSync);
    setSelectedPart(static_cast<int>(part));
    return true;
}

bool EngineViewport::showFuel() {
    if (!scene_) return false;
    const auto part = scene_->flamePart(0);
    if (part >= scene_->parts().size()) return false;
    const auto layer = static_cast<SceneLayerMode>(std::clamp(layers_.selected(), 0, 3));
    if (!scenePartPickable(scene_->parts()[part], layer, shading_.selected() == 0))
        layers_.setSelected(0, juce::sendNotificationSync);
    setSelectedPart(static_cast<int>(part));
    return true;
}

bool EngineViewport::showPart(render::PartRole role) {
    if (!scene_) return false;
    for (std::size_t part = 0; part < scene_->parts().size(); ++part) {
        if (scene_->identify(static_cast<std::uint16_t>(part)).role != role) continue;
        setSelectedPart(static_cast<int>(part));
        return true;
    }
    return false;
}

void EngineViewport::setSelectedPart(int part) {
    // Another part reads from its top; the same one keeps its place.
    if (part != selectedPart_) inspectorScroll_.setViewPosition(0, 0);
    selectedPart_ = part;
    gasProbe_ = {};
    inspector_.setScope(std::nullopt);
    {
        const std::lock_guard lock(sharedMutex_);
        shared_.selectedPart = part;
    }
    updateInspector();
    showInspector(part >= 0);
    resized();
}

void EngineViewport::showInspector(bool shown) {
    inspector_.setVisible(shown);
    inspectorScroll_.setVisible(shown);
}

void EngineViewport::layoutInspector() {
    // From under the toolbar down to the playback row.
    constexpr auto top = 12 + 32 + 10;
    const auto room = std::max(inspectorRowHeight * 4, playback_.getY() - 10 - top);
    const auto height = inspector_.idealHeight();
    const auto scrolls = height > room;
    const auto bar = scrolls ? inspectorScrollBarWidth : 0;
    if (inspector_.getWidth() != inspectorWidth || inspector_.getHeight() != height)
        inspector_.setSize(inspectorWidth, height);
    // The bar sits to the right of the panel, which keeps its width (its
    // notes wrap to it).
    inspectorScroll_.setBounds(getWidth() - 12 - inspectorWidth - bar, top, inspectorWidth + bar,
                               std::min(height, room));
}

void EngineViewport::updateInspector() {
    if (!scene_ || selectedPart_ < 0 || selectedPart_ >= static_cast<int>(scene_->parts().size())) return;
    const auto& config = scene_->config();
    const auto& state = model_.state;
    const auto identity = scene_->identify(static_cast<std::uint16_t>(selectedPart_));
    const auto cylinderIndex = identity.cylinder >= 0 ? static_cast<std::size_t>(identity.cylinder) : 0U;
    const auto* cylinder = identity.cylinder >= 0 && cylinderIndex < config.cylinders.size()
        ? &config.cylinders[cylinderIndex] : nullptr;
    const auto* live = identity.cylinder >= 0 && cylinderIndex < state.cylinderStateCount
        ? &state.cylinderStates[cylinderIndex] : nullptr;
    const auto cylinderName = cylinder != nullptr ? "Cylinder " + juce::String(cylinder->id) : juce::String();
    juce::String title;
    juce::String subtitle = cylinderName;
    juce::String note;
    std::optional<PartInspector::Edit> edit;
    partEditor_ = {};
    partChoice_ = {};
    partSecondChoice_ = {};
    partChoiceSelects_.reset();
    partEditSelects_.reset();
    partChoiceDeselects_ = false;
    std::vector<PartInspector::Row> rows;
    const auto add = [&rows](juce::String label, juce::String value) { rows.push_back({ std::move(label), std::move(value) }); };
    // Bore and stroke are one engine-wide edit, offered on any cylinder.
    const auto cylinderEdit = [this, &config]() -> std::optional<PartInspector::Edit> {
        const auto size = cylinderSize(config);
        if (!cylinderEditor_ || config.cylinders.empty()) return std::nullopt;
        PartInspector::Edit result;
        result.key = std::uint64_t { 1 } << 63U;
        // Cylinders of different sizes are resized one design at a time; the
        // ratio is still one engine-wide value.
        if (size) {
            result.length("Bore", size->boreMm, 1.0, 0.1, minimumBoreStrokeMm, maximumBoreStrokeMm);
            result.length("Stroke", size->strokeMm, 1.0, 0.1, minimumBoreStrokeMm, maximumBoreStrokeMm);
        } else {
            result.key |= 1U;
        }
        result.value("Compression ratio", config.cylinders.front().compressionRatio, utf8(" : 1"), 1, 0.5, 0.1,
                     minimumCompressionRatio, maximumCompressionRatio);
        result.note = size ? "Every cylinder changes, each crank throw at its gas-exchange TDC. A new bore or stroke "
                             "keeps the compression ratio; a higher ratio gives more torque, and knocks sooner."
                           : "Every cylinder takes the ratio: a higher one gives more torque, and knocks sooner. The "
                             "cylinders are not all one size, so bore and stroke are not offered here.";
        return result;
    };
    // A two-stroke's timing is where its ports' top edges sit: a new engine
    // (the restart), every cylinder alike.
    const auto portTimingEdit = [&config]() {
        const auto& ports = config.twoStroke;
        PartInspector::Edit result;
        result.key = std::uint64_t { 11 } << 60U;
        result.heading = "PORT TIMING";
        result.value("Exhaust opens", ports.exhaustPortOpenDegrees, utf8("\xc2\xb0 ATDC"), 0, 2.0, 0.5, 60.0, 120.0);
        result.value("Transfers open", ports.transferPortOpenDegrees, utf8("\xc2\xb0 ATDC"), 0, 2.0, 0.5, 64.0, 150.0);
        result.restarts = true;
        result.note = "Degrees after TDC where the piston uncovers each port; every cylinder changes. A higher "
                      "exhaust port (fewer degrees) gives a longer blowdown and a peakier engine. The transfers open "
                      "at least 4 deg after the exhaust. The engine restarts to take them.";
        return result;
    };
    // The first two values are the exhaust's and the transfers' opening; a
    // power valve keeps how far it lowers the port.
    const auto portTimingEditor = []() {
        return [](EngineConfig& edited, const std::vector<double>& values) {
            if (values.size() < 2U) return std::string("The ports changed meanwhile.");
            auto& ports = edited.twoStroke;
            if (ports.powerValveClosedExhaustPortOpenDegrees != 0.0)
                ports.powerValveClosedExhaustPortOpenDegrees += values[0] - ports.exhaustPortOpenDegrees;
            ports.exhaustPortOpenDegrees = values[0];
            ports.transferPortOpenDegrees = values[1];
            return std::string();
        };
    };
    const auto injectorEdit = [this, &config]() -> std::optional<PartInspector::Edit> {
        if (!configEditor_) return std::nullopt;
        // Carburettors meter every cylinder: no injector is commanded.
        if (!config.intakePaths.empty()
            && std::all_of(config.intakePaths.begin(), config.intakePaths.end(),
                           [](const IntakePathConfig& path) { return path.geometry.carburettor.enabled; }))
            return std::nullopt;
        const auto& injection = config.injection;
        const auto direct = injection.mode == InjectionMode::direct;
        PartInspector::Edit result;
        result.key = std::uint64_t { 2 } << 60U;
        result.heading = "INJECTORS";
        // mg/s to g/min.
        result.value("Flow", injection.injectorFlowMgPerSecond * 0.06, " g/min", 0, 10.0, 1.0, 1.0, 30'000.0);
        result.value("Fuel pressure", injection.railPressureBar, " bar", direct ? 0 : 1, direct ? 10.0 : 0.5,
                     direct ? 1.0 : 0.1, 1.2, 3'000.0);
        // A diesel's start of injection, before firing TDC: the window keeps
        // its length and moves with it.
        const auto diesel = config.fuel == FuelType::diesel;
        if (diesel)
            result.value("Start of injection", 720.0 - std::fmod(injection.startAngleDegrees + 360.0, 720.0) - 360.0,
                         utf8("\xc2\xb0 BTDC"), 0, 2.0, 1.0, -20.0, 60.0);
        result.note = "Every injector changes. The flow is rated at "
            + juce::String(injection.referencePressureBar, direct ? 0 : 1)
            + " bar; the fuel pressure moves it as its square root"
            + (diesel ? juce::String(", and a diesel's mixing burn with it") : juce::String())
            + ". The running engine takes them.";
        partEditor_ = [diesel](EngineConfig& edited, const std::vector<double>& values) {
            const auto flowGPerMin = values[0];
            const auto pressureBar = values[1];
            edited.injection.injectorFlowMgPerSecond = flowGPerMin / 0.06;
            edited.injection.railPressureBar = pressureBar;
            if (diesel && values.size() > 2U) {
                auto& fuelling = edited.injection;
                const auto windowDegrees = std::fmod(fuelling.endAngleDegrees - fuelling.startAngleDegrees + 720.0, 720.0);
                fuelling.startAngleDegrees = std::fmod(720.0 - values[2] + 720.0, 720.0);
                fuelling.endAngleDegrees = std::fmod(fuelling.startAngleDegrees + windowDegrees, 720.0);
            }
            return std::string();
        };
        return result;
    };

    // The fuel: a listed one, or its properties one at a time. Its chemistry
    // is set when the engine is built, so it restarts.
    const auto fuelEdit = [this, &config]() -> std::optional<PartInspector::Edit> {
        if (!configEditor_) return std::nullopt;
        const auto diesel = config.fuel == FuelType::diesel;
        const auto& fuel = config.fuelProperties;
        PartInspector::Edit result;
        result.key = std::uint64_t { 13 } << 60U;
        result.heading = "FUEL";
        const auto current = fuel_editing::values(config);
        const auto fields = fuel_editing::fields(diesel);
        for (std::size_t index = 0; index < fields.size(); ++index) {
            const auto& field = fields[index];
            result.value(field.label, current[index], field.unit, field.decimals, field.step, field.fineStep,
                         field.minimum, field.maximum);
        }
        result.restarts = true;
        // The listed fuels of this engine's kind; the engine's own is added
        // when it is none of them.
        auto offered = fuel_editing::presetsFor(fuelPresets_, diesel);
        PartInspector::Edit::Choice choice;
        choice.tooltip = "The fuel in the tank: its octane, heating value, mixture and flame. The engine restarts.";
        choice.index = -1;
        for (std::size_t index = 0; index < offered.size(); ++index) {
            choice.options.push_back(juce::String::fromUTF8(offered[index].properties.name.c_str()));
            if (offered[index].properties.name == fuel.name) choice.index = static_cast<int>(index);
        }
        if (choice.index < 0) {
            choice.index = static_cast<int>(choice.options.size());
            choice.options.push_back(juce::String::fromUTF8(fuel.name.c_str()));
        }
        if (!offered.empty()) {
            result.choice = std::move(choice);
            partChoice_ = [offered = std::move(offered)](EngineConfig& edited, int index) {
                if (index < 0 || static_cast<std::size_t>(index) >= offered.size()) return;
                fuel_editing::applyPreset(edited, offered[static_cast<std::size_t>(index)]);
            };
        }
        result.note = fuel_editing::note(diesel);
        partEditor_ = [](EngineConfig& edited, const std::vector<double>& values) {
            return fuel_editing::apply(edited, values);
        };
        return result;
    };

    // Fits a turbocharger sized for the engine, or takes it off: a restart.
    // Not offered on a supercharged engine, nor on a two-stroke (its
    // crankcase does the pumping: validation refuses forced induction).
    const auto turboChoice = [this, &config]() -> std::optional<PartInspector::Edit::Choice> {
        const auto& forced = config.forcedInduction;
        if (forced.enabled && forced.type != ForcedInductionType::turbocharger) return std::nullopt;
        if (config.cycle == EngineCycle::twoStroke) return std::nullopt;
        const auto sized = sizedTurbocharger(config);
        partChoice_ = [](EngineConfig& edited, int index) {
            edited = index == 1 ? withTurbocharger(edited) : withoutForcedInduction(edited);
        };
        partChoiceSelects_ = render::PartRole::turbo;
        return PartInspector::Edit::Choice {
            { "No turbo", "Turbo" },
            utf8("Fits a turbocharger sized for this engine, and restarts it: turbine ")
                + juce::String(juce::roundToInt(sized.turbineFlowAreaMm2)) + utf8(" mm\xc2\xb2 on each exhaust path's "
                "collector (where the primary ends without one), ")
                + juce::String(sized.pressureRatio - 1.0, 1) + utf8(" bar of boost from ")
                + juce::String(juce::roundToInt(sized.fullBoostRpm)) + utf8(" rpm (a lower boost the higher the "
                "compression). The ignition map stays the engine's own: a high-compression engine may knock at "
                "boost. Or takes the turbo off."),
            forced.enabled ? 1 : 0 };
    };

    // The fuel system, a restart: refitted as the engine designer sizes it
    // (withFuelSystem). A diesel keeps its direct injection. Into the first
    // or the second choice.
    const auto fuelSystemChoice = [this, &config](bool second) -> std::optional<PartInspector::Edit::Choice> {
        if (!parts_ || config.fuel == FuelType::diesel) return std::nullopt;
        static constexpr std::array systems { FuelSystem::portInjection, FuelSystem::directInjection,
                                              FuelSystem::carburettor };
        const auto current = fuelSystemOf(config);
        (second ? partSecondChoice_ : partChoice_) = [this](EngineConfig& edited, int index) {
            const auto system = systems[static_cast<std::size_t>(std::clamp(index, 0, 2))];
            auto refit = withFuelSystem(edited, system, *parts_);
            if (!refit.config) throw std::runtime_error(refit.error);
            edited = std::move(*refit.config);
            // The injector comes back as the one selected; a carburettor
            // has none, and nothing stays selected.
            partChoiceSelects_ = render::PartRole::injector;
        };
        return PartInspector::Edit::Choice {
            { "Port injection", "Direct injection", "Carburettor" },
            utf8("The fuel system, refitted as the engine designer sizes it for this engine and its fuel, and the "
                 "engine restarts: injectors in the ports, petrol injected into the cylinder on the intake stroke, "
                 "or a carburettor on every intake path with its jets sized for the engine (hand jetting is lost). "
                 "The ignition map and its knock limit stay the old system's: direct injection's cooler charge "
                 "knocks later, so there may be advance to find."),
            static_cast<int>(std::find(systems.begin(), systems.end(), current) - systems.begin()) };
    };
    // What the throttle breathes from, a restart: an airbox as the designer
    // sizes it, a pod filter, or open trumpets (withIntakeStyle).
    const auto intakeStyleChoice = [this, &config](bool second) -> std::optional<PartInspector::Edit::Choice> {
        static constexpr std::array styles { IntakeStyle::airbox, IntakeStyle::podFilter, IntakeStyle::velocityStacks };
        const auto current = intakeStyleOf(config);
        (second ? partSecondChoice_ : partChoice_) = [this](EngineConfig& edited, int index) {
            auto refit = withIntakeStyle(edited, styles[static_cast<std::size_t>(std::clamp(index, 0, 2))]);
            if (!refit.config) throw std::runtime_error(refit.error);
            edited = std::move(*refit.config);
            // The airbox comes or goes: the part indices move.
            partChoiceDeselects_ = true;
        };
        return PartInspector::Edit::Choice {
            { "Airbox", "Pod filter", "Open trumpets" },
            utf8("What the throttle breathes from, and the engine restarts: an airbox sized as the engine designer "
                 "sizes it (a motorcycle's under the tank, a car's with its snorkel), a filter element alone on "
                 "the mouth, or open trumpets with no filter (the loud one). Every intake path changes."),
            static_cast<int>(std::find(styles.begin(), styles.end(), current) - styles.begin()) };
    };

    // Joins the next exhaust path into `pathId`'s, a restart: a boxer six's
    // two banks made one 6-into-1. Offered only when the join is valid.
    const auto joinEdit = [this, &config](std::uint32_t pathId) -> std::optional<PartInspector::Edit> {
        const auto& paths = config.exhaustPaths;
        if (!configEditor_ || paths.size() < 2U) return std::nullopt;
        const auto kept = std::find_if(paths.begin(), paths.end(),
                                       [pathId](const ExhaustPathConfig& path) { return path.id == pathId; });
        if (kept == paths.end()) return std::nullopt;
        const auto joinedId = std::next(kept) != paths.end() ? std::next(kept)->id : paths.front().id;
        auto trial = config;
        if (!joinExhaustPaths(trial, pathId, joinedId).empty() || validateEngineConfig(trial)) return std::nullopt;
        PartInspector::Edit result;
        result.key = (std::uint64_t { 9 } << 60U) | pathId;
        result.heading = "EXHAUST PATHS";
        result.restarts = true;
        result.choice = PartInspector::Edit::Choice {
            { "Separate", "Joined" },
            "Joins exhaust path " + juce::String(joinedId) + " into path " + juce::String(pathId)
                + ", and restarts: each of its cylinders gets a copy of this path's primary, into this path's "
                  "collector; its own pipes, silencers and outlet go. The collector keeps its size.",
            0 };
        const auto joinedPipes = kept->cylinderIds.size()
            + std::find_if(paths.begin(), paths.end(), [joinedId](const ExhaustPathConfig& path) {
                  return path.id == joinedId;
              })->cylinderIds.size();
        result.note = "Path " + juce::String(joinedId) + " can join this one: one collector for "
            + juce::String(static_cast<int>(joinedPipes)) + " pipes.";
        partChoice_ = [pathId, joinedId](EngineConfig& edited, int index) {
            if (index == 1) (void)joinExhaustPaths(edited, pathId, joinedId);
        };
        // The pipes are redrawn: the ports then show the joined path.
        partChoiceSelects_ = render::PartRole::exhaustPorts;
        return result;
    };

    // A two-stroke's exhaust port is its window (owner 2026-11-30: the
    // port stub offered nothing to edit): the stub opens the window's
    // editor, the barrel's ports shared by every cylinder. Joining paths
    // stays on the primary pipe.
    const auto role = config.cycle == EngineCycle::twoStroke && identity.role == render::PartRole::exhaustPorts
        ? render::PartRole::exhaustValve : identity.role;
    if (role != identity.role && cylinder == nullptr && !config.cylinders.empty()) cylinder = &config.cylinders.front();

    switch (role) {
    case render::PartRole::block:
        title = "Cylinder block";
        subtitle = juce::String(config.name);
        add("Cylinders", juce::String(static_cast<int>(config.cylinders.size())));
        add("Displacement", juce::String(engineDisplacementLitres(config), 2) + " L");
        // The ambient itself is never shown as a gauge pressure (it would read 0).
        add("Air pressure", model_.units.pressureDifference(config.ambientPressureKpa, 1));
        add("Coolant", model_.units.text(units::Quantity::temperature, state.coolantTemperatureC)
                           + (config.thermal.regulated ? ", held" : state.coolingFanOn ? ", fan on" : ", free"));
        if (configEditor_) {
            edit = PartInspector::Edit {};
            edit->key = std::uint64_t { 8 } << 60U;
            edit->heading = "AIR";
            edit->value("Altitude", std::round(altitudeForPressureKpa(config.ambientPressureKpa)), " m", 0, 250.0,
                        50.0, 0.0, 5'500.0);
            edit->value("Temperature", config.ambientTemperatureC, utf8(" \xc2\xb0""C"), 0, 5.0, 1.0, -50.0, 60.0)
                .quantity = units::Quantity::temperature;
            edit->value("Cooling airflow", config.coolingEfficiency, utf8(" \xc3\x97"), 2, 0.1, 0.01, 0.1, 5.0);
            edit->note = "The air the engine breathes and its exhaust leaves into: the standard atmosphere's "
                         "pressure at that altitude. The running engine takes it. The cooling airflow scales the "
                         "air through the radiator or over the fins (1 as built); it restarts the engine.";
            edit->choice = PartInspector::Edit::Choice {
                { "Realistic", "Regulated" },
                utf8("Regulated: coolant and oil held at ")
                    + juce::String(juce::roundToInt(config.thermal.regulatedCoolantTemperatureC))
                    + utf8(" and ") + juce::String(juce::roundToInt(config.thermal.regulatedOilTemperatureC))
                    + utf8(" \xc2\xb0""C, as on a dyno cell, so every run is made warm and alike. Realistic: the "
                           "engine starts at the air temperature, warms up with load and cools by its radiator, "
                           "the air of its speed and its fan (a dyno cell's fan on the dyno)."),
                config.thermal.regulated ? 1 : 0 };
            partChoice_ = [](EngineConfig& edited, int index) { edited.thermal.regulated = index == 1; };
            partEditor_ = [](EngineConfig& edited, const std::vector<double>& values) {
                const auto altitudeM = values[0];
                const auto temperatureC = values[1];
                edited.ambientPressureKpa = pressureKpaAtAltitude(altitudeM);
                edited.ambientTemperatureC = temperatureC;
                if (values.size() > 2U) edited.coolingEfficiency = values[2];
                return std::string();
            };
        }
        break;
    case render::PartRole::head: {
        title = "Cylinder heads";
        subtitle = juce::String(config.name);
        add("Engine speed", juce::String(juce::roundToInt(state.rpm)) + " rpm");
        const auto degrees = [](double value) { return juce::String(juce::roundToInt(value)) + utf8("\xc2\xb0"); };
        // A two-stroke's head has no valvetrain: its timing is its ports'.
        if (config.cycle == EngineCycle::twoStroke) {
            const auto& ports = config.twoStroke;
            add("Exhaust opens", degrees(ports.exhaustPortOpenDegrees) + " ATDC");
            add("Transfers open", degrees(ports.transferPortOpenDegrees) + " ATDC");
            add("Blowdown", degrees(ports.transferPortOpenDegrees - ports.exhaustPortOpenDegrees));
            add("Compression ratio", juce::String(config.cylinders.front().compressionRatio, 1) + utf8(" : 1"));
            if (cylinderEditor_) {
                edit = portTimingEdit();
                edit->restarts = false;
                edit->value("Compression ratio", config.cylinders.front().compressionRatio, utf8(" : 1"), 1, 0.5, 0.1,
                            minimumCompressionRatio, maximumCompressionRatio);
                edit->note = "Degrees after TDC where the piston uncovers each port; every cylinder changes. A port "
                             "change restarts the engine; the compression ratio alone is taken live.";
                const auto ratioNow = config.cylinders.front().compressionRatio;
                partEditor_ = [ports = portTimingEditor(), ratioNow](EngineConfig& edited,
                                                                      const std::vector<double>& values) {
                    if (values.size() < 3U) return std::string("The head changed meanwhile.");
                    auto error = ports(edited, values);
                    if (error.empty() && values.back() != ratioNow) error = setCompressionRatio(edited, values.back());
                    return error;
                };
            }
            break;
        }
        const auto& cams = config.banks.empty() ? config.camshafts : config.banks.front().camshafts;
        add("Lobe separation", degrees(0.5 * (cams.intakeCenterlineDegrees + cams.exhaustCenterlineDegrees)));
        add("Valve overlap", degrees(std::max(0.0, 0.5 * (cams.intakeDurationDegrees + cams.exhaustDurationDegrees)
                                                       - cams.intakeCenterlineDegrees - cams.exhaustCenterlineDegrees)));
        if (vtecCamsFitted(config))
            add("VTEC", state.vtecEnabled ? "engages at " + juce::String(juce::roundToInt(state.vtecEngageRpm)) + " rpm"
                                          : juce::String("off (ECU tuner)"));
        if (cylinderEditor_) {
            PartInspector::Edit timing;
            timing.key = std::uint64_t { 7 } << 60U;
            timing.heading = "CAMS AND CHAMBER";
            timing.value("Intake centreline", cams.intakeCenterlineDegrees, utf8("\xc2\xb0"), 0, 2.0, 1.0, 20.0, 250.0);
            timing.value("Exhaust centreline", cams.exhaustCenterlineDegrees, utf8("\xc2\xb0"), 0, 2.0, 1.0, 20.0,
                         250.0);
            timing.value("Compression ratio", config.cylinders.front().compressionRatio, utf8(" : 1"), 1, 0.5, 0.1,
                         minimumCompressionRatio, maximumCompressionRatio);
            // Each bank's own camshafts, set apart from the others (two banks
            // or more): a typed centreline is that bank's alone.
            std::vector<double> bankCentrelinesNow;
            if (config.banks.size() > 1U) {
                for (const auto& bank : config.banks) {
                    const auto name = "Bank " + juce::String(static_cast<int>(bank.id));
                    timing.value(name + " intake", bank.camshafts.intakeCenterlineDegrees, utf8("\xc2\xb0"), 0, 2.0, 1.0,
                                 20.0, 250.0);
                    timing.value(name + " exhaust", bank.camshafts.exhaustCenterlineDegrees, utf8("\xc2\xb0"), 0, 2.0,
                                 1.0, 20.0, 250.0);
                    bankCentrelinesNow.push_back(bank.camshafts.intakeCenterlineDegrees);
                    bankCentrelinesNow.push_back(bank.camshafts.exhaustCenterlineDegrees);
                }
            }
            timing.note = juce::String("Degrees after TDC for the intake, before it for the exhaust: smaller "
                                       "centrelines, more overlap. Every camshaft moves by as much, every cylinder "
                                       "takes the ratio (a higher one gives more torque, and knocks sooner). ")
                + (bankCentrelinesNow.empty() ? "" : "A bank's own centreline moves that bank's camshafts alone. ")
                + "The running engine takes them.";
            edit = timing;
            const auto intakeNow = cams.intakeCenterlineDegrees;
            const auto exhaustNow = cams.exhaustCenterlineDegrees;
            const auto ratioNow = config.cylinders.front().compressionRatio;
            partEditor_ = [=](EngineConfig& edited, const std::vector<double>& values) {
                if (values.size() != 3U + bankCentrelinesNow.size()) return std::string("The head changed meanwhile.");
                const auto intakeCentreline = values[0];
                const auto exhaustCentreline = values[1];
                shiftCamshafts(edited, &CamshaftConfig::intakeCenterlineDegrees, nullptr, intakeCentreline - intakeNow);
                shiftCamshafts(edited, &CamshaftConfig::exhaustCenterlineDegrees, nullptr,
                               exhaustCentreline - exhaustNow);
                for (std::size_t bank = 0; bank < edited.banks.size() && 2U * bank + 1U < bankCentrelinesNow.size();
                     ++bank) {
                    auto& own = edited.banks[bank].camshafts;
                    if (values[3U + 2U * bank] != bankCentrelinesNow[2U * bank])
                        own.intakeCenterlineDegrees = values[3U + 2U * bank];
                    if (values[4U + 2U * bank] != bankCentrelinesNow[2U * bank + 1U])
                        own.exhaustCenterlineDegrees = values[4U + 2U * bank];
                }
                return values[2] != ratioNow ? setCompressionRatio(edited, values[2]) : std::string();
            };
        }
        break;
    }
    case render::PartRole::liner:
        title = "Cylinder liner";
        edit = cylinderEdit();
        if (cylinder != nullptr) {
            add("Bore", millimetres(model_.units, cylinder->boreMm));
            add("Stroke", millimetres(model_.units, cylinder->strokeMm));
            add("Compression ratio", juce::String(cylinder->compressionRatio, 1) + utf8(" : 1"));
        }
        break;
    case render::PartRole::crankshaft:
        title = "Crankshaft";
        subtitle = juce::String(config.name);
        add("Engine speed", juce::String(juce::roundToInt(state.rpm)) + " rpm");
        add("Crank angle", juce::String(juce::roundToInt(displayedAngle_.load())) + utf8("°"));
        add("Crank + flywheel", juce::String(config.rotatingInertiaKgM2, 3) + utf8(" kg·m²"));
        add("With the rods", juce::String(effectiveRotatingInertiaKgM2(config), 3) + utf8(" kg·m²"));
        if (!config.firingOrder.empty()) {
            juce::String order;
            for (const auto id : config.firingOrder) order << (order.isEmpty() ? "" : "-") << static_cast<int>(id);
            add("Firing order", order);
        }
        if (configEditor_) {
            edit = PartInspector::Edit {};
            edit->key = std::uint64_t { 6 } << 60U;
            edit->heading = "CRANK";
            const auto flywheel = config.rotatingInertiaKgM2 > 0.0;
            if (flywheel) {
                edit->value("Inertia", config.rotatingInertiaKgM2, utf8(" kg\xc2\xb7m\xc2\xb2"), 3,
                            config.rotatingInertiaKgM2 >= 10.0 ? 1.0 : config.rotatingInertiaKgM2 >= 1.0 ? 0.1 : 0.01,
                            0.001, minimumRotatingInertiaKgM2, 20'000.0);
                edit->value("Bearing friction", config.frictionCoefficient, "", 3, 0.01, 0.002, 0.0, 1.0);
            }
            const auto starterNow = starterFreeSpeedRpm(config);
            edit->value("Starter speed", starterNow, " rpm", 0, 50.0, 10.0, 10.0, 20'000.0);
            edit->value("Redline", config.redlineRpm, " rpm", 0, 250.0, 50.0, config.idleRpm + 100.0, 20'000.0);
            // A V's two banks open about their centre line; each cylinder's
            // top dead centre then moves with its bank (the pins stay).
            const auto twoBankV = config.layout == EngineLayout::vLayout && config.banks.size() == 2U;
            const auto bankAngleNow = twoBankV
                ? std::abs(config.banks[1].angleDegrees - config.banks[0].angleDegrees) : 0.0;
            if (twoBankV) edit->value("Bank angle", bankAngleNow, utf8("\xc2\xb0"), 1, 5.0, 0.5, 1.0, 180.0);
            // Each cylinder's top dead centre in the cycle: the crank's
            // throws and the firing order. A rotary's rotors and a radial's
            // one throw set theirs.
            const auto cycle = cycleDegreesOf(config.cycle);
            const auto retimes = config.cycle != EngineCycle::rotary && config.layout != EngineLayout::radial
                && std::all_of(config.cylinders.begin(), config.cylinders.end(), [](const CylinderConfig& each) {
                       return each.connectingRodType == ConnectingRodType::conventional;
                   });
            std::vector<double> tdcNow;
            if (retimes) {
                for (const auto& each : config.cylinders) {
                    tdcNow.push_back(each.crankOffsetDegrees);
                    edit->value("Cylinder " + juce::String(static_cast<int>(each.id)) + " TDC", each.crankOffsetDegrees,
                                utf8("\xc2\xb0"), 1, 10.0, 0.5, 0.0, cycle - 0.1);
                }
            }
            edit->note = juce::String(flywheel
                    ? "Inertia: the crankshaft and its flywheel, every shaft scaled alike; a lighter flywheel revs "
                      "up and down faster, and the running engine takes it. The bearing friction adds 10 x its "
                      "value N.m per litre to the bearings' drag (the pistons' is apart). "
                    : "")
                + "Redline: where the tachometer turns red and the driver changes up; the rev limiter is the "
                  "ECU tuner's. "
                + (twoBankV ? "Bank angle: the banks open about their centre, each cylinder's TDC moving with its "
                              "bank, so the firing intervals change as on a block of that angle. "
                            : "")
                + (retimes ? "TDC: where each cylinder fires in the " + juce::String(juce::roundToInt(cycle))
                                 + utf8("\xc2\xb0 cycle; the crank pins follow and the firing order is redrawn "
                                        "from them. ")
                           : "")
                + "Starter speed: the crank speed the starter motor would reach with nothing to turn (760 unless set); "
                  "it cranks the engine at up to 0.82 of it, and lets go once the engine runs. "
                  "Anything but the inertia and the starter restarts the engine.";
            partEditor_ = [starterNow, flywheel, twoBankV, bankAngleNow, retimes, tdcNow](EngineConfig& edited,
                                                                               const std::vector<double>& values) {
                const auto expected = (flywheel ? 2U : 0U) + 2U + (twoBankV ? 1U : 0U) + tdcNow.size();
                if (values.size() != expected) return std::string("The crank changed meanwhile.");
                std::size_t at = 0;
                if (flywheel) {
                    const auto inertia = values[at++];
                    const auto scale = inertia / std::max(1.0e-6, edited.rotatingInertiaKgM2);
                    for (auto& crankshaft : edited.crankshafts) crankshaft.momentOfInertiaKgM2 *= scale;
                    edited.rotatingInertiaKgM2 = inertia;
                    edited.frictionCoefficient = values[at++];
                }
                const auto starter = values[at++];
                if (std::abs(starter - starterNow) >= 0.5) edited.starterFreeSpeedRpm = starter;
                edited.redlineRpm = values[at++];
                if (twoBankV) {
                    const auto angle = values[at++];
                    if (std::abs(angle - bankAngleNow) > 1.0e-9)
                        if (auto error = setVBankAngle(edited, angle); !error.empty()) return error;
                }
                if (retimes) {
                    std::vector<double> tdc(values.begin() + static_cast<std::ptrdiff_t>(at), values.end());
                    if (tdc != tdcNow) return retimeCrank(edited, tdc);
                }
                return std::string();
            };
        }
        break;
    case render::PartRole::piston:
        // A rotor's faces take their bore and stroke from it: nothing here
        // can be set on its own (the designer sizes a rotor).
        if (config.cycle == EngineCycle::rotary) {
            title = "Rotor";
            add("Generating radius", millimetres(model_.units, config.rotary.generatingRadiusMm));
            add("Eccentricity", millimetres(model_.units, config.rotary.eccentricityMm));
            add("Width", millimetres(model_.units, config.rotary.rotorWidthMm));
            add("A face sweeps",
                juce::String(juce::roundToInt(rotaryFaceDisplacementLitres(config.rotary) * 1'000.0)) + " cc");
            if (live != nullptr) {
                add("Face pressure", model_.units.text(units::Quantity::pressure, live->pressureEstimateBar * 100.0));
                add("Gas temperature", model_.units.text(units::Quantity::temperature, live->gasTemperatureC));
            }
            break;
        }
        title = "Piston";
        edit = cylinderEdit();
        if (cylinder != nullptr) {
            add("Bore", millimetres(model_.units, cylinder->boreMm));
            add("Mass", juce::String(juce::roundToInt(cylinder->pistonMassGrams)) + " g");
        }
        if (live != nullptr) {
            add("Cylinder pressure", model_.units.text(units::Quantity::pressure, live->pressureEstimateBar * 100.0));
            add("Gas temperature", model_.units.text(units::Quantity::temperature, live->gasTemperatureC));
        }
        break;
    case render::PartRole::rod:
        title = "Connecting rod";
        if (const auto rodMm = connectingRodLength(config); cylinderEditor_ && rodMm && cylinder != nullptr) {
            PartInspector::Edit rodEdit;
            rodEdit.key = std::uint64_t { 3 } << 60U;
            rodEdit.length("Length", *rodMm, 5.0, 0.5, std::ceil(12.0 * cylinder->strokeMm) / 10.0, maximumConnectingRodMm);
            // The reciprocating masses: what shakes the block and the crank's
            // ripple, and the inertia the rods add.
            const auto rodMassNow = std::round(cylinder->connectingRodMassGrams);
            const auto pistonMassNow = std::round(cylinder->pistonMassGrams);
            rodEdit.value("Rod mass", rodMassNow, " g", 0, 10.0, 1.0, 1.0, 5'000'000.0);
            rodEdit.value("Piston mass", pistonMassNow, " g", 0, 10.0, 1.0, minimumPistonMassGrams, 2'500'000.0);
            rodEdit.note = "Every rod changes, each crank throw at its gas-exchange TDC. "
                           "The compression ratio stays. A mass typed in is every cylinder's.";
            edit = rodEdit;
            partEditor_ = [rodNow = *rodMm, rodMassNow, pistonMassNow](EngineConfig& edited,
                                                                       const std::vector<double>& values) {
                if (values.size() < 3U) return std::string("The rods changed meanwhile.");
                if (values[0] != rodNow)
                    if (auto error = resizeConnectingRods(edited, values[0]); !error.empty()) return error;
                for (auto& each : edited.cylinders) {
                    if (values[1] != rodMassNow) each.connectingRodMassGrams = values[1];
                    if (values[2] != pistonMassNow) each.pistonMassGrams = values[2];
                }
                return std::string();
            };
        }
        if (cylinder != nullptr) {
            add("Length", millimetres(model_.units, cylinder->connectingRodMm));
            add("Rod / stroke", juce::String(cylinder->connectingRodMm / std::max(1.0, cylinder->strokeMm), 2));
            add("Mass", juce::String(juce::roundToInt(cylinder->connectingRodMassGrams)) + " g");
        }
        break;
    case render::PartRole::powerValve: {
        const auto& ports = config.twoStroke;
        title = "Power valve";
        add("Shut: exhaust opens", juce::String(juce::roundToInt(ports.powerValveClosedExhaustPortOpenDegrees))
                                       + utf8("\xc2\xb0 ATDC"));
        add("Open: exhaust opens", juce::String(juce::roundToInt(ports.exhaustPortOpenDegrees)) + utf8("\xc2\xb0 ATDC"));
        add("Starts opening", juce::String(juce::roundToInt(ports.powerValveOpeningStartRpm)) + " rpm");
        add("Fully open", juce::String(juce::roundToInt(ports.powerValveFullyOpenRpm)) + " rpm");
        add("Now", juce::String(juce::roundToInt(100.0 * state.powerValveOpening)) + " % open");
        if (cylinderEditor_) {
            PartInspector::Edit valveEdit;
            valveEdit.key = std::uint64_t { 12 } << 60U;
            valveEdit.heading = "POWER VALVE";
            valveEdit.value("Shut: exhaust opens", ports.powerValveClosedExhaustPortOpenDegrees, utf8("\xc2\xb0 ATDC"),
                            0, 1.0, 0.5, ports.exhaustPortOpenDegrees + 1.0, ports.transferPortOpenDegrees - 4.0);
            valveEdit.value("Starts opening", ports.powerValveOpeningStartRpm, " rpm", 0, 250.0, 50.0, 0.0, 30'000.0);
            valveEdit.value("Fully open", ports.powerValveFullyOpenRpm, " rpm", 0, 250.0, 50.0, 100.0, 30'000.0);
            valveEdit.restarts = true;
            valveEdit.note = "Shut, the blade lowers the port's roof so the exhaust opens later: more of the stroke "
                             "at low speed. Its servo lifts it between the two speeds. Every cylinder changes; the "
                             "engine restarts to take it. The exhaust port's own choice takes it off.";
            edit = valveEdit;
            partEditor_ = [](EngineConfig& edited, const std::vector<double>& values) {
                if (values.size() < 3U) return std::string("The power valve changed meanwhile.");
                if (values[2] < values[1] + 100.0)
                    return std::string("The power valve is fully open at least 100 rpm after it starts to open.");
                auto& editedPorts = edited.twoStroke;
                editedPorts.powerValveClosedExhaustPortOpenDegrees = values[0];
                editedPorts.powerValveOpeningStartRpm = values[1];
                editedPorts.powerValveFullyOpenRpm = values[2];
                return std::string();
            };
        }
        break;
    }
    case render::PartRole::intakeValve:
    case render::PartRole::exhaustValve: {
        const auto intake = role == render::PartRole::intakeValve;
        // A two-stroke's parts here are its ports (EngineModel3D); no cam.
        if (config.cycle == EngineCycle::twoStroke) {
            title = intake ? "Transfer ports" : "Exhaust port";
            const auto opens = intake ? config.twoStroke.transferPortOpenDegrees
                                      : config.twoStroke.exhaustPortOpenDegrees;
            add("Opens", juce::String(juce::roundToInt(opens)) + utf8("\xc2\xb0 ATDC"));
            add("Open for", juce::String(juce::roundToInt(360.0 - 2.0 * opens)) + utf8("\xc2\xb0"));
            if (cylinder != nullptr) {
                // A width left at 0 is derived from the bore (0.65 / 1.30 x):
                // say so, or a file's missing width reads as a choice.
                const auto& ports = config.twoStroke;
                const auto derived = intake ? ports.transferWindows.empty() && ports.transferPortWidthMm == 0.0
                                            : ports.exhaustWindows.empty() && ports.exhaustPortWidthMm == 0.0;
                add("Width", millimetres(model_.units, intake ? transferPortWidthMm(ports, *cylinder)
                                                              : exhaustPortWidthMm(ports, *cylinder))
                                 + (derived ? " (from the bore)" : ""));
                const auto radius = portGroupCornerRadiusMm(intake ? ports.transferWindows : ports.exhaustWindows);
                if (radius > 0.0) add("Corner radius", millimetres(model_.units, radius));
                // The round hole of the window's full area, the size the
                // 3-D view draws the port and its pipe is compared with.
                if (!intake)
                    add("As a round port", millimetres(model_.units,
                        std::sqrt(4.0 * exhaustPortsGeometricAreaMm2(ports, *cylinder) / std::numbers::pi)));
            }
            if (intake) {
                add("Port Cd", juce::String(config.twoStroke.portDischargeCoefficient, 2));
                add("Crankcase ratio", juce::String(config.twoStroke.crankcaseCompressionRatio, 2) + utf8(" : 1"));
            }
            // The real-time exhaust mesh is a two-stroke's largest known
            // error, and it is largest on a narrow pipe of few cells (audit
            // 2026-11-24 N-1; journal 2026-11-25): name that pipe.
            std::optional<double> meshCellMm;
            if (!intake) {
                meshCellMm = accuracyResolution(AccuracyProfile::realtime, config).exhaustCellLengthM * 1'000.0;
                const ExhaustComponentConfig* narrowest = nullptr;
                for (const auto& path : config.exhaustPaths) {
                    if (!path.network) continue;
                    for (const auto& component : path.network->components)
                        if (component.type == ExhaustComponentType::pipe && component.lengthMm > 0.0
                            && (narrowest == nullptr || component.diameterMm < narrowest->diameterMm))
                            narrowest = &component;
                }
                if (*meshCellMm > 0.0) {
                    add("Real-time mesh", juce::String(juce::roundToInt(*meshCellMm)) + " mm cells");
                    if (narrowest != nullptr)
                        add("Narrowest pipe",
                            millimetres(model_.units, narrowest->diameterMm) + ", "
                                + juce::String(narrowest->lengthMm / *meshCellMm, 1) + " cells");
                }
            }
            if (cylinderEditor_ && cylinder != nullptr) {
                edit = portTimingEdit();
                edit->key |= intake ? 1U : 2U;
                edit->length(intake ? "Transfer width" : "Exhaust width",
                             intake ? transferPortWidthMm(config.twoStroke, *cylinder)
                                    : exhaustPortWidthMm(config.twoStroke, *cylinder),
                             1.0, 0.5, 5.0, 500.0);
                const auto widthNow = intake ? transferPortWidthMm(config.twoStroke, *cylinder)
                                             : exhaustPortWidthMm(config.twoStroke, *cylinder);
                const auto cylinderPort = intake && config.twoStroke.intake == TwoStrokeIntake::cylinderPort;
                const auto intakeWidthNow = intakePortWidthMm(config.twoStroke, *cylinder);
                if (cylinderPort) {
                    edit->value("Intake opens", config.twoStroke.intakePortOpenDegreesBtdc, utf8("\xc2\xb0 BTDC"), 0, 2.0,
                                0.5, 30.0, 110.0);
                    edit->length("Intake width", intakeWidthNow, 1.0, 0.5, 5.0, 500.0);
                    edit->note += " The intake port is uncovered by the skirt as far either side of TDC as it opens "
                                  "before it.";
                }
                // What sets the scavenging besides the ports' size: every
                // port's discharge coefficient, the crankcase's compression
                // ratio and the loop the fresh charge runs before it reaches
                // the exhaust (journal 2026-11-26; the audit found them in
                // the file only).
                if (intake) {
                    const auto& ports = config.twoStroke;
                    edit->value("Port Cd", ports.portDischargeCoefficient, "", 2, 0.05, 0.01, 0.3, 1.0);
                    edit->value("Crankcase ratio", ports.crankcaseCompressionRatio, utf8(" : 1"), 2, 0.05, 0.01, 1.1,
                                2.5);
                    edit->value("Scavenge loop", ports.scavengeLoopLengthRatio, utf8(" \xc3\x97 bore"), 1, 0.1, 0.1,
                                0.0, 4.0);
                    edit->note += " Port Cd: every port's discharge coefficient where no window has its own. "
                                  "Crankcase ratio: the crankcase's volume at BDC over TDC's, the pumping. Scavenge "
                                  "loop: how far the fresh charge travels before it reaches the exhaust, 0.5-4 x the "
                                  "bore, or 0 for a perfectly mixed cylinder. None of the three is measured on a "
                                  "real engine here.";
                }
                // Rounded corners, every window of the group (the exact
                // uncovered area is in TwoStrokePorts.hpp).
                const auto radiusNow = portGroupCornerRadiusMm(
                    intake ? config.twoStroke.transferWindows : config.twoStroke.exhaustWindows);
                edit->length("Corner radius", radiusNow, 1.0, 0.5, 0.0, 50.0);
                edit->note += " Corner radius: every window's top and bottom corners, which the piston uncovers "
                              "more slowly than a square edge; 0 is a square port.";
                if (!intake && meshCellMm && *meshCellMm > 0.0)
                    edit->note += " The real-time exhaust mesh reads a two-stroke's power low: 18-27 % under a "
                                  "converged mesh on the catalogue, about 45 % on a kart's 21 mm tail of two cells. "
                                  "The fewer cells the narrowest pipe holds, the larger the error; "
                                  "DynoSweepHarness --accuracy measures it.";
                if (!intake) {
                    // Fitting a power valve, or taking it off, restarts the
                    // engine; its settings are then on its blade.
                    const auto fitted = hasPowerValve(config.twoStroke);
                    edit->choice = PartInspector::Edit::Choice {
                        { "No power valve", "Power valve" },
                        "A blade in the port's roof that lowers it at low speed, so the exhaust opens later and keeps "
                        "more of the stroke, and lifts as the speed rises. Fitted shut 12 deg later than the port, "
                        "opening from 60 % of the redline to fully open at 85 %, as the designer fits one; click its "
                        "blade to set it.",
                        fitted ? 1 : 0 };
                    partChoice_ = [](EngineConfig& edited, int index) {
                        auto& ports = edited.twoStroke;
                        if (index == 1 && !hasPowerValve(ports)) {
                            ports.powerValveClosedExhaustPortOpenDegrees = std::min(ports.exhaustPortOpenDegrees + 12.0,
                                ports.transferPortOpenDegrees - 4.0);
                            ports.powerValveOpeningStartRpm = 0.60 * edited.redlineRpm;
                            ports.powerValveFullyOpenRpm = 0.85 * edited.redlineRpm;
                            // Over windows, the blade lowers them all.
                            for (auto& window : ports.exhaustWindows) window.powerValve = true;
                        } else if (index == 0) {
                            ports.powerValveClosedExhaustPortOpenDegrees = 0.0;
                            ports.powerValveOpeningStartRpm = 0.0;
                            ports.powerValveFullyOpenRpm = 0.0;
                            for (auto& window : ports.exhaustWindows) window.powerValve = false;
                        }
                    };
                    partChoiceSelects_ = fitted ? render::PartRole::exhaustValve : render::PartRole::powerValve;
                }
                partEditor_ = [ports = portTimingEditor(), intake, widthNow, cylinderPort, intakeWidthNow, radiusNow](
                                  EngineConfig& edited, const std::vector<double>& values) {
                    if (values.size() < (cylinderPort ? 5U : 3U)) return std::string("The ports changed meanwhile.");
                    auto error = ports(edited, values);
                    // Windows: the timing moves them all, the width scales
                    // them (a scalar width beside windows is refused); the
                    // same helpers serve engine scripts.
                    if (error.empty()) {
                        auto& edits = edited.twoStroke;
                        movePortGroup(edits.exhaustWindows, edits.exhaustPortOpenDegrees, edits.exhaustPortOpenDegrees);
                        movePortGroup(edits.transferWindows, edits.transferPortOpenDegrees,
                                      edits.transferPortOpenDegrees);
                    }
                    // Unchanged, a width derived from the bore stays derived.
                    if (error.empty() && values[2] != widthNow) {
                        auto& group = edited.twoStroke;
                        if (intake) resizePortGroup(group.transferWindows, group.transferPortWidthMm, values[2]);
                        else resizePortGroup(group.exhaustWindows, group.exhaustPortWidthMm, values[2]);
                    }
                    if (error.empty() && cylinderPort) {
                        edited.twoStroke.intakePortOpenDegreesBtdc = values[3];
                        if (values[4] != intakeWidthNow) edited.twoStroke.intakePortWidthMm = values[4];
                    }
                    const auto scavenging = cylinderPort ? std::size_t { 5 } : std::size_t { 3 };
                    if (error.empty() && intake && values.size() >= scavenging + 3U) {
                        edited.twoStroke.portDischargeCoefficient = values[scavenging];
                        edited.twoStroke.crankcaseCompressionRatio = values[scavenging + 1U];
                        edited.twoStroke.scavengeLoopLengthRatio = values[scavenging + 2U];
                    }
                    // The corner radius, last: changed, it rounds every
                    // window of the group (a plain port becomes one window
                    // first); unchanged, nothing is converted.
                    const auto radius = intake ? scavenging + 3U : std::size_t { 3 };
                    if (error.empty() && values.size() > radius && values[radius] != radiusNow
                            && !edited.cylinders.empty()) {
                        auto& group = edited.twoStroke;
                        const auto& firstCylinder = edited.cylinders.front();
                        if (intake)
                            setPortGroupCornerRadius(group.transferWindows, group.transferPortWidthMm,
                                group.transferPortOpenDegrees, transferPortWidthMm(group, firstCylinder), false,
                                values[radius]);
                        else
                            setPortGroupCornerRadius(group.exhaustWindows, group.exhaustPortWidthMm,
                                group.exhaustPortOpenDegrees, exhaustPortWidthMm(group, firstCylinder),
                                hasPowerValve(group), values[radius]);
                    }
                    return error;
                };
            }
            if (intake && config.twoStroke.intake == TwoStrokeIntake::cylinderPort) {
                title = "Transfer and intake ports";
                add("Intake opens", juce::String(juce::roundToInt(config.twoStroke.intakePortOpenDegreesBtdc))
                                        + utf8("\xc2\xb0 BTDC"));
                add("Intake open for",
                    juce::String(juce::roundToInt(2.0 * config.twoStroke.intakePortOpenDegreesBtdc)) + utf8("\xc2\xb0"));
                add("Reed", config.twoStroke.intakePortReed ? "In the port" : "None (piston port)");
            }
            if (!intake && hasPowerValve(config.twoStroke))
                add("Power valve", juce::String(juce::roundToInt(100.0 * state.powerValveOpening)) + " % open");
            break;
        }
        title = intake ? "Intake valve" : "Exhaust valve";
        const auto& cams = scene_->camshaftsOf(cylinderIndex);
        if (cylinderEditor_) {
            PartInspector::Edit camEdit;
            camEdit.key = (std::uint64_t { 7 } << 60U) | (intake ? 1U : 2U);
            camEdit.heading = intake ? "INTAKE CAM" : "EXHAUST CAM";
            camEdit.value("Duration", intake ? cams.intakeDurationDegrees : cams.exhaustDurationDegrees,
                          utf8("\xc2\xb0"), 0, 5.0, 1.0, 60.0, 600.0);
            camEdit.length("Lift", intake ? cams.intakeLiftMm : cams.exhaustLiftMm, 0.5, 0.1, 0.1, 150.0).decimals = 1;
            // VTEC: the high cam's own figures, and the switch that fits or
            // removes it; the ECU tuner decides when it engages.
            const auto vtec = cams.variableProfileEnabled;
            if (vtec) {
                camEdit.value("VTEC duration", intake ? cams.highIntakeDurationDegrees : cams.highExhaustDurationDegrees,
                              utf8("°"), 0, 5.0, 1.0, 60.0, 600.0);
                camEdit.length("VTEC lift", intake ? cams.highIntakeLiftMm : cams.highExhaustLiftMm, 0.5, 0.1, 0.1,
                               150.0).decimals = 1;
            }
            // The valves themselves, every cylinder's on this side. A
            // diameter left as shown stays derived from the bore (and
            // follows the count: each valve is smaller the more there are).
            const auto* valved = cylinder != nullptr ? cylinder : &config.cylinders.front();
            const auto valveCountNow = static_cast<double>(intake ? valved->intakeValveCount : valved->exhaustValveCount);
            const auto authoredDiameter = intake ? valved->intakeValveDiameterMm : valved->exhaustValveDiameterMm;
            const auto valveDiameterNow = authoredDiameter > 0.0 ? authoredDiameter
                : defaultValveDiameterMm(valved->boreMm, intake ? valved->intakeValveCount : valved->exhaustValveCount,
                                         intake);
            camEdit.value("Valves", valveCountNow, "", 0, 1.0, 1.0, 1.0, 4.0);
            camEdit.length("Valve diameter", valveDiameterNow, 1.0, 0.1, 2.5, 400.0).decimals = 1;
            camEdit.secondChoice = PartInspector::Edit::Choice {
                { "No VTEC cams", "VTEC cams" },
                "A second, wilder cam the valves switch to at speed. Fitted as the K20A's (intake +24 deg and "
                "+1 mm, exhaust +22 deg and +0.6 mm), engaging at two thirds of the rev limit above 55 % "
                "throttle; the ECU tuner switches it, sets where it engages and its hysteresis. The running "
                "engine takes it: fitted, it starts on the low cam; removed, the high cam drops back on its next "
                "base circle.",
                vtec ? 1 : 0 };
            camEdit.note = vtec ? "Every camshaft moves by as much, its VTEC cam too; the VTEC figures move the VTEC "
                                  "cam alone. The running engine takes it."
                                : "Every camshaft moves by as much, its high profile too. The running engine takes it.";
            camEdit.note += " Valves and their diameter: every cylinder's on this side; a diameter left as shown "
                            "stays the bore's share. Either restarts the engine.";
            edit = camEdit;
            const auto durationField = intake ? &CamshaftConfig::intakeDurationDegrees
                                              : &CamshaftConfig::exhaustDurationDegrees;
            const auto liftField = intake ? &CamshaftConfig::intakeLiftMm : &CamshaftConfig::exhaustLiftMm;
            const auto highDurationField = intake ? &CamshaftConfig::highIntakeDurationDegrees
                                                  : &CamshaftConfig::highExhaustDurationDegrees;
            const auto highLiftField = intake ? &CamshaftConfig::highIntakeLiftMm : &CamshaftConfig::highExhaustLiftMm;
            const auto durationNow = cams.*durationField;
            const auto liftNow = cams.*liftField;
            const auto highDurationNow = cams.*highDurationField;
            const auto highLiftNow = cams.*highLiftField;
            partEditor_ = [=](EngineConfig& edited, const std::vector<double>& values) {
                const auto duration = values[0];
                const auto lift = values[1];
                shiftCamshafts(edited, durationField, highDurationField, duration - durationNow);
                shiftCamshafts(edited, liftField, highLiftField, lift - liftNow);
                if (values.size() < (vtec ? 6U : 4U)) return std::string("The valves changed meanwhile.");
                if (vtec) {
                    shiftCamshafts(edited, highDurationField, nullptr, values[2] - highDurationNow);
                    shiftCamshafts(edited, highLiftField, nullptr, values[3] - highLiftNow);
                }
                const auto count = values[values.size() - 2U];
                const auto diameter = values[values.size() - 1U];
                if (!std::isfinite(count) || count < 1.0 || count > 4.0 || count != std::floor(count))
                    return std::string("A cylinder has one to four valves a side.");
                for (auto& each : edited.cylinders) {
                    if (count != valveCountNow)
                        (intake ? each.intakeValveCount : each.exhaustValveCount) = static_cast<std::uint32_t>(count);
                    // Shown to 0.1 mm: a diameter left alone is not authored.
                    if (std::abs(diameter - valveDiameterNow) >= 0.05)
                        (intake ? each.intakeValveDiameterMm : each.exhaustValveDiameterMm) = diameter;
                }
                return std::string();
            };
            partSecondChoice_ = [](EngineConfig& edited, int index) {
                if (index == 1) {
                    if (!fitVtecCams(edited) && !vtecCamsFitted(edited))
                        throw std::runtime_error("This engine has no cam to switch.");
                } else {
                    removeVtecCams(edited);
                }
            };
        }
        add("Lift", millimetres(model_.units, intake ? cams.intakeLiftMm : cams.exhaustLiftMm));
        add("Duration", juce::String(juce::roundToInt(intake ? cams.intakeDurationDegrees : cams.exhaustDurationDegrees))
                            + utf8("°"));
        add("Centreline", juce::String(juce::roundToInt(intake ? cams.intakeCenterlineDegrees : cams.exhaustCenterlineDegrees))
                              + utf8("°"));
        if (live != nullptr)
            add("Lift now", millimetres(model_.units, intake ? live->intakeValveLiftMm : live->exhaustValveLiftMm));
        break;
    }
    case render::PartRole::combustion:
        title = "Combustion";
        // The injectors have their own part; the chamber edits the fuel.
        edit = fuelEdit();
        add("Fuel", juce::String::fromUTF8(config.fuelProperties.name.c_str()));
        add("Injection", config.injection.mode == InjectionMode::direct ? "Direct" : "Port");
        if (live != nullptr) {
            add("Burned fraction", juce::String(juce::roundToInt(100.0 * live->burnedFraction)) + " %");
            add("Flame speed", juce::String(live->flameSpeedMps, 1) + " m/s");
            add("Misfiring", live->misfiring ? "yes" : "no");
        }
        break;
    case render::PartRole::intakePorts:
        title = "Intake ports";
        if (config.injection.mode != InjectionMode::direct) {
            edit = injectorEdit();
            add("Injection", "Port");
        }
        break;
    case render::PartRole::injector: {
        const auto direct = config.injection.mode == InjectionMode::direct;
        title = "Injector";
        edit = injectorEdit();
        if (edit) edit->choice = fuelSystemChoice(false);
        // A diesel has no other system to offer: say so where the choice
        // would be.
        if (edit && config.fuel == FuelType::diesel)
            edit->note += " A diesel's fuel is injected into the cylinder at compression: it keeps direct injection "
                          "(no port injection or carburettor to choose).";
        add("Injection", direct ? "Direct" : "Port");
        add("Window", juce::String(juce::roundToInt(config.injection.startAngleDegrees)) + utf8("° to ")
                          + juce::String(juce::roundToInt(config.injection.endAngleDegrees)) + utf8("°"));
        if (live != nullptr) {
            add("Duty cycle", juce::String(100.0 * live->injectorDutyCycle, 1) + " %");
            add("Fuel per cycle", juce::String(live->meteredFuelMgPerCycle, 1) + " mg");
            if (!direct) add("Port wall film", juce::String(live->portLiquidFilmFuelMg, 1) + " mg");
        }
        break;
    }
    case render::PartRole::exhaustPorts:
        title = "Exhaust ports";
        if (live != nullptr) add("Exhaust gas", model_.units.text(units::Quantity::temperature, live->exhaustTemperatureC));
        if (cylinder != nullptr)
            for (const auto& path : config.exhaustPaths)
                if (std::find(path.cylinderIds.begin(), path.cylinderIds.end(), cylinder->id) != path.cylinderIds.end()) {
                    add("Exhaust path", juce::String(path.id) + ", " + juce::String(static_cast<int>(path.cylinderIds.size()))
                                            + (path.cylinderIds.size() == 1U ? " cylinder" : " cylinders"));
                    edit = joinEdit(path.id);
                }
        // The stubs of every cylinder are one part: the paths, the first
        // offered the next one.
        if (cylinder == nullptr && !config.exhaustPaths.empty()) {
            add("Exhaust paths", juce::String(static_cast<int>(config.exhaustPaths.size())));
            edit = joinEdit(config.exhaustPaths.front().id);
        }
        // The port's own size (owner 2026-11-27): its effective diameter,
        // all a cylinder's exhaust valves together, the size its primary is
        // compared with (owner 2026-11-30: a per-valve figure read 25 mm
        // against a 36 mm pipe). The per-valve figure is shown beside it.
        if (const auto port = exhaustPortDiameterMm(config); port && configEditor_) {
            const auto& first = config.cylinders.front();
            const auto count = static_cast<double>(std::clamp(first.exhaustValveCount, 1U, 4U));
            const auto valves = exhaustValveDiameterMm(first) * std::sqrt(count);
            add("Port / valve area", ui::fixed(100.0 * (*port / valves) * (*port / valves), 0) + " %");
            if (count > 1.0) add("Per valve", juce::String(*port / std::sqrt(count), 1) + " mm");
            const auto joins = edit.has_value();
            if (!joins) {
                edit = PartInspector::Edit {};
                edit->key = (std::uint64_t { 9 } << 60U) | (std::uint64_t { 1 } << 40U);
                edit->heading = "EXHAUST PORT";
            }
            edit->length("Port diameter", *port, 0.5, 0.1, std::ceil(valves * std::sqrt(0.2) * 10.0) / 10.0,
                         std::floor(valves * std::sqrt(1.2) * 10.0) / 10.0).decimals = 1;
            const auto portNote = juce::String("Port diameter: the one round hole that flows what a cylinder's "
                "exhaust port flows at full lift, all its valves together (its effective area, as a flow bench "
                "reads it), every cylinder's: the size to compare with its primary pipe. It caps the valves' flow "
                "once the lift is past about a quarter of their diameter; below that the curtain sets it. "
                "A production port is about 0.71 of the valves' heads (51 % of their area), a ported race head "
                "0.80-0.90. Once set it keeps its size when the valves change. The running engine takes it.");
            edit->note = joins ? edit->note + " " + portNote + " Joined restarts it." : portNote;
            const auto shown = *port;
            partEditor_ = [shown](EngineConfig& edited, const std::vector<double>& values) {
                if (values.empty()) return std::string("The port changed meanwhile.");
                // Shown to 0.1 mm: a diameter left alone stays as it is.
                if (std::abs(values[0] - shown) < 0.05) return std::string();
                return setExhaustPortDiameterMm(edited, values[0]);
            };
        }
        break;
    case render::PartRole::afterfire:
        title = "Afterfire";
        subtitle = "Flame at the outlet";
        add("Heat release", model_.units.text(units::Quantity::power, state.exhaustAfterfireHeatReleaseKw, 2));
        break;
    case render::PartRole::turbo: {
        const auto& forced = config.forcedInduction;
        const auto krpm = [](double rpm) { return juce::String(rpm / 1'000.0, 1) + " krpm"; };
        const auto area = [](double mm2) { return juce::String(juce::roundToInt(mm2)) + utf8(" mm²"); };
        const auto& drawn = scene_->turbos();
        const auto& clicked = identity.turbo >= 0 && static_cast<std::size_t>(identity.turbo) < drawn.size()
            ? drawn[static_cast<std::size_t>(identity.turbo)] : scene_->turbo();
        title = drawn.size() > 1U ? "Turbocharger " + juce::String(static_cast<int>(clicked.unit) + 1)
                                  : juce::String("Turbocharger");
        subtitle = "On exhaust path " + juce::String(clicked.pathId);
        const auto units = std::min<std::size_t>(state.turbochargerCount, maximumTurbochargers);
        if (units > 1U) {
            juce::String speeds;
            juce::String shares;
            auto totalFlow = 0.0;
            for (std::size_t index = 0; index < units; ++index)
                totalFlow += state.turbochargers[index].compressorMassFlowKgPerSecond;
            for (std::size_t index = 0; index < units; ++index) {
                const auto& unit = state.turbochargers[index];
                speeds << (index > 0 ? " / " : "") << ui::fixed(unit.shaftSpeedRpm / 1'000.0, 0);
                shares << (index > 0 ? " / " : "")
                       << juce::roundToInt(totalFlow > 0.0 ? 100.0 * unit.compressorMassFlowKgPerSecond / totalFlow : 0.0);
            }
            add("Turbochargers", juce::String(static_cast<int>(units)) + " on one charge");
            add("Shaft speeds", speeds + " krpm");
            add("Air shares", shares + " %");
        } else {
            add("Shaft speed", krpm(state.forcedInductionShaftSpeedRpm));
        }
        if (units > 0U) {
            // The compressor map: below 0.4 x its design flow coefficient it
            // surges, from 1.5 x it chokes.
            const auto ratio = state.turbochargers[0].compressorFlowCoefficientRatio;
            add(units > 1U ? "Map position (turbo 1)" : "Map position",
                juce::String(ratio, 2) + utf8(" \xc3\x97 design")
                    + (ratio < 0.4 ? ", surge" : ratio >= 1.5 ? ", choke" : ""));
        }
        add("Pressure ratio", juce::String(state.boostPressureRatio, 2) + " (target " + juce::String(forced.pressureRatio, 2) + ")");
        if (forced.intercoolerEffectiveness > 0.0)
            add("Intercooler", juce::String(juce::roundToInt(100.0 * forced.intercoolerEffectiveness)) + " %");
        add("Turbine inlet", model_.units.text(units::Quantity::temperature, state.turbineInletTemperatureC, 0));
        add("Turbine outlet", model_.units.text(units::Quantity::pressure, state.turbineOutletPressureKpa));
        add("Wastegate", juce::String(juce::roundToInt(100.0 * state.wastegateOpening)) + " % open");
        add("Turbine / compressor", model_.units.value(units::Quantity::power, state.turbinePowerKw) + " / "
                                        + model_.units.text(units::Quantity::power, state.compressorPowerKw));
        add("Design shaft speed", krpm(forced.designShaftSpeedRpm));
        {
            const auto topRpm = turboMaximumShaftSpeedRpm(forced);
            auto overspeed = false;
            for (std::size_t index = 0; index < units; ++index)
                overspeed = overspeed || state.turbochargers[index].shaftSpeedRpm
                    > turboMaximumShaftSpeedRpm(turbochargerUnit(forced, index));
            add("Top speed line", krpm(topRpm) + (overspeed ? ", past it: efficiency falling" : ""));
        }
        add("Turbine flow area", area(forced.turbineFlowAreaMm2));
        add("Wastegate flow area", area(forced.wastegateFlowAreaMm2));
        add("Blades (compressor / turbine)", forced.compressorBladeCount > 0U && forced.turbineBladeCount > 0U
                ? juce::String(static_cast<int>(forced.compressorBladeCount)) + " / "
                    + juce::String(static_cast<int>(forced.turbineBladeCount))
                : juce::String("not set"));
        if (forced.compressorInducerDiameterMm > 0.0 && forced.turbineExducerDiameterMm > 0.0)
            add("Inducer / exducer", juce::String(juce::roundToInt(forced.compressorInducerDiameterMm)) + " / "
                                         + millimetres(model_.units, forced.turbineExducerDiameterMm));
        note = "The turbine is a face of the exhaust network at the collector (at the outlets on a path without "
               "one): what follows it is its cold side, and its shaft is driven by the pressure and flow across "
               "it. The compressor raises the intake pressure; the charge pipes are drawn only, the "
               "simulator holding the charge as one volume.";
        if (configEditor_) {
            edit = PartInspector::Edit {};
            edit->key = std::uint64_t { 3 } << 60U;
            edit->heading = "TUNE";
            edit->value("Wastegate opens at", forced.wastegatePressureRatio, utf8(" \xc3\x97"), 2, 0.05, 0.01, 1.0, 6.0);
            edit->value(forced.turbochargerCount > 1U ? "Turbine flow area, each" : "Turbine flow area",
                        forced.turbineFlowAreaMm2, utf8(" mm\xc2\xb2"), 0, 50.0, 5.0, 1.0, 500'000.0);
            edit->value("Intercooler", 100.0 * forced.intercoolerEffectiveness, " %", 0, 5.0, 1.0, 0.0, 95.0);
            edit->value("Blow-off valve", forced.blowOffValveFlowAreaMm2, utf8(" mm²"), 0, 50.0, 5.0, 0.0, 500'000.0);
            edit->value("Surge (flutter): 1 on", forced.compressorSurge ? 1.0 : 0.0, "", 0, 1.0, 1.0, 0.0, 1.0);
            edit->value("Turbochargers", static_cast<double>(forced.turbochargerCount), "", 0, 1.0, 1.0, 1.0,
                        static_cast<double>(maximumTurbochargers));
            // How fast the wheel spools: the rotor's inertia (g cm2, a
            // whole number for a car's turbo) and the shaft speed its map
            // is drawn for. Each unit's, after a count share.
            const auto shownInertia = std::round(forced.shaftInertiaKgM2 * 1.0e7);
            const auto shownDesignKrpm = std::round(forced.designShaftSpeedRpm / 1'000.0);
            edit->value(forced.turbochargerCount > 1U ? "Rotor inertia, each" : "Rotor inertia", shownInertia,
                        utf8(" g\xc2\xb7" "cm\xc2\xb2"), 0, 100.0, 10.0, 1.0, 3.0e9);
            edit->value("Design shaft speed", shownDesignKrpm, " krpm", 0, 5.0, 1.0, 1.0, 2'000.0);
            // Watson & Janota's radial turbine (two nozzles in series)
            // instead of one nozzle: off by default.
            edit->value("Radial turbine flow: 1 on", forced.turbineNozzleAndRotor ? 1.0 : 0.0, "", 0, 1.0, 1.0,
                        0.0, 1.0);
            // Which turbocharger this path's turbine drives, when there is a choice.
            const auto pathId = clicked.pathId;
            const auto path = std::find_if(config.exhaustPaths.begin(), config.exhaustPaths.end(),
                [pathId](const ExhaustPathConfig& candidate) { return candidate.id == pathId; });
            const auto pathIndex = static_cast<std::size_t>(std::distance(config.exhaustPaths.begin(), path));
            const auto choosesUnit = forced.turbochargerCount > 1U && path != config.exhaustPaths.end();
            auto shownUnit = std::size_t { 0 };
            auto shownSize = 1.0;
            if (choosesUnit) {
                shownUnit = std::min<std::size_t>(path->turbocharger >= 0
                    ? static_cast<std::size_t>(path->turbocharger) : pathIndex % forced.turbochargerCount,
                    maximumTurbochargers - 1U);
                edit->value("Path " + juce::String(pathId) + " drives turbo", static_cast<double>(shownUnit + 1U),
                            "", 0, 1.0, 1.0, 1.0, static_cast<double>(forced.turbochargerCount));
                // That unit's size against the others: its air, turbine and
                // gate areas as the size, its wheels as the root (`unitSizes`).
                shownSize = std::round(forced.unitSizes[shownUnit] * 100.0) / 100.0;
                edit->value("Turbo " + juce::String(static_cast<int>(shownUnit + 1U)) + " size", shownSize,
                            utf8(" \xc3\x97"), 2, 0.1, 0.05, 0.1, 10.0);
            }
            // A pair may run sequentially: turbo 1 alone, then both (off by
            // default; `ForcedInductionConfig::sequential`).
            const auto showsSequential = forced.turbochargerCount == 2U;
            if (showsSequential) {
                edit->value("Sequential: 1 on", forced.sequential ? 1.0 : 0.0, "", 0, 1.0, 1.0, 0.0, 1.0);
                edit->value("Turbo 2 opens at", forced.sequentialSwitchRpm, " rpm", 0, 100.0, 50.0, 0.0, 30'000.0);
                edit->value("Turbo 2 pre-spool from (0 none)", forced.sequentialPreSpoolRpm, " rpm", 0, 100.0, 50.0,
                            0.0, 30'000.0);
            }
            edit->note = utf8("The wastegate pressure ratio limits the boost; the rated ratio keeps its distance to "
                              "it (the ECU's boost table moves with it). The intercooler removes that share of the "
                              "compressor's heat. A blow-off valve of 0 mm² is none; with surge on, a "
                              "throttle shut on boost without one blows the charge back through the wheel in bursts "
                              "(off by default). The running engine takes these. Another turbocharger count "
                              "shares the same total turbo out between identical units (each needs a turbine place "
                              "of its own in the exhaust: a collector), and a path given another "
                              "turbo: both restart the engine. Past its top speed line (1.3 x the design speed) "
                              "the wheel loses its efficiency fast; the ECU's overboost cut (ECU tuner) cuts the "
                              "fuel first unless it is off. Rotor "
                              "inertia: a lighter rotor spools sooner (lag); design shaft speed: the speed its "
                              "efficiency map peaks at, which also sets the default top speed line. Radial "
                              "turbine flow: the turbine passes gas as a nozzle and a rotor in series (Watson & "
                              "Janota), up to 12 % less than one nozzle at small pressure ratios and the same once "
                              "choked (off by default). With several turbochargers, a turbo's size scales that "
                              "unit from the values above (each one's at size 1): its air, turbine and gate areas "
                              "as the size, its wheels as the root, so a smaller one spins faster and spools "
                              "sooner. Its sound and its drawing stay the shared unit's. Sequential (two "
                              "turbochargers, off by default): turbo 1 runs alone at low speed; the ECU opens "
                              "turbo 2's exhaust valve at its speed on boost, and its charge valve once its "
                              "compressor holds the charge's pressure. Pre-spool lets a little gas through turbo 2 "
                              "from its speed, before its valve opens, so the switch dips less.");
            partEditor_ = [choosesUnit, pathIndex, shownInertia, shownDesignKrpm, shownUnit, shownSize, showsSequential](
                              EngineConfig& edited, const std::vector<double>& values) {
                const auto wastegate = values[0];
                const auto turbineAreaMm2 = values[1];
                const auto intercoolerPercent = values[2];
                const auto blowOffAreaMm2 = values[3];
                const auto surge = values[4] >= 0.5;
                const auto count = static_cast<std::uint32_t>(std::lround(values[5]));
                auto& turbo = edited.forcedInduction;
                const auto margin = turbo.pressureRatio - turbo.wastegatePressureRatio;
                turbo.wastegatePressureRatio = wastegate;
                turbo.pressureRatio = std::max(1.0, wastegate + margin);
                turbo.turbineFlowAreaMm2 = turbineAreaMm2;
                turbo.intercoolerEffectiveness = std::clamp(intercoolerPercent / 100.0, 0.0, 0.95);
                turbo.blowOffValveFlowAreaMm2 = std::max(0.0, blowOffAreaMm2);
                turbo.compressorSurge = surge;
                // Written only when moved: both are shown rounded.
                if (values.size() > 7U) {
                    if (std::abs(values[6] - shownInertia) >= 0.5) turbo.shaftInertiaKgM2 = values[6] * 1.0e-7;
                    if (std::abs(values[7] - shownDesignKrpm) >= 0.5) turbo.designShaftSpeedRpm = values[7] * 1'000.0;
                }
                if (values.size() > 8U) turbo.turbineNozzleAndRotor = values[8] >= 0.5;
                if (choosesUnit && values.size() > 10U && pathIndex < edited.exhaustPaths.size()
                    && count == turbo.turbochargerCount) {
                    // Written only when it changes: an authored index equal to
                    // the default is still another config, and a restart.
                    auto& editedPath = edited.exhaustPaths[pathIndex];
                    const auto now = editedPath.turbocharger >= 0
                        ? editedPath.turbocharger : static_cast<std::int32_t>(pathIndex % turbo.turbochargerCount);
                    const auto wanted = static_cast<std::int32_t>(std::lround(values[9])) - 1;
                    if (wanted != now) editedPath.turbocharger = wanted;
                    // Shown rounded: written only when moved.
                    if (std::abs(values[10] - shownSize) >= 0.005)
                        turbo.unitSizes[shownUnit] = std::clamp(values[10], 0.1, 10.0);
                }
                if (const auto first = std::size_t { choosesUnit ? 11U : 9U };
                    showsSequential && values.size() > first + 2U && count == turbo.turbochargerCount) {
                    turbo.sequential = values[first] >= 0.5;
                    turbo.sequentialSwitchRpm = std::max(0.0, values[first + 1U]);
                    turbo.sequentialPreSpoolRpm = std::max(0.0, values[first + 2U]);
                }
                // More turbos than collectors left the others without a
                // turbine: fitted on paper only (owner 2026-12-23).
                // A sequential pair shares one manifold.
                const auto unshared = turbo.sequential && !(showsSequential && values.size() > 9U
                    && values[choosesUnit ? 11U : 9U] < 0.5);
                // Counted here only: the inspector is rebuilt at every refresh.
                const auto places = !(count == 2U && unshared)
                        && (count > turbo.turbochargerCount || (count == 2U && turbo.sequential))
                    ? EngineSimulator::turbinePlaceCount(edited) : std::size_t { count };
                if (count > places)
                    return "This exhaust has room for " + std::to_string(places)
                        + (places == 1U ? " turbocharger" : " turbochargers")
                        + ": one a collector. Split its cylinders between more paths first (exhaust designer, + PATH).";
                if (count != turbo.turbochargerCount) edited = withTurbochargerCount(std::move(edited), count);
                return std::string();
            };
            edit->choice = turboChoice();
        }
        break;
    }
    case render::PartRole::supercharger: {
        const auto& forced = config.forcedInduction;
        title = "Supercharger";
        subtitle = "On intake path " + juce::String(scene_->supercharger().pathId);
        add("Drive ratio", juce::String(forced.superchargerDriveRatio, 2) + utf8(" : 1"));
        add("Impeller speed", juce::String(state.rpm * forced.superchargerDriveRatio / 1'000.0, 1) + " krpm");
        add("Pressure ratio", juce::String(state.boostPressureRatio, 2) + " (target " + juce::String(forced.pressureRatio, 2) + ")");
        add("Compressor", model_.units.text(units::Quantity::power, state.compressorPowerKw));
        if (forced.compressorInducerDiameterMm > 0.0) add("Inducer", millimetres(model_.units, forced.compressorInducerDiameterMm));
        if (forced.compressorBladeCount > 0U) add("Blades", juce::String(static_cast<int>(forced.compressorBladeCount)));
        note = "The gas solver has no compressor in its network: the supercharger raises the intake pressure by its "
               "ratio, geared to the crank. Drawn between the airbox and the throttle, with its charge pipe.";
        if (configEditor_) {
            edit = PartInspector::Edit {};
            edit->key = std::uint64_t { 4 } << 60U;
            edit->heading = "TUNE";
            edit->value("Pressure ratio", forced.pressureRatio, utf8(" \xc3\x97"), 2, 0.05, 0.01, 1.0, 6.0);
            edit->value("Drive ratio", forced.superchargerDriveRatio, utf8(" : 1"), 2, 0.1, 0.01, 0.1, 30.0);
            edit->note = "The running engine takes both.";
            partEditor_ = [](EngineConfig& edited, const std::vector<double>& values) {
                const auto ratio = values[0];
                const auto drive = values[1];
                edited.forcedInduction.pressureRatio = ratio;
                edited.forcedInduction.superchargerDriveRatio = drive;
                return std::string();
            };
        }
        break;
    }
    case render::PartRole::gearbox: {
        const auto& transmission = config.transmission;
        const auto gears = static_cast<int>(transmission.gearRatios.size());
        title = "Gearbox";
        const auto style = transmission.shiftStyle;
        subtitle = style == ShiftStyle::dualClutch ? juce::String("Dual clutch")
            : style == ShiftStyle::automatedManual ? juce::String("Automated manual, one clutch")
            : style == ShiftStyle::cvt ? juce::String(transmission.centrifugalClutch
                ? "CVT, centrifugal clutch" : "CVT, wet start clutch")
            : style == ShiftStyle::manual ? juce::String("Manual, clutch and lift")
            : juce::String("Sequential") + (transmission.quickshifter ? ", quickshifter" : "")
                + (transmission.autoBlipper ? ", auto-blipper" : "");
        const auto gear = state.gear;
        const auto variable = style == ShiftStyle::cvt;
        add("Gear", gear == -2 ? juce::String("Reverse") : gear < 0 || gear >= gears ? juce::String("Neutral")
                : variable ? juce::String("Drive") : juce::String(gear + 1) + " of " + juce::String(gears));
        if (variable && gear >= 0) {
            add("Ratio", juce::String(state.gearboxRatio, 3) + utf8(" : 1, ")
                             + juce::String(state.gearboxRatio * transmission.finalDriveRatio, 2)
                             + utf8(" : 1 overall"));
        } else if (gear >= 0 && gear < gears) {
            const auto ratio = transmission.gearRatios[static_cast<std::size_t>(gear)];
            add("Ratio", juce::String(ratio, 3) + utf8(" : 1, ") + juce::String(ratio * transmission.finalDriveRatio, 2)
                             + utf8(" : 1 overall"));
        }
        add("Input shaft", juce::String(juce::roundToInt(gear == -1 ? state.rpm : state.rpm - state.clutchSlipRpm)) + " rpm");
        add("Clutch slip", juce::String(juce::roundToInt(gear == -1 ? 0.0 : state.clutchSlipRpm)) + " rpm");
        add("Clutch capacity", juce::String(juce::roundToInt(transmission.maxClutchTorqueNm)) + utf8(" N\xc2\xb7m"));
        add("Road speed", model_.units.text(units::Quantity::speed, state.vehicleSpeedMps));
        if (state.shiftInProgress) add("Shifting", juce::String(juce::roundToInt(state.shiftProgress * 100.0)) + " %");
        using Kind = render::EngineModel3D::GearboxKind;
        const auto kind = scene_->gearbox().kind;
        note = kind == Kind::synchromesh
                ? "Each pair turns at its own ratio. The lever slides a fork on its rail, and the fork a blue collar "
                  "over the gear it locks to the output shaft, once the cone between them has matched their speeds."
            : kind == Kind::robotised
                ? "A manual gearbox without its lever: a hydraulic cylinder (copper) slides each fork on its rail, and "
                  "the fork a blue collar over the gear it locks to the output shaft."
            : kind == Kind::drum
                ? "Dogs, no synchroniser: each step of the lever turns the drum, whose copper tracks push the forks, and "
                  "the forks the blue collars onto the next gear. The gears can only be taken in order."
            : kind == Kind::dualClutch
                ? "Two gearboxes in one: the odd gears (blue) on the inner shaft, the even ones (copper) on the hollow "
                  "shaft round it, a clutch for each. The next gear is already locked; a shift only changes clutches."
            : kind == Kind::scooterVariator
                ? "No gears: the rollers (white) are thrown outwards as the crank speeds up and close the front pulley, "
                  "the belt climbs in it and sinks in the rear one against its spring. Behind, the shoes fly out to the "
                  "drum that turns the wheel."
                : "No gears: oil pressure slides one half (blue) of each pulley, and the steel belt climbs in one while "
                  "it sinks in the other. The ratio is the quotient of its two radii, at any value between the ends.";
        if (scene_->gearbox().sensorPart != render::EngineModel3D::GearboxPlacement::none)
            note << " The copper load cell on the lever feels the push and cuts the ignition.";
        if (configEditor_) {
            edit = PartInspector::Edit {};
            edit->key = std::uint64_t { 9 } << 60U;
            edit->heading = "GEARBOX";
            // Only what this gearbox has: each field writes its own setting,
            // in the order shown.
            using Box = TransmissionConfig;
            std::vector<std::function<void(Box&, double)>> writers;
            const auto field = [&edit, &writers](juce::String label, double value, juce::String unit, int decimals,
                                                 double step, double fineStep, double minimum, double maximum,
                                                 std::function<void(Box&, double)> write) {
                edit->value(std::move(label), value, std::move(unit), decimals, step, fineStep, minimum, maximum);
                writers.push_back(std::move(write));
            };
            const auto sequential = style == ShiftStyle::sequential;
            const auto cuts = sequential && transmission.quickshifter;
            // A quickshifter with its blipper never opens the clutch.
            if (!variable && !(cuts && transmission.autoBlipper))
                field(style == ShiftStyle::dualClutch ? "Hand-over" : "Clutch shift",
                      std::round(transmission.shiftDurationSeconds * 1'000.0), " ms", 0, 20.0, 5.0, 10.0, 3'000.0,
                      [](Box& box, double value) { box.shiftDurationSeconds = value / 1'000.0; });
            if (cuts)
                field("Ignition cut", std::round(transmission.quickshifterCutSeconds * 1'000.0), " ms", 0, 10.0, 1.0,
                      10.0, 500.0, [](Box& box, double value) { box.quickshifterCutSeconds = value / 1'000.0; });
            if (style == ShiftStyle::dualClutch) {
                field("Upshift retard", transmission.dualClutchUpshiftRetardDegrees, utf8("\xc2\xb0"), 0, 2.0, 1.0, 0.0,
                      40.0, [](Box& box, double value) { box.dualClutchUpshiftRetardDegrees = value; });
                // Only on an engine saved with it: at 0 % the upshift is
                // today's, and the field stays so it can be undone.
                if (transmission.dualClutchUpshiftCylinderCutFraction > 0.0) upshiftCutEngine_ = config.name;
                if (upshiftCutEngine_ == config.name)
                    field("Upshift torque cut",
                          std::round(100.0 * transmission.dualClutchUpshiftCylinderCutFraction), " %", 0, 5.0, 1.0,
                          0.0, 100.0,
                          [](Box& box, double value) { box.dualClutchUpshiftCylinderCutFraction = value / 100.0; });
            }
            if (style == ShiftStyle::manual || style == ShiftStyle::automatedManual)
                field("Torque lift", std::round(100.0 * transmission.shiftTorqueCutFraction), " %", 0, 5.0, 1.0, 0.0,
                      100.0, [](Box& box, double value) { box.shiftTorqueCutFraction = value / 100.0; });
            field("Final drive", transmission.finalDriveRatio, utf8(" : 1"), 3, 0.1, 0.01, smallestFinalDriveRatio,
                  largestFinalDriveRatio, [](Box& box, double value) { box.finalDriveRatio = value; });
            field("Clutch capacity", transmission.maxClutchTorqueNm, utf8(" N\xc2\xb7m"),
                  transmission.maxClutchTorqueNm < 20.0 ? 1 : 0, 10.0, 1.0, 0.1, 10'000'000.0,
                  [](Box& box, double value) { box.maxClutchTorqueNm = value; });
            if (variable) {
                // The variator's ends are the first and the last "gear".
                field("Lowest ratio", transmission.gearRatios.front(), utf8(" : 1"), 3, 0.05, 0.005, 0.05, 25.0,
                      [](Box& box, double value) { box.gearRatios.front() = value; });
                field("Tallest ratio", transmission.gearRatios.back(), utf8(" : 1"), 3, 0.05, 0.005, 0.05, 25.0,
                      [](Box& box, double value) { box.gearRatios.back() = value; });
            }
            // Shown as they work out where the engine leaves them to its idle
            // and its limiter; written only when moved.
            const auto moved = [](double shown, auto write) -> std::function<void(Box&, double)> {
                return [shown, write](Box& box, double value) {
                    if (std::abs(value - shown) > 1.0e-6 * std::max(1.0, std::abs(shown))) write(box, value);
                };
            };
            if (variable) {
                VariatorInput input;
                input.idleRpm = config.idleRpm;
                input.revLimitRpm = config.ignition.revLimitRpm;
                const auto litres = engineDisplacementLitres(config);
                if (transmission.centrifugalClutch) {
                    const auto fitted = std::round(10.0 * VariatorControl::rollerMassGramsFor(
                        0.85 * config.ignition.revLimitRpm, litres)) / 10.0;
                    const auto mass = transmission.variatorRollerMassGrams > 0.0 ? transmission.variatorRollerMassGrams
                                                                                : fitted;
                    field("Rollers, each of six", mass, " g", 1, 0.5, 0.1, 0.01, 100'000.0,
                          moved(mass, [](Box& box, double value) { box.variatorRollerMassGrams = value; }));
                    field("Rear spring", std::round(100.0 * transmission.variatorSpringForceRatio), " %", 0, 10.0, 1.0,
                          5.0, 2'000.0, [](Box& box, double value) { box.variatorSpringForceRatio = value / 100.0; });
                    const auto bites = std::round(VariatorControl::centrifugalEngageRpm(
                        transmission.centrifugalClutchEngageRpm, config.idleRpm));
                    field("Clutch bites at", bites, " rpm", 0, 100.0, 10.0, std::ceil(1.05 * config.idleRpm), 20'000.0,
                          moved(bites, [](Box& box, double value) { box.centrifugalClutchEngageRpm = value; }));
                    input.rollerWeights = true;
                    input.rollerMassGrams = transmission.variatorRollerMassGrams;
                    input.springForceRatio = transmission.variatorSpringForceRatio;
                    input.displacementLitres = litres;
                    input.centrifugalLockRpm = VariatorControl::centrifugalLockRpm(
                        transmission.centrifugalClutchEngageRpm, config.idleRpm);
                } else {
                    input.cruiseRpm = transmission.variatorCruiseRpm;
                    input.fullThrottleRpm = transmission.variatorFullThrottleRpm;
                }
                const auto cruise = std::round(VariatorControl::targetEngineRpm(input));
                input.driverThrottle = 1.0;
                const auto full = std::round(VariatorControl::targetEngineRpm(input));
                if (transmission.centrifugalClutch) {
                    add("Holds", juce::String(cruise, 0) + " rpm foot-light, " + juce::String(full, 0) + " flat out");
                } else {
                    field("Held foot-light", cruise, " rpm", 0, 100.0, 10.0, config.idleRpm, 50'000.0,
                          moved(cruise, [](Box& box, double value) { box.variatorCruiseRpm = value; }));
                    field("Held flat out", full, " rpm", 0, 100.0, 10.0, config.idleRpm, 50'000.0,
                          moved(full, [](Box& box, double value) { box.variatorFullThrottleRpm = value; }));
                }
            } else {
                // The automatic driver's shift points (0: placed from the
                // power curve and the redline, as before).
                field("Auto upshift", std::round(transmission.automaticUpshiftRpm), " rpm", 0, 100.0, 10.0, 0.0,
                      50'000.0, [](Box& box, double value) { box.automaticUpshiftRpm = value; });
                field("Auto downshift", std::round(transmission.automaticDownshiftRpm), " rpm", 0, 100.0, 10.0, 0.0,
                      30'000.0, [](Box& box, double value) { box.automaticDownshiftRpm = value; });
                // How many forward gears, typed in, with no cap (owner,
                // 2026-11-14). A new count restarts the engine: first and top
                // keep their ratios and the gears between are spread with an
                // equal step, as a gearbox's are.
                edit->value("Forward gears", static_cast<double>(gears), "", 0, 1.0, 1.0, 1.0, 1.0e6);
                // validateEngineConfig's bounds: a truck's first gear is 16.7.
                for (int index = 0; index < gears; ++index)
                    edit->value("Gear " + juce::String(index + 1),
                                transmission.gearRatios[static_cast<std::size_t>(index)], utf8(" : 1"), 3, 0.05, 0.005,
                                0.05, 25.0);
            }
            juce::String about;
            if (style == ShiftStyle::manual)
                about << "Clutch shift: the time the clutch is out. Torque lift: how much of the throttle is let go "
                         "meanwhile. ";
            else if (style == ShiftStyle::automatedManual)
                about << "Clutch shift: the torque gap of an upshift. Torque lift: how much of the throttle is cut "
                         "meanwhile. ";
            else if (style == ShiftStyle::dualClutch)
                about << "Hand-over: how long one clutch takes over from the other. Upshift retard: how late the ECU "
                         "lights the engine meanwhile, every other firing left to burn in the exhaust (the growl of "
                         "an upshift); 0 turns both off. "
                      << (upshiftCutEngine_ == config.name
                             ? "Upshift torque cut: the injections lost instead, from an older version; 0 % for "
                               "today's upshift. " : "");
            else if (sequential)
                about << (cuts ? "Ignition cut: the quickshifter's, on the way up. " : "")
                      << (cuts && transmission.autoBlipper ? "" : "Clutch shift: the time a shift made with the clutch "
                                                                  "takes. ");
            if (variable && transmission.centrifugalClutch)
                about << "Rollers: lighter ones let the engine rev higher before the belt climbs, heavier ones hold "
                         "it lower. Rear spring: a stiffer one (over 100 %) raises the speed held. Both go as the "
                         "square root. Clutch bites at: where the shoes touch the drum; they hold fully at 1.35 x "
                         "that. Rollers too light hold past the limiter and the belt never climbs. ";
            else if (variable)
                about << "Held foot-light and flat out: the engine speeds the belt is moved to keep, the pedal "
                         "between them. ";
            else
                about << "Auto upshift and downshift: where the automatic driver changes up flat out and down on a "
                         "coast; 0 places them from the power curve and the redline. ";
            edit->note = about
                + (variable ? "Lowest and tallest ratio: the belt's two ends, input over output; the final drive "
                              "multiplies them. "
                            : "Ratios: input over output, the final drive multiplies each; the next gear must be "
                              "taller (a smaller ratio). ")
                + "Clutch capacity: the most torque the engaged clutch carries before it slips (hot, it carries "
                  "less). The running engine takes them, in the gear it is in.";
            const auto index = style == ShiftStyle::manual ? 0 : style == ShiftStyle::dualClutch ? 3
                : style == ShiftStyle::cvt ? (transmission.centrifugalClutch ? 5 : 4)
                : style == ShiftStyle::automatedManual ? 6
                : transmission.autoBlipper ? 2 : 1;
            edit->choice = PartInspector::Edit::Choice {
                { "Manual", "Quickshifter", "QS + blipper", "Dual clutch", "CVT", "CVT, scooter",
                  "Automated manual" },
                "How a gear change is made. Manual: the clutch dips and the throttle lifts. Quickshifter: a "
                "sequential box, clutch left in, the ignition cut while the dogs change on the way up. "
                "QS + blipper: the same, and the throttle blipped to the lower gear's speed on the way down. "
                "Dual clutch: one clutch hands the drive to the other with no gap, and blips down. "
                "CVT: a belt variator between the first and the last gear's ratios, holding the engine at a "
                "speed set by the pedal; it starts on a wet clutch that creeps (CVT) or a centrifugal one that "
                "idles free (CVT, scooter). Automated manual: one clutch, worked for you (no pedal); an "
                "upshift opens it and cuts the torque for the Clutch shift time, so the drive pauses, and "
                "it blips down.",
                index };
            // Another gearbox has other parts: it stays the one selected.
            partChoiceSelects_ = render::PartRole::gearbox;
            partChoice_ = [](EngineConfig& edited, int choice) {
                auto& box = edited.transmission;
                // Each kind starts with its own time, unless it was changed.
                constexpr auto usual = TransmissionConfig {}.shiftDurationSeconds;
                constexpr auto handOver = TransmissionConfig::dualClutchHandOverSeconds;
                if (choice == 3 && box.shiftStyle != ShiftStyle::dualClutch && box.shiftDurationSeconds == usual)
                    box.shiftDurationSeconds = handOver;
                else if (choice != 3 && box.shiftStyle == ShiftStyle::dualClutch
                         && box.shiftDurationSeconds == handOver)
                    box.shiftDurationSeconds = usual;
                box.shiftStyle = choice == 0 ? ShiftStyle::manual
                    : choice == 3 ? ShiftStyle::dualClutch
                    : choice == 4 || choice == 5 ? ShiftStyle::cvt
                    : choice == 6 ? ShiftStyle::automatedManual : ShiftStyle::sequential;
                if (choice == 1 || choice == 2) box.quickshifter = true;
                if (choice >= 1 && choice <= 3) box.autoBlipper = choice != 1;
                if (choice == 4 || choice == 5) box.centrifugalClutch = choice == 5;
            };
            partEditor_ = [this, counted = !variable, writers = std::move(writers)](EngineConfig& edited,
                                                                                    const std::vector<double>& values) {
                auto& box = edited.transmission;
                const auto first = writers.size() + (counted ? 1U : 0U);
                if (values.size() != first + (counted ? box.gearRatios.size() : 0U) || box.gearRatios.empty())
                    return std::string("The gearbox changed meanwhile.");
                for (std::size_t at = 0; at < writers.size(); ++at) writers[at](box, values[at]);
                if (!counted) {
                    if (box.gearRatios.back() > box.gearRatios.front())
                        return std::string("The tallest ratio must be the smaller of the two.");
                    return std::string();
                }
                if (box.automaticUpshiftRpm > 0.0 && box.automaticDownshiftRpm >= box.automaticUpshiftRpm)
                    return std::string("The automatic driver must change down below where it changes up.");
                {
                    const auto typed = values[first - 1U];
                    if (!std::isfinite(typed) || typed < 1.0 || typed != std::floor(typed))
                        return std::string("A gearbox has a whole number of forward gears, one or more.");
                    const auto count = static_cast<std::size_t>(typed);
                    if (count != box.gearRatios.size()) {
                        box.gearRatios = spreadGearRatios(box.gearRatios, count);
                        // The gearbox stays the one selected.
                        partEditSelects_ = render::PartRole::gearbox;
                        return std::string();
                    }
                }
                for (std::size_t gearIndex = 0; gearIndex < box.gearRatios.size(); ++gearIndex) {
                    box.gearRatios[gearIndex] = values[first + gearIndex];
                    // Each gear taller than the one below: the scheduler and
                    // the shift protection count on it.
                    if (gearIndex > 0 && box.gearRatios[gearIndex] >= box.gearRatios[gearIndex - 1])
                        return "Gear " + std::to_string(gearIndex + 1) + " must be taller (a smaller ratio) than gear "
                            + std::to_string(gearIndex) + ".";
                }
                return std::string();
            };
        }
        break;
    }
    case render::PartRole::camshaft:
        title = identity.cylinder < 0 ? "Timing drive" : identity.exhaust ? "Exhaust camshaft" : "Intake camshaft";
        subtitle = "Turns at half the crank's speed";
        if (live != nullptr) {
            add("Intake cam advance", juce::String(live->intakeValveAdvanceDegrees, 1) + utf8("° crank"));
            add("Exhaust cam advance", juce::String(live->exhaustValveAdvanceDegrees, 1) + utf8("° crank"));
        }
        if (vtecCamsFitted(config)) add("VTEC high cam", state.vtecHighCylinderMask != 0U ? "engaged" : "off");
        // A cam phaser: the advance it turns the cams to, at idle, in the
        // midrange and at the redline, every camshaft alike. Fitted, it
        // starts at no advance, so nothing changes until a figure is typed.
        if (configEditor_ && config.cycle == EngineCycle::fourStroke) {
            const auto& cams = config.banks.empty() ? config.camshafts : config.banks.front().camshafts;
            const auto& control = cams.continuousControl;
            edit = PartInspector::Edit {};
            edit->key = std::uint64_t { 10 } << 60U;
            edit->heading = "CAM PHASER";
            const std::array<double, 3> speeds { config.idleRpm, std::round(0.6 * config.redlineRpm / 50.0) * 50.0,
                                                 config.redlineRpm };
            std::array<double, 6> shown {};
            if (control.enabled) {
                edit->value("Response", control.responseFrequencyHz, " Hz", 1, 1.0, 0.5, 0.1, 100.0);
                for (std::size_t at = 0; at < speeds.size(); ++at) {
                    const auto sample = interpolateValveControl(control, speeds[at], 1.0);
                    shown[at] = std::round(sample.intakeAdvanceDegrees * 10.0) / 10.0;
                    shown[at + 3U] = std::round(sample.exhaustAdvanceDegrees * 10.0) / 10.0;
                }
                for (std::size_t at = 0; at < 6U; ++at)
                    edit->value(juce::String(at < 3U ? "Intake at " : "Exhaust at ")
                                    + juce::String(juce::roundToInt(speeds[at % 3U])) + " rpm",
                                shown[at], utf8("\xc2\xb0"), 1, 2.0, 0.5, -90.0, 90.0);
            }
            edit->note = control.enabled
                ? juce::String("Crank degrees the phaser turns each cam ahead of its centreline (negative: "
                               "retarded), read at full load; between the speeds it follows a straight line. The "
                               "response is how fast it gets there. A figure typed in replaces the phaser's map "
                               "with these three speeds, at every load, on every camshaft. The running engine "
                               "takes it.")
                : juce::String("No phaser: the cams stay at their centrelines.");
            edit->choice = PartInspector::Edit::Choice {
                { "No cam phaser", "Cam phaser" },
                "A hydraulic phaser on the intake and exhaust camshafts, turning them ahead or behind with the speed "
                "(VVT). Fitted at no advance, so the engine is unchanged until its figures are set.",
                control.enabled ? 1 : 0 };
            partChoice_ = [speeds](EngineConfig& edited, int index) {
                const auto fit = [&](CamshaftConfig& cam) {
                    auto& own = cam.continuousControl;
                    own.enabled = index == 1;
                    if (own.enabled && own.samples.empty())
                        for (const auto rpm : speeds) own.samples.push_back({ rpm, 1.0, 0.0, 0.0, 1.0 });
                };
                fit(edited.camshafts);
                for (auto& bank : edited.banks) fit(bank.camshafts);
            };
            if (control.enabled) {
                partEditor_ = [speeds, shown, hzNow = control.responseFrequencyHz](EngineConfig& edited,
                                                                                    const std::vector<double>& values) {
                    if (values.size() != 7U) return std::string("The phaser changed meanwhile.");
                    auto typed = false;
                    for (std::size_t at = 0; at < 6U; ++at) typed = typed || values[1U + at] != shown[at];
                    if (std::isnan(values[0]) || values[0] < 0.1 || values[0] > 100.0)
                        return std::string("A phaser answers at 0.1 to 100 Hz.");
                    if (!(speeds[0] < speeds[1] && speeds[1] < speeds[2]))
                        return std::string("The idle, midrange and redline speeds must rise.");
                    const auto write = [&](CamshaftConfig& cam) {
                        auto& own = cam.continuousControl;
                        if (values[0] != hzNow) own.responseFrequencyHz = values[0];
                        if (!typed) return;
                        own.samples.clear();
                        for (const auto load : { 0.0, 1.0 })
                            for (std::size_t at = 0; at < speeds.size(); ++at)
                                own.samples.push_back({ speeds[at], load, values[1U + at], values[4U + at], 1.0 });
                    };
                    write(edited.camshafts);
                    for (auto& bank : edited.banks) write(bank.camshafts);
                    return std::string();
                };
            }
        }
        break;
    case render::PartRole::sparkPlug:
        title = "Spark plugs";
        subtitle = "The spark shows under the strobe";
        add("Spark advance", juce::String(state.ignitionAdvanceDegrees, 1) + utf8("° before TDC"));
        add("Spark", state.ecuSparkEnabled ? "on" : "cut");
        add("Plugs per cylinder", juce::String(static_cast<int>(config.combustionCalibration.ignitionSiteCount)));
        if (configEditor_) {
            edit = PartInspector::Edit {};
            edit->key = std::uint64_t { 15 } << 60U;
            edit->heading = "IGNITION";
            edit->value("Plugs per cylinder", static_cast<double>(config.combustionCalibration.ignitionSiteCount), "",
                        0, 1.0, 1.0, 1.0, 4.0);
            edit->value("Limiter cut", std::round(config.ignition.limiterDurationSeconds * 1'000.0), " ms", 0, 10.0,
                        1.0, 5.0, 2'000.0);
            edit->note = "Plugs per cylinder: each lights its own flame kernel, so the charge burns sooner (twin "
                         "spark: a big bore or a slow chamber). Limiter cut: how long the hard rev limiter cuts once "
                         "it trips; where it trips is the ECU tuner's, and whether the fuel is cut with the spark "
                         "is the Audio workshop's. Both restart the engine.";
            partEditor_ = [](EngineConfig& edited, const std::vector<double>& values) {
                if (values.size() < 2U) return std::string("The ignition changed meanwhile.");
                const auto plugs = values[0];
                if (!std::isfinite(plugs) || plugs < 1.0 || plugs > 4.0 || plugs != std::floor(plugs))
                    return std::string("A cylinder has one to four spark plugs.");
                edited.combustionCalibration.ignitionSiteCount = static_cast<std::uint32_t>(plugs);
                edited.ignition.limiterDurationSeconds = values[1] / 1'000.0;
                return std::string();
            };
        }
        break;
    case render::PartRole::throttlePlate:
        title = "Throttle";
        add("Opening", juce::String(juce::roundToInt(100.0 * state.throttle)) + " %");
        break;
    case render::PartRole::nitrous:
        title = "Nitrous kit";
        add("Shot", model_.units.text(units::Quantity::power, config.nitrous.shotKw, 0));
        add("Spraying", state.nitrousSpraying ? "yes" : "no");
        break;
    case render::PartRole::duct: {
        const auto& duct = scene_->ducts()[static_cast<std::size_t>(identity.duct)];
        switch (duct.kind) {
        case render::DuctKind::exhaustComponent: title = exhaustComponentName(duct.componentType); break;
        case render::DuctKind::exhaustFeeder: title = "Junction"; break;
        case render::DuctKind::intakeRunner: title = "Intake runner"; break;
        case render::DuctKind::intakePlenum: title = "Plenum"; break;
        case render::DuctKind::intakeThrottle: title = "Throttle body"; break;
        case render::DuctKind::intakeAirbox: title = "Airbox"; break;
        case render::DuctKind::intakeInletDuct: title = "Air inlet"; break;
        }
        // A two-stroke's runner is its transfer duct, its throttle the reed
        // block and carburettor, its inlet duct the boot to the airbox.
        if (config.cycle == EngineCycle::twoStroke) {
            if (duct.kind == render::DuctKind::intakeRunner) title = "Transfer duct";
            else if (duct.kind == render::DuctKind::intakeThrottle) title = "Reed block";
            else if (duct.kind == render::DuctKind::intakeInletDuct) title = "Intake boot";
        }
        const auto exhaust = duct.kind == render::DuctKind::exhaustComponent || duct.kind == render::DuctKind::exhaustFeeder;
        if (duct.kind == render::DuctKind::exhaustFeeder) edit = joinEdit(duct.pathId);
        if (duct.kind == render::DuctKind::exhaustComponent && configEditor_) {
            if (const auto size = exhaustComponentSize(config, duct.pathId, duct.elementId)) {
                edit = PartInspector::Edit {};
                edit->key = (static_cast<std::uint64_t>(duct.pathId) << 32U) | duct.elementId;
                // A collector, splitter, crossover or outlet at 0 has no
                // length: a junction lumped where the pipes meet, an open end.
                const auto type = duct.componentType;
                const auto mayHaveNone = type == ExhaustComponentType::merge || type == ExhaustComponentType::splitter
                    || type == ExhaustComponentType::crossover || type == ExhaustComponentType::outlet;
                edit->length("Length", size->lengthMm, 10.0, 1.0, mayHaveNone ? 0.0 : 10.0, 30'000.0).editable
                    = size->lengthEditable;
                edit->length("Diameter", size->diameterMm, 1.0, 0.1, 4.0, 3'000.0);
                edit->note = mayHaveNone ? "Length 0: no length, the pipes meet at a point (an outlet is then the "
                                           "open end of the pipe before it). "
                                         : "";
                edit->note += "The shortest element sets the time step of the whole exhaust: one under about "
                              "50 mm can take the engine below real time.";
                if (size->sharedByPrimaries)
                    edit->note += " The configuration gives the primaries of a path one size: all of them change.";
                edit->choice = turboChoice();
            }
        }
        std::optional<IntakePart> intakePart;
        if (duct.kind == render::DuctKind::intakeRunner) intakePart = IntakePart::runner;
        else if (duct.kind == render::DuctKind::intakePlenum) intakePart = IntakePart::plenum;
        else if (duct.kind == render::DuctKind::intakeThrottle) intakePart = IntakePart::throttle;
        if (intakePart && configEditor_) {
            if (const auto size = intakePartSize(config, duct.pathId, *intakePart, cylinderIndex)) {
                const auto part = *intakePart;
                const auto pathId = duct.pathId;
                edit = PartInspector::Edit {};
                edit->key = (std::uint64_t { 5 } << 60U) | (static_cast<std::uint64_t>(pathId) << 32U)
                    | (static_cast<std::uint64_t>(part) << 16U) | (part == IntakePart::runner ? cylinderIndex : 0U);
                if (part == IntakePart::runner) {
                    edit->length("Length", size->first, 10.0, 1.0, 5.0, 10'000.0);
                    edit->length("Diameter", size->second, 1.0, 0.1, 2.5, 750.0);
                    if (size->sharedByRunners)
                        edit->note = "The configuration gives the runners of a path one size: all of them change.";
                } else if (part == IntakePart::plenum) {
                    edit->value("Volume", size->first, " L", 2, 0.1, 0.01, smallestPlenumVolumeLitres, 6'000.0);
                } else {
                    edit->length("Bore", size->first, 1.0, 0.1, smallestThrottleDiameterMm, 750.0);
                }
                // A carburettor is its throttle bore: its jets are tuned there.
                const auto tune = part == IntakePart::throttle ? carburettorTune(config, pathId) : std::nullopt;
                auto coefficient = 0.80;
                for (const auto& path : config.intakePaths)
                    if (path.id == pathId) coefficient = path.geometry.carburettor.jetDischargeCoefficient;
                // A jet as the hole Dellorto and Keihin stamp, hundredths of a
                // millimetre; the configuration keeps the flow number.
                const auto hole = [coefficient](double flowNumber) {
                    return jetHoleHundredthsMm(flowNumber, coefficient);
                };
                if (tune) {
                    title = "Carburettor";
                    edit->heading = "JETTING";
                    edit->value("Main jet", std::round(hole(tune->mainJetFlowNumber)), " hole", 0, 2.0, 1.0,
                                std::ceil(hole(5.0)), std::floor(hole(5'000.0)));
                    edit->value("Pilot jet", std::round(hole(tune->pilotJetFlowNumber)), " hole", 0, 2.0, 1.0,
                                std::ceil(hole(1.0)), std::floor(hole(2'000.0)));
                    edit->value("Needle clip", tune->needleClipPosition, {}, 0, 1.0, 1.0, 1.0, 5.0);
                    edit->value("Air screw", tune->airScrewTurns, " turns out", 2, 0.25, 0.125, 0.0, 5.0);
                    edit->value("Idle screw", tune->idleScrewTurns, " turns in", 2, 0.25, 0.125, 0.0,
                                carburettorMaximumIdleScrewTurns);
                    add("Main jet, Mikuni", ui::fixed(tune->mainJetFlowNumber, 0));
                    add("Pilot jet, Mikuni", juce::String(tune->pilotJetFlowNumber, 1));
                    edit->note = "Jets as the hole a Dellorto or Keihin jet is stamped with, in hundredths of a "
                                 "millimetre; the Mikuni rows are the flow number (cc/min at one metre of head) "
                                 "the same hole passes. The main meters from about a quarter throttle up, the "
                                 "pilot at and just off idle, the needle between them (clip 1 richest, 5 "
                                 "leanest); turning the air screw out leans the pilot. The idle screw holds "
                                 "the slide open with the throttle shut: there is no idle governor, so "
                                 "turning it in raises the idle and out lowers it. A new bore scales the "
                                 "main jet with the throat's area, so the mixture holds. Every carburettor "
                                 "changes alike. The running engine takes them.";
                }
                // The plate's own lags, the engine's every plate: 100 ms both
                // ways unless set (EngineConfig::throttleOpeningTimeConstantS).
                const auto lags = part == IntakePart::throttle && config.fuel != FuelType::diesel;
                const auto openingMs = 1'000.0 * config.throttleOpeningTimeConstantS.value_or(0.1);
                const auto closingMs = 1'000.0 * config.throttleClosingTimeConstantS.value_or(0.1);
                if (lags) {
                    edit->value("Opening lag", openingMs, " ms", 0, 10.0, 1.0, 0.0, 2'000.0);
                    edit->value("Closing lag", closingMs, " ms", 0, 10.0, 1.0, 0.0, 2'000.0);
                    edit->note += juce::String(edit->note.isEmpty() ? "" : " ")
                        + "Opening and closing lag: how the plate follows the pedal and the ECU, a time constant (it "
                          "covers 90 % of its travel in 2.3 times it); 0 follows at once.";
                }
                partEditor_ = [part, pathId, cylinderIndex, carburetted = tune.has_value(), hole, coefficient, lags,
                               openingMs, closingMs](EngineConfig& edited, const std::vector<double>& values) {
                    if (lags && values.size() >= 3U) {
                        // Left as shown, a lag stays unset.
                        const auto opening = values[values.size() - 2U];
                        const auto closing = values[values.size() - 1U];
                        if (std::abs(opening - openingMs) >= 0.5) edited.throttleOpeningTimeConstantS = opening / 1'000.0;
                        if (std::abs(closing - closingMs) >= 0.5) edited.throttleClosingTimeConstantS = closing / 1'000.0;
                    }
                    if (part == IntakePart::runner)
                        return resizeIntakePart(edited, pathId, part, cylinderIndex, values[0], values[1]);
                    if (!carburetted || values.size() < 6U)
                        return resizeIntakePart(edited, pathId, part, cylinderIndex, values[0]);
                    // A two-stroke has one per cylinder, bored and jetted alike.
                    const auto before = carburettorTune(edited, pathId);
                    std::string error;
                    const auto paths = edited.intakePaths;
                    for (const auto& path : paths)
                        if (carburettorTune(edited, path.id))
                            if (error = resizeIntakePart(edited, path.id, part, cylinderIndex, values[0]); !error.empty())
                                return error;
                    const auto after = carburettorTune(edited, pathId);
                    if (!before || !after) return std::string { "The carburettor is gone." };
                    // A hole left as shown keeps its flow number, the main's
                    // as the new bore scaled it.
                    const auto jet = [&](double shown, double was, double now) {
                        return std::abs(shown - std::round(hole(was))) < 0.5 ? now
                                                                              : jetFlowNumberForHole(shown, coefficient);
                    };
                    const CarburettorTune tuned { jet(values[1], before->mainJetFlowNumber, after->mainJetFlowNumber),
                                                  jet(values[2], before->pilotJetFlowNumber, after->pilotJetFlowNumber),
                                                  values[3], values[4], values[5] };
                    for (const auto& path : paths)
                        if (carburettorTune(edited, path.id))
                            if (error = tuneCarburettor(edited, path.id, tuned); !error.empty()) return error;
                    return error;
                };
                // The throttle body carries the fuel system (it is the
                // carburettor, when there is one) and what it breathes from
                // (a pod filter or trumpets are drawn on its mouth).
                if (part == IntakePart::throttle) {
                    edit->choice = fuelSystemChoice(false);
                    edit->secondChoice = intakeStyleChoice(true);
                }
            }
        }
        if ((duct.kind == render::DuctKind::intakeAirbox || duct.kind == render::DuctKind::intakeInletDuct)
            && configEditor_) {
            edit = PartInspector::Edit {};
            edit->key = (std::uint64_t { 14 } << 60U) | (static_cast<std::uint64_t>(duct.pathId) << 32U);
            edit->heading = "INTAKE";
            edit->restarts = true;
            edit->choice = intakeStyleChoice(false);
            // Its size: the airbox's volume, the inlet duct's length and bore.
            const auto pathId = duct.pathId;
            const auto box = duct.kind == render::DuctKind::intakeAirbox;
            if (const auto size = intakePartSize(config, pathId, box ? IntakePart::airbox : IntakePart::inletDuct);
                size && size->first > 0.0) {
                if (box) {
                    edit->value("Volume", size->first, " L", 2, 0.5, 0.05, 0.05, 12'000.0);
                } else {
                    edit->length("Length", size->first, 10.0, 1.0, 10.0, 25'000.0);
                    edit->length("Diameter", size->second, 2.0, 0.5, 5.0, 2'500.0);
                }
                edit->note = box ? "The airbox's volume: with the inlet duct, a Helmholtz resonator ahead of the "
                                   "throttle, which sets the intake's low note and a hump in the torque. The engine "
                                   "restarts to take it."
                                 : "The duct the air comes in by, ahead of the airbox or the throttle; its diameter "
                                   "is the throttle's bore until set. The engine restarts to take it.";
                const auto part = box ? IntakePart::airbox : IntakePart::inletDuct;
                const auto shown = *size;
                partEditor_ = [pathId, part, shown](EngineConfig& edited, const std::vector<double>& values) {
                    if (values.size() < (part == IntakePart::airbox ? 1U : 2U))
                        return std::string("The intake changed meanwhile.");
                    // Left as shown, a field stays as it was.
                    const auto first = std::abs(values[0] - shown.first) < 1.0e-6 ? shown.first : values[0];
                    const auto second = part == IntakePart::airbox ? 0.0
                        : std::abs(values[1] - shown.second) < 1.0e-6 ? shown.second : values[1];
                    return resizeIntakePart(edited, pathId, part, 0, first, second);
                };
            }
        }
        subtitle = (exhaust ? "Exhaust path " : "Intake path ") + juce::String(duct.pathId);
        if (duct.kind == render::DuctKind::intakeRunner) subtitle = cylinderName;
        if (duct.authoredLengthMm > 1.0F) {
            add("Length", millimetres(model_.units, duct.authoredLengthMm));
            // A pipe too short to reach its ends between the placed parts is
            // drawn longer than the solver's: the inspector says by how much
            // (audit R02).
            const auto drawn = render::polylineLength(duct.centreline);
            if (drawn > 1.03F * duct.authoredLengthMm)
                add("Drawn", millimetres(model_.units, drawn) + " (stretched to reach)");
            // A long one is drawn short of its length: the sound keeps it all.
            else if (duct.foldedMm > 1.0F)
                add("Drawn", millimetres(model_.units, drawn) + " (drawn shorter: "
                                 + millimetres(model_.units, duct.foldedMm) + " left out)");
        }
        if (exhaust) {
            for (const auto& path : config.exhaustPaths) {
                if (path.id != duct.pathId) continue;
                const auto network = path.network ? *path.network : makeEditableExhaustNetwork(path, config.cylinders);
                for (const auto& component : network.components) {
                    if (component.id != duct.elementId || duct.kind != render::DuctKind::exhaustComponent) continue;
                    add("Diameter", millimetres(model_.units, component.diameterMm));
                    if (component.volumeLitres > 0.0) add("Volume", juce::String(component.volumeLitres, 2) + " L");
                }
            }
        }
        if (duct.kind == render::DuctKind::intakePlenum || duct.kind == render::DuctKind::intakeAirbox)
            for (const auto& path : config.intakePaths)
                if (path.id == duct.pathId)
                    add("Volume", juce::String(duct.kind == render::DuctKind::intakePlenum ? path.geometry.plenumVolumeLitres
                                                                                         : path.geometry.airboxVolumeLitres, 2)
                                      + " L");
        // The solver's gas in it, at the angle the view shows.
        const auto index = static_cast<std::size_t>(identity.duct);
        if (index < gasFieldBinding_.size() && gasFieldBinding_[index] >= 0) {
            const auto& element = gasField_.elements[static_cast<std::size_t>(gasFieldBinding_[index])];
            const auto ambient = static_cast<float>(gasField_.ambientPressurePa);
            float low = 1.0e9F, high = -1.0e9F, gas = 0.0F, wall = 0.0F;
            for (std::size_t s = 0; s < element.sampleCount; ++s) {
                low = std::min(low, element.pressurePa[s] - ambient);
                high = std::max(high, element.pressurePa[s] - ambient);
                gas += element.gasTemperatureK[s];
                wall = std::max(wall, element.wallTemperatureK[s]);
            }
            if (element.sampleCount > 0) {
                // A difference to ambient: converted, never offset again.
                const auto& unitFormat = model_.units;
                auto difference = unitFormat;
                difference.preferences.pressureReference = units::PressureReference::absolute;
                const auto pressureUnit = difference.symbol(units::Quantity::pressure);
                const auto signedPressure = [&difference](float pa) {
                    return (pa >= 0.0F ? "+" : "")
                        + difference.value(units::Quantity::pressure, static_cast<double>(pa) / 1'000.0,
                                           difference.preferences.of(units::Quantity::pressure).decimals + 1);
                };
                add("Pressure vs ambient", element.sampleCount > 1
                        ? signedPressure(low) + " to " + signedPressure(high) + " " + pressureUnit
                        : signedPressure(low) + " " + pressureUnit);
                add("Gas temperature", unitFormat.text(units::Quantity::temperature,
                    static_cast<double>(gas / static_cast<float>(element.sampleCount)) - 273.15));
                if (wall > 0.0F)
                    add("Wall temperature", unitFormat.text(units::Quantity::temperature, static_cast<double>(wall) - 273.15));
                add("Solver cells", juce::String(static_cast<int>(element.sampleCount)));
            }
        }
        break;
    }
    }
    inspector_.show(title, subtitle, std::move(rows), note);
    inspector_.setEdit(std::move(edit));
}

void EngineViewport::updateScope() {
    if (!scene_ || !gasProbeSource_ || selectedPart_ < 0) return;
    const auto identity = scene_->identify(static_cast<std::uint16_t>(selectedPart_));
    const auto index = static_cast<std::size_t>(std::max(0, identity.duct));
    if (identity.role != render::PartRole::duct || index >= gasFieldBinding_.size() || gasFieldBinding_[index] < 0) return;
    const auto element = gasFieldBinding_[index];
    const auto count = static_cast<int>(gasField_.elements[static_cast<std::size_t>(element)].sampleCount);
    if (count == 0) return;
    const auto sample = static_cast<std::uint8_t>(std::clamp(static_cast<int>(probeStation_ * static_cast<float>(count)), 0, count - 1));
    if (!gasProbeSource_(element, sample, gasProbe_) || gasProbe_.element != element || gasProbe_.sample != sample) return;
    PartInspector::Scope scope;
    scope.kpa.resize(GasProbeTrace::bins);
    for (std::size_t bin = 0; bin < GasProbeTrace::bins; ++bin) {
        const auto pressure = gasProbe_.pressurePa[bin];
        scope.kpa[bin] = pressure > 0.0F ? (pressure - static_cast<float>(gasProbe_.ambientPressurePa)) / 1'000.0F
                                         : std::numeric_limits<float>::quiet_NaN();
    }
    scope.latestBin = gasProbe_.latestBin;
    scope.cycleDegrees = gasProbe_.cycleDegrees;
    scope.caption = count > 1 ? "Pressure, cell " + juce::String(sample + 1) + " of " + juce::String(count)
                                    + ", at every solver step"
                              : juce::String("Pressure, at every solver step");
    inspector_.setScope(std::move(scope));
}

void EngineViewport::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) {
    if (!scene_ || (wheelModifierActive_ && wheelModifierActive_())) {
        juce::Component::mouseWheelMove(event, wheel);
        return;
    }
    auto orbit = goal();
    const auto home = presetOrbit(view_).distance;
    orbit.distance = std::clamp(orbit.distance * std::exp(-wheel.deltaY * 0.9F), 0.15F * home, 8.0F * home);
    setGoal(orbit, 0.08F);
}

void EngineViewport::mouseDoubleClick(const juce::MouseEvent&) { applyView(view_, true); }

std::optional<std::array<AcousticPoint3M, 2>> EngineViewport::cameraMicrophones() const {
    if (!settings_.cameraMicrophone || tracksideMicrophone_ || !scene_ || context_.getTargetComponent() == nullptr)
        return std::nullopt;
    // Where the camera is going: the sound glides there on its own.
    const auto orbit = goal();
    const auto eye = orbitEye(orbit.target, orbit.yaw, orbit.pitch, orbit.distance);
    const auto forward = render::normalise(orbit.target - eye);
    const auto right = render::normalise(render::cross(forward, { 0.0F, 1.0F, 0.0F }));
    return listenerFrame_.microphones(eye, right, microphoneSpacingM_);
}

void EngineViewport::saveCapture(juce::Image image) {
    const auto folder = juce::File::getSpecialLocation(juce::File::userPicturesDirectory);
    const auto name = juce::String(model_.config.name).retainCharacters(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_. ").trim();
    captureChooser_ = std::make_unique<juce::FileChooser>(utf8("Save the 3-D view"),
        folder.getChildFile((name.isEmpty() ? juce::String("engine") : name) + ".png"), "*.png");
    captureChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::warnAboutOverwriting,
        [image = std::move(image)](const juce::FileChooser& chooser) {
            auto file = chooser.getResult();
            if (file == juce::File {}) return;
            if (!file.hasFileExtension("png")) file = file.withFileExtension("png");
            juce::PNGImageFormat png;
            (void)file.deleteFile();
            if (juce::FileOutputStream stream(file); stream.openedOk()) (void)png.writeImageToStream(image, stream);
        });
}

void EngineViewport::showSettingsMenu() {
    const auto gpuAvailable = !glFailed_;
    const auto use3d = settings_.renderer3d && gpuAvailable;
    juce::PopupMenu menu;
    menu.addSectionHeader(utf8("Renderer"));
    menu.addItem(1, gpuAvailable ? utf8("3-D (GPU)") : utf8("3-D (GPU) \xe2\x80\x94 unavailable"), gpuAvailable, use3d);
    menu.addItem(2, utf8("2-D cutaway"), true, !use3d);
    menu.addSectionHeader(utf8("Frame rate"));
    for (std::size_t i = 0; i < frameRateCaps.size(); ++i) {
        const auto cap = frameRateCaps[i];
        menu.addItem(10 + static_cast<int>(i), cap == 0 ? utf8("Unlimited") : juce::String(cap) + " fps", use3d,
                     settings_.frameRateCap == cap);
    }
    menu.addSeparator();
    menu.addItem(20, utf8("VSync"), use3d, settings_.vsync);
    menu.addItem(21, utf8("Motion blur"), use3d, settings_.motionBlur);
    menu.addItem(22, utf8("Anti-aliasing (4\xc3\x97 MSAA)"), use3d, settings_.antiAliasing);
    menu.addItem(23, utf8("Shadows"), use3d, settings_.shadows);
    menu.addSectionHeader(utf8("Exhaust waves"));
    menu.addItem(30, utf8("Standard (360 mm cells; two-strokes 100 mm)"), true, !settings_.fineExhaustWaves);
    menu.addItem(31, utf8("Fine (180 mm cells, slower; four-strokes only)"), true, settings_.fineExhaustWaves);
    menu.addSectionHeader(utf8("Pressure waves (All layer)"));
    menu.addItem(40, utf8("Hidden"), use3d, settings_.pressureWaves == ViewSettings::PressureWaves::hidden);
    menu.addItem(41, utf8("Pulsation strength (steady)"), use3d,
                 settings_.pressureWaves == ViewSettings::PressureWaves::strength);
    menu.addItem(42, utf8("Live pulses"), use3d, settings_.pressureWaves == ViewSettings::PressureWaves::live);
    menu.addSectionHeader(utf8("Sound"));
    menu.addItem(50, utf8("Microphone on the camera"), use3d && !tracksideMicrophone_, settings_.cameraMicrophone);
    menu.addItem(51, utf8("Trackside microphone: the car loops past it at its speed (a run: top bar, Pass-by)"), true,
                 tracksideMicrophone_);
    menu.addSectionHeader(utf8("Capture"));
    menu.addItem(60, utf8("Save the view as a PNG\xe2\x80\xa6"), use3d && context_.getTargetComponent() != nullptr);
    menu.showMenuAsync(juce::PopupMenu::Options {}.withTargetComponent(&settingsButton_),
        [safe = juce::Component::SafePointer<EngineViewport>(this)](int result) {
            if (safe == nullptr || result == 0) return;
            auto& settings = safe->settings_;
            if (result == 1 || result == 2) {
                settings.renderer3d = result == 1;
                safe->applyRenderer();
            } else if (result >= 10 && result < 10 + static_cast<int>(frameRateCaps.size())) {
                settings.frameRateCap = frameRateCaps[static_cast<std::size_t>(result - 10)];
                if (safe->context_.getTargetComponent() != nullptr) safe->startPacing();
            } else if (result == 20) {
                settings.vsync = !settings.vsync;
            } else if (result == 21) {
                settings.motionBlur = !settings.motionBlur;
            } else if (result == 22) {
                settings.antiAliasing = !settings.antiAliasing;
            } else if (result == 23) {
                settings.shadows = !settings.shadows;
            } else if (result == 60) {
                safe->captureRequested_.store(true);
                safe->context_.triggerRepaint();
            } else if (result == 51) {
                // Not a saved setting: it starts off every time.
                safe->tracksideMicrophone_ = !safe->tracksideMicrophone_;
                return;
            } else if (result == 50) {
                settings.cameraMicrophone = !settings.cameraMicrophone;
            } else if (result >= 40 && result <= 42) {
                settings.pressureWaves = static_cast<ViewSettings::PressureWaves>(result - 40);
                safe->pressureScalePa_ = 0.0F;
            } else if ((result == 30 || result == 31) && settings.fineExhaustWaves != (result == 31)) {
                settings.fineExhaustWaves = result == 31;
                settings.save();
                if (safe->onExhaustResolutionChanged) safe->onExhaustResolutionChanged();
                return;
            }
            settings.save();
            safe->pushSettings();
        });
}

void EngineViewport::refresh() {
    takeBuiltScene();
    const auto now = wallSeconds();
    if (scenes_.pending() && !scene_) repaint(buildingArea());
    const auto use3d = context_.getTargetComponent() != nullptr;
    if (resumePacing_ && isVisible()) {
        resumePacing_ = false;
        if (use3d) startPacing();
    }
    std::shared_ptr<const GasFieldSnapshot> newField;
    if (use3d && gasFieldSource_) {
        // In real time the latest field; slowed down or frozen, the field at
        // the angle on screen, from the most recent cycle.
        const auto realTime = playback_.selected() == 0;
        if (gasFieldSource_(realTime ? -1.0 : displayedAngle_.load(), gasField_)) {
            if (scene_ && gasFieldBinding_.size() != scene_->ducts().size())
                gasFieldBinding_ = render::bindGasField(*scene_, gasField_);
            newField = std::make_shared<const GasFieldSnapshot>(gasField_);
        }
    }
    if (use3d) {
        const auto& state = model_.state;
        const auto& health = model_.health;
        // The keys and the wheel change the time scale too.
        auto speed = -1;
        for (std::size_t i = 0; i < simulationSpeeds.size(); ++i)
            if (std::abs(health.timeScale - simulationSpeeds[i]) < 1.0e-3) speed = static_cast<int>(i);
        speed_.setSelected(speed);
        const auto firing = (state.ecuSparkEnabled || model_.config.fuel == FuelType::diesel) && state.ecuFuelEnabled
            && !state.ecuDecelerationFuelCutActive && state.rpm > 60.0;
        const std::lock_guard lock(sharedMutex_);
        if (newField) shared_.gasField = std::move(newField);
        shared_.sampleWall = now;
        shared_.crankAngle = state.crankAngleDegrees;
        shared_.rpm = state.rpm;
        // Simulated seconds per wall second: the time scale, slowed further
        // when the physics cannot keep up.
        shared_.rate = health.paused ? 0.0 : health.timeScale * std::clamp(health.realtimeFactor, 0.0, 1.0);
        shared_.sampleSequence = ++sampleSequence_;
        shared_.pose.rpm = state.rpm;
        shared_.pose.throttle = state.throttle;
        shared_.pose.vtecHighCylinderMask = state.vtecHighCylinderMask;
        shared_.pose.powerValveOpening = state.powerValveOpening;
        shared_.pose.engineBrakeCylinders = state.engineBrakeCylinders;
        shared_.pose.ignitionAdvanceDegrees = state.ignitionAdvanceDegrees;
        shared_.pose.sparkEnabled = state.ecuSparkEnabled && model_.config.fuel != FuelType::diesel && state.rpm > 60.0;
        shared_.pose.wastegateOpening = state.wastegateOpening;
        shared_.pose.blowOffMassFlowKgPerSecond = state.blowOffMassFlowKgPerSecond;
        shared_.pose.exhaustValveStroke = state.exhaustValveStroke;
        shared_.pose.nitrousMassFlowKgPerSecond = state.nitrousMassFlowKgPerSecond;
        shared_.turboShaftRpm = state.forcedInductionShaftSpeedRpm;
        // In gear the input shaft runs at the clutch's driven side; in
        // neutral the engaged clutch spins it with the crank.
        shared_.pose.engagedGear = state.gear;
        shared_.gearboxInputRpm = state.gear == -1 ? state.rpm : state.rpm - state.clutchSlipRpm;
        shared_.pose.clutchEngagement = static_cast<float>(std::clamp(state.clutchPressure, 0.0, 1.0));
        shared_.pose.variatorRatio = state.gear >= 0 ? state.gearboxRatio : 0.0;
        shared_.pose.combustion.fill(0.0F);
        const auto count = std::min(state.cylinderStateCount, shared_.pose.combustion.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto& cylinder = state.cylinderStates[i];
            const auto efficiency = std::clamp(cylinder.combustionEfficiency, 0.0, 1.0);
            shared_.pose.combustion[i] = firing && !cylinder.misfiring && efficiency > 0.05
                ? static_cast<float>(0.55 + 0.45 * efficiency) : 0.0F;
            shared_.pose.injectorDuty[i] = state.ecuFuelEnabled && !state.ecuDecelerationFuelCutActive
                ? static_cast<float>(cylinder.injectorDutyCycle) : 0.0F;
            shared_.pose.intakeCamAdvanceDegrees[i] = static_cast<float>(cylinder.intakeValveAdvanceDegrees);
            shared_.pose.exhaustCamAdvanceDegrees[i] = static_cast<float>(cylinder.exhaustValveAdvanceDegrees);
            shared_.pose.valveLiftMultiplier[i] = static_cast<float>(cylinder.valveLiftMultiplier);
        }
    } else {
        cutaway_.repaint();
    }

    // A context that never draws (no OpenGL 3.2 driver) or fails to compile
    // its shaders falls back to the 2-D cutaway.
    if (use3d && (initialiseFailed_.load()
                  || (framesRendered_.load() == 0 && isShowing() && now - attachedAt_ > 5.0))) {
        glFailed_ = true;
        {
            const std::lock_guard lock(sharedMutex_);
            if (glError_.isEmpty()) glError_ = "no OpenGL 3.2 context";
        }
        applyRenderer();
    }

    if (!pacer_.joinable()) cycle_.repaint();
    updateLegend();
    if (inspector_.isVisible()) {
        updateInspector();
        updateScope();
    }

    if (now - lastFpsWall_ >= 1.0) {
        const auto frames = framesRendered_.load();
        measuredFps_ = lastFpsWall_ > 0.0 ? static_cast<double>(frames - lastFrameCount_) / (now - lastFpsWall_) : 0.0;
        lastFrameCount_ = frames;
        lastFpsWall_ = now;
        juce::String text;
        if (context_.getTargetComponent() != nullptr) {
            text = juce::String(juce::roundToInt(measuredFps_)) + utf8(" fps, view ")
                + juce::String(renderCpuMs_.load(), 1) + utf8(" ms CPU")
                + utf8("  \xc2\xb7  drag to orbit, right-drag to pan, wheel to zoom, double-click to reset");
        } else if (glFailed_) {
            const std::lock_guard lock(sharedMutex_);
            text = utf8("3-D view unavailable (") + glError_.upToFirstOccurrenceOf("\n", false, false)
                + utf8("), showing the 2-D cutaway");
        } else {
            text = utf8("2-D cutaway  \xc2\xb7  wheel to zoom, drag to pan, double-click to recentre");
        }
        if (scenes_.pending() && !scene_) text = buildingPrefix() + text;
        if (text != infoText_) {
            infoText_ = text;
            repaint(infoArea());
        }
    }
}

juce::Rectangle<int> EngineViewport::infoArea() const {
    // Right of the cycle panel, unless a narrow view lifted it above this row.
    const auto left = cycle_.isVisible() && cycle_.getBottom() > getHeight() - 30 ? cycle_.getRight() + 12 : 12;
    const auto right = speed_.isVisible() ? speed_.getX() - 12 : getWidth() - 12;
    // Beside the speed controls (the legend sits above them, on the right).
    const auto bottom = getHeight() - 12;
    return { left, bottom - 18, std::max(0, right - left), 18 };
}

void EngineViewport::paint(juce::Graphics& g) {
    if (context_.getTargetComponent() == nullptr) {
        const auto bounds = getLocalBounds().toFloat();
        g.setGradientFill(juce::ColourGradient(colours::panelRaised, bounds.getCentreX(),
            bounds.getY() + bounds.getHeight() * 0.4F, colours::background,
            bounds.getCentreX() + bounds.getWidth() * 0.7F, bounds.getY() + bounds.getHeight() * 0.4F, true));
        g.fillRect(bounds);
    }
    g.setColour(colours::label);
    g.setFont(uiFont(12.5F));
    g.drawText(infoText_, infoArea(), juce::Justification::centredBottom, true);
    // A big engine's pipes take seconds to route: an empty view said nothing
    // (owner 2026-12-23).
    if (scenes_.pending() && !scene_) {
        const auto panel = buildingArea().toFloat();
        g.setColour(colours::panelRaised);
        g.fillRoundedRectangle(panel, 6.0F);
        g.setColour(colours::lineStrong);
        g.drawRoundedRectangle(panel.reduced(0.5F), 6.0F, 1.0F);
        auto inner = panel.reduced(18.0F, 14.0F);
        const auto elapsed = std::max(0.0, wallSeconds() - buildingSinceWall_);
        const auto title = inner.removeFromTop(20.0F);
        g.setColour(colours::text);
        g.setFont(uiFont(15.0F));
        g.drawText("Drawing " + juce::String::fromUTF8(latestConfig_ ? latestConfig_->name.c_str() : "the engine"),
                   title.withTrimmedRight(52.0F), juce::Justification::centredLeft, true);
        g.setColour(colours::label);
        g.drawText(juce::String(elapsed, 1) + " s", title, juce::Justification::centredRight, false);
        g.setFont(uiFont(12.5F));
        g.drawText("The engine already runs; its 3-D view is on its way.", inner.removeFromTop(20.0F),
                   juce::Justification::centredLeft, true);
        // How long it takes is not known beforehand: a bar that moves, not one that fills.
        const auto track = inner.removeFromBottom(4.0F);
        g.setColour(colours::unlit);
        g.fillRoundedRectangle(track, 2.0F);
        const auto place = static_cast<float>(0.5 - 0.5 * std::cos(elapsed * std::numbers::pi / 1.2));
        g.setColour(colours::accent);
        g.fillRoundedRectangle(track.withWidth(0.25F * track.getWidth()).translated(0.75F * track.getWidth() * place, 0.0F),
                               2.0F);
    }
}

void EngineViewport::resized() {
    cutaway_.setBounds(getLocalBounds());
    layers_.setBounds(12, 12, layers_.idealWidth(), 32);
    auto right = getWidth() - 12;
    settingsButton_.setBounds(right - 36, 12, 36, 32);
    right -= 36 + 6;
    shading_.setBounds(right - shading_.idealWidth(), 12, shading_.idealWidth(), 32);
    right -= shading_.idealWidth() + 6;
    // The smallest window's selector gives up padding rather than cover the layers.
    const auto viewsWidth = std::min(views_.idealWidth(), std::max(200, right - layers_.getRight() - 6));
    views_.setBounds(right - viewsWidth, 12, viewsWidth, 32);
    playback_.setBounds(getWidth() - 12 - playback_.idealWidth(), getHeight() - 44, playback_.idealWidth(), 32);
    speed_.setBounds(playback_.getX() - 10 - speed_.idealWidth(), getHeight() - 44, speed_.idealWidth(), 32);
    const auto cycleHeight = cycle_.idealHeight();
    // A narrow view puts the cycle panel above the speed controls rather than under them.
    const auto controlsLeft = speed_.isVisible() ? speed_.getX() : playback_.getX();
    const auto cycleBottom = 12 + 250 + 8 > controlsLeft ? getHeight() - 44 - 8 : getHeight() - 12;
    cycle_.setBounds(12, cycleBottom - cycleHeight, 250, cycleHeight);
    // Over a docked ECU tuner the view may be too short for the rows of many
    // cylinders: they would cover the toolbar.
    cycle_.setVisible(cycle_.getY() >= 12 + 32 + 4);
    // The pressure legend sits right, above the speed and playback controls.
    legend_.setBounds(getWidth() - 12 - 300, getHeight() - 44 - 8 - 58, 300, 58);
    layoutInspector();
}

// ------------------------------------------------------------ OpenGL thread
void EngineViewport::newOpenGLContextCreated() {
    renderer_ = std::make_unique<EngineSceneRenderer>();
    juce::String error;
    if (!renderer_->initialise(error)) {
        renderer_.reset();
        {
            const std::lock_guard lock(sharedMutex_);
            glError_ = error.isEmpty() ? juce::String("shader compilation failed") : error;
        }
        initialiseFailed_ = true;
        return;
    }
    renderer_->refuseTargetsForTest(refusedTargets_.load());
    if (const auto* card = reinterpret_cast<const char*>(juce::gl::glGetString(juce::gl::GL_RENDERER))) {
        const std::lock_guard lock(sharedMutex_);
        graphicsCard_ = juce::String::fromUTF8(card);
    }
    renderedModelRevision_ = 0;
    observedSequence_ = 0;
    appliedSwapInterval_ = -1;
    orbitValid_ = false;
    lastFrameWall_ = 0.0;
    clock_.reset();
}

void EngineViewport::renderOpenGL() {
    using namespace juce::gl;
    if (!renderer_) return;
    Shared shared;
    {
        const std::lock_guard lock(sharedMutex_);
        shared = shared_;
    }
    if (shared.modelRevision != renderedModelRevision_) {
        renderer_->setModel(shared.model);
        renderedModelRevision_ = shared.modelRevision;
        orbitValid_ = false;
        observedSequence_ = 0;
        clock_.reset();
        if (shared.model) clock_.setCycleDegrees(crankDomainDegreesOf(shared.model->config().cycle));
        gasFieldView_.clear();
        renderedGasField_ = 0;
    }
    const auto waves = effectivePressureWaves(shared.pressureWaves, shared.layer);
    gasFieldView_.setColouring(waves == ViewSettings::PressureWaves::live ? render::GasFieldView::Colouring::wave
                                                                          : render::GasFieldView::Colouring::strength);
    if (shared.gasField && shared.gasField->sequence != renderedGasField_ && renderer_->model() != nullptr) {
        gasFieldView_.update(*renderer_->model(), *shared.gasField);
        renderedGasField_ = shared.gasField->sequence;
        pressureScalePa_.store(gasFieldView_.pressureScalePa());
    }
    if (shared.sampleSequence != observedSequence_) {
        clock_.observe(shared.sampleWall, shared.crankAngle, shared.rpm, shared.rate);
        observedSequence_ = shared.sampleSequence;
    }
    clock_.setPlaybackFactor(shared.playbackFactor);
    const auto now = wallSeconds();
    const auto angle = clock_.advance(now);
    const auto dt = lastFrameWall_ > 0.0 ? std::clamp(now - lastFrameWall_, 0.0, 0.25) : 0.0;
    lastFrameWall_ = now;
    if (dt > 0.0) frameInterval_ += (std::clamp(dt, 1.0e-3, 0.1) - frameInterval_) * 0.1;

    const auto swapInterval = shared.vsync ? 1 : 0;
    if (swapInterval != appliedSwapInterval_) {
        (void)context_.setSwapInterval(swapInterval);
        appliedSwapInterval_ = swapInterval;
    }

    if (!orbitValid_ || shared.smoothingSeconds <= 0.0F) {
        orbit_ = shared.goal;
        orbitValid_ = true;
    } else {
        const auto k = static_cast<float>(1.0 - std::exp(-dt / std::max(1.0e-3, static_cast<double>(shared.smoothingSeconds))));
        orbit_.target = render::lerp(orbit_.target, shared.goal.target, k);
        orbit_.yaw += (shared.goal.yaw - orbit_.yaw) * k;
        orbit_.pitch += (shared.goal.pitch - orbit_.pitch) * k;
        orbit_.distance *= std::exp((std::log(shared.goal.distance) - std::log(orbit_.distance)) * k);
    }

    std::array<GLint, 4> viewport {};
    glGetIntegerv(GL_VIEWPORT, viewport.data());
    const auto width = viewport[2];
    const auto height = viewport[3];
    const auto* scene = renderer_->model();
    if (scene == nullptr || width <= 0 || height <= 0) {
        glClearColor(0.043F, 0.059F, 0.055F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        return;
    }

    const auto eye = orbitEye(orbit_.target, orbit_.yaw, orbit_.pitch, orbit_.distance);
    const auto diagonal = scene->systemBounds().diagonal();
    frame_.eye = eye;
    frame_.view = render::Mat4::lookAt(eye, orbit_.target, { 0.0F, 1.0F, 0.0F });
    frame_.projection = render::Mat4::perspective(fieldOfViewRadians,
        static_cast<float>(width) / static_cast<float>(height),
        std::max(0.5F, 0.01F * orbit_.distance), orbit_.distance + 4.0F * diagonal);
    frame_.layer = shared.layer;
    frame_.showWaves = waves != ViewSettings::PressureWaves::hidden;
    frame_.xray = shared.xray;
    frame_.antiAliasing = shared.antiAliasing;
    frame_.shadows = shared.shadows;
    frame_.pose = shared.pose;
    frame_.pose.afterfire = gasFieldView_.afterfire();
    frame_.pose.outletAfterfire = gasFieldView_.outletAfterfire();
    // What lasts a fraction of a cycle (the sparks, the sprays) is drawn only
    // under the strobe: at full speed it would flicker (nothing flickers by
    // default).
    frame_.pose.cycleDetail = shared.playbackFactor < 0.999;
    // The turbo shaft and the gearbox turn at their simulated speeds, slowed
    // down with the crank: the simulation's own rate (zero when paused) times
    // the strobe's factor, as `CrankClock::displayDegreesPerSecond` (audit APP-08).
    const auto shaftRate = shared.rate * (shared.playbackFactor >= 0.999 ? 1.0 : shared.playbackFactor);
    const auto shaftDegreesPerSecond = 6.0 * shared.turboShaftRpm * shaftRate;
    turboShaftDegrees_ = std::fmod(turboShaftDegrees_ + shaftDegreesPerSecond * dt, 360.0);
    frame_.pose.turboShaftDegrees = turboShaftDegrees_;
    const auto gearboxDegreesPerSecond = 6.0 * shared.gearboxInputRpm * shaftRate;
    gearboxInputDegrees_ += gearboxDegreesPerSecond * dt;
    frame_.pose.gearboxInputDegrees = gearboxInputDegrees_;
    // A gear change is drawn over an eighth of a second: the collars, their
    // forks and the lever slide, they do not jump.
    if (frame_.pose.engagedGear != drawnGear_) {
        leftGear_ = drawnGear_;
        drawnGear_ = frame_.pose.engagedGear;
        shiftBlend_ = 0.0;
    }
    shiftBlend_ = std::min(1.0, shiftBlend_ + dt / 0.125);
    frame_.pose.previousGear = leftGear_;
    frame_.pose.shiftBlend = static_cast<float>(shiftBlend_);
    // A belt variator: its front pulley is on a scooter's crank, or after a
    // car's clutch; the belt runs at that pulley's radius, and drives the
    // rear one at the live ratio.
    frame_.drivenPulleySweepDegrees = frame_.gearboxOutputSweepDegrees = frame_.beltSweepMm = 0.0;
    const auto shutter = shared.motionBlur ? 0.5 * frameInterval_ : 0.0;
    if (!scene->gearbox().beltParts.empty()) {
        const auto& ratios = scene->config().transmission.gearRatios;
        auto& pose = frame_.pose;
        if (pose.variatorRatio <= 0.0) pose.variatorRatio = *std::max_element(ratios.begin(), ratios.end());
        const auto onCrank = scene->gearbox().kind == render::EngineModel3D::GearboxKind::scooterVariator;
        const auto frontSpeed = onCrank ? 6.0 * shared.rpm * shaftRate : gearboxDegreesPerSecond;
        const auto rearSpeed = frontSpeed / pose.variatorRatio;
        // Out of gear the drum has nothing to turn it.
        const auto outputSpeed = pose.engagedGear == -1 ? 0.0 : gearboxDegreesPerSecond / pose.variatorRatio;
        const auto beltSpeed = frontSpeed * (std::numbers::pi / 180.0)
            * static_cast<double>(scene->beltRadii(pose.variatorRatio).first);
        drivenPulleyDegrees_ = std::fmod(drivenPulleyDegrees_ + rearSpeed * dt, 360.0);
        gearboxOutputDegrees_ += outputSpeed * dt;
        beltTravelMm_ += beltSpeed * dt;
        frame_.drivenPulleySweepDegrees = rearSpeed * shutter;
        frame_.gearboxOutputSweepDegrees = outputSpeed * shutter;
        frame_.beltSweepMm = beltSpeed * shutter;
    }
    frame_.pose.drivenPulleyDegrees = drivenPulleyDegrees_;
    frame_.pose.gearboxOutputDegrees = gearboxOutputDegrees_;
    frame_.pose.beltTravelMm = beltTravelMm_;
    frame_.gasField = gasFieldView_.valid() ? &gasFieldView_ : nullptr;
    frame_.selectedPart = shared.selectedPart;

    // Motion blur: the shutter stays open for half a frame, and the crank is
    // drawn every 12 degrees it sweeps in that time (12 sub-frames at most).
    // Every 6 degrees, up to 24, took 2.5 % of the physics capacity on a
    // GTX 1660 Super (docs/journal.md).
    const auto sweep = shared.motionBlur ? clock_.displayDegreesPerSecond() * 0.5 * frameInterval_ : 0.0;
    const auto subframes = std::clamp(static_cast<int>(std::ceil(sweep / 12.0)), 1, 12);
    frame_.angles.resize(static_cast<std::size_t>(subframes));
    for (int k = 0; k < subframes; ++k)
        frame_.angles[static_cast<std::size_t>(k)] = angle - sweep * static_cast<double>(subframes - 1 - k) / subframes;
    frame_.turboShaftSweepDegrees = shared.motionBlur ? shaftDegreesPerSecond * 0.5 * frameInterval_ : 0.0;
    frame_.gearboxInputSweepDegrees = gearboxDegreesPerSecond * shutter;

    renderer_->measureGpu(measureGpu_.load());
    const auto renderStart = std::chrono::steady_clock::now();
    if (!renderer_->render(frame_, width, height)) {
        // The 30 Hz timer falls back to the 2-D cutaway and says why.
        {
            const std::lock_guard lock(sharedMutex_);
            glError_ = "the graphics card refused the render targets";
        }
        initialiseFailed_ = true;
        return;
    }
    const auto renderMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - renderStart).count();
    renderCpuMs_.store(0.9 * renderCpuMs_.load() + 0.1 * renderMs);
    renderGpuMs_.store(renderer_->gpuMs());
    if (captureRequested_.exchange(false)) {
        // The frame as drawn into the context's framebuffer, bottom row first.
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        juce::Image image(juce::Image::RGB, width, height, false);
        {
            const juce::Image::BitmapData data(image, juce::Image::BitmapData::writeOnly);
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    const auto* p = pixels.data() + (static_cast<std::size_t>(height - 1 - y) * static_cast<std::size_t>(width)
                                                     + static_cast<std::size_t>(x)) * 4U;
                    data.setPixelColour(x, y, juce::Colour(p[0], p[1], p[2]));
                }
        }
        juce::MessageManager::callAsync([safe = safeThis_, image]() mutable {
            if (safe != nullptr) safe->saveCapture(std::move(image));
        });
    }
    displayedAngle_.store(angle);
    framesRendered_.fetch_add(1);
}

void EngineViewport::openGLContextClosing() {
    if (renderer_) renderer_->release();
    renderer_.reset();
}

} // namespace enginelab::ui
