#include <enginelab/app/EngineDesignerWindow.hpp>
#include <enginelab/app/Theme.hpp>
#include <enginelab/simulation/EngineSimulator.hpp>
#include <enginelab/catalog/EngineCatalog.hpp>
#include <enginelab/foundation/CrankBalance.hpp>
#include <enginelab/runtime/KnockLimitCalibration.hpp>
#include <enginelab/runtime/RealtimeCapacityProbe.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace enginelab {
namespace {

using ui::utf8;

constexpr std::array<EngineUse, 7> uses { EngineUse::roadCar, EngineUse::sportCar, EngineUse::roadMotorcycle,
    EngineUse::sportMotorcycle, EngineUse::cruiserMotorcycle, EngineUse::aircraft, EngineUse::truck };
constexpr std::array<EngineLayout, 5> layouts { EngineLayout::inlineLayout, EngineLayout::vLayout,
    EngineLayout::flat, EngineLayout::radial, EngineLayout::custom };

/** The numbers of a text field, separated by spaces, commas or dashes. */
[[nodiscard]] std::optional<std::vector<double>> numbersOf(const juce::String& text) {
    std::vector<double> numbers;
    auto tokens = juce::StringArray::fromTokens(text.replaceCharacters(",;-", "   "), " ", "");
    tokens.removeEmptyStrings();
    for (const auto& token : tokens) {
        if (!token.containsOnly("0123456789.")) return std::nullopt;
        numbers.push_back(token.getDoubleValue());
    }
    return numbers;
}

/** A positive number, zero for an empty field, none for anything else. */
[[nodiscard]] std::optional<double> numberOf(const juce::String& text) {
    const auto trimmed = text.trim();
    if (trimmed.isEmpty()) return 0.0;
    if (!trimmed.containsOnly("0123456789.")) return std::nullopt;
    return trimmed.getDoubleValue();
}

[[nodiscard]] juce::String shown(double value) {
    const auto magnitude = std::abs(value);
    return ui::fixed(value, magnitude >= 100.0 ? 0 : magnitude >= 10.0 ? 1 : magnitude >= 1.0 ? 2 : 3);
}

} // namespace

class EngineDesignerWindow::DesignerContent final : public juce::Component,
                                                    private juce::TableListBoxModel,
                                                    private juce::Timer {
public:
    DesignerContent(std::filesystem::path catalogRoot, BuildCallback buildCallback, PauseCallback pauseLive,
                    std::function<void()> close)
        : catalogRoot_(std::move(catalogRoot)), buildCallback_(std::move(buildCallback)),
          pauseLive_(std::move(pauseLive)), close_(std::move(close)) {
        setOpaque(true);
        try {
            parts_ = loadPartsLibrary(catalogRoot_);
        } catch (const std::exception& error) {
            partsError_ = error.what();
        }

        addField(name_, "Name", "Inline Seven");
        // A typed name stays; cleared, the name follows the engine again.
        name_.editor.onTextChange = [this] {
            nameTyped_ = name_.editor.getText().trim().isNotEmpty();
            startTimer(250);
        };
        addChoice(cycle_, "Cycle", { "Four-stroke", "Two-stroke", "Rotary (Wankel)" });
        cycle_.combo.setTooltip(utf8("A rotary is counted in rotors and sized by its displacement, one face a "
            "rotor as Mazda counts it (a 13B: 2 rotors, 1.3 L), or by its rotor's radius, eccentricity and width."));
        // A rotary is sized by its displacement: one is offered when none is
        // given, a 13B's.
        cycle_.combo.onChange = [this] {
            if (rotarySelected() && displacement_.editor.getText().trim().isEmpty()) {
                displacement_.editor.setText("1.3", false);
                cylinders_.editor.setText("2", false);
            }
            showMode();
            redesign();
        };
        addChoice(fuel_, "Fuel", { "Petrol", "Diesel" });
        addChoice(use_, "Built for",
            { "Road car", "Sport car", "Road motorcycle", "Sport motorcycle", "Cruiser motorcycle", "Aircraft",
              "Truck" });
        use_.combo.setTooltip(utf8("A truck is a heavy-duty engine in a 40 t tractor with a 12-speed automated "
            "gearbox; its four-stroke gets an engine brake (compression release), the only use that does."));
        addChoice(layout_, "Layout", { "Inline", "V", "Flat (boxer)", "Radial", "W / several banks" });
        addField(cylinders_, "Cylinders", "7");
        addField(bankAngle_, "Bank angle (deg)", "");
        addField(bankCount_, "Banks", "");
        addField(bore_, "Bore (mm)", "84");
        addField(stroke_, "Stroke (mm)", "72");
        addField(displacement_, "or displacement (L)", "");
        // A rotary is sized by its displacement or by its rotor, as a piston
        // engine by its displacement or its bore and stroke: the rotor's
        // three measures are the design's own values, shown once it has one.
        addKeyed(rotorRadius_, "or rotor radius R (mm)", "generating_radius_mm", enginePage);
        addKeyed(eccentricity_, "Eccentricity e (mm)", "eccentricity_mm", enginePage);
        addKeyed(rotorWidth_, "Rotor width b (mm)", "rotor_width_mm", enginePage);
        rotorRadius_.editor.setTooltip(utf8("The rotor's generating radius, centre to apex: the 13B's is 105 mm. "
            "Empty: from the displacement. Typing it clears the displacement."));
        eccentricity_.editor.setTooltip(utf8("The eccentric shaft's throw: the 13B's is 15 mm. Empty: R / 7."));
        rotorWidth_.editor.setTooltip(utf8("The rotor's width along the shaft: the 13B's is 80 mm. Empty: 0.76 R."));
        // One or the other: a measure typed clears the displacement, and a
        // displacement typed clears the measures.
        for (auto* measure : { &rotorRadius_, &eccentricity_, &rotorWidth_ }) {
            measure->editor.onTextChange = [this, measure] {
                if (measure->editor.getText().trim().isNotEmpty()) displacement_.editor.setText("", false);
                startTimer(250);
            };
        }
        displacement_.editor.onTextChange = [this] {
            if (rotarySelected() && displacement_.editor.getText().trim().isNotEmpty())
                for (auto* measure : { &rotorRadius_, &eccentricity_, &rotorWidth_ }) measure->editor.setText("", false);
            startTimer(250);
        };
        addChoice(induction_, "Induction", { "Natural", "Turbocharged", "Supercharged", "Centrifugal supercharger" });
        twoStrokeIntake_.combo.setTooltip(utf8("Where the carburettor delivers. A reed on the crankcase lets the "
            "charge in whenever the crankcase draws. A port in the cylinder wall is uncovered by the piston skirt "
            "around top dead centre only; without a reed it blows back through the carburettor."));
        addField(boost_, "Boost (absolute ratio)", "");
        addChoice(turbos_, "Turbochargers", { "1", "2", "3", "4", "2, sequential" });
        addField(firingOrder_, "Firing order", "");
        addChoice(crankPins_, "Crank pins", { "Automatic", "One per row (shared)", "One per cylinder" });
        addField(crankOffsets_, "Crank offsets (deg)", "");
        addField(bankAngles_, "W bank angles (deg)", "");
        firingOrder_.editor.setTooltip(utf8("Cylinder ids in firing order, e.g. 1 3 4 2. Empty: the best balanced."));
        crankOffsets_.editor.setTooltip(
            utf8("Each cylinder's top dead centre in crank degrees, in id order, e.g. 0 270 for a 270° twin."));
        crankPins_.combo.setTooltip(utf8("A V's two cylinders of a row share one pin, as on real engines (a 90° "
            "twin fires 270-450). Automatic splits the pins when sharing cannot fire six or more evenly."));
        bankAngles_.editor.setTooltip(utf8("Each bank's angle from vertical, e.g. -52.5 -37.5 37.5 52.5."));
        addKeyed(redline_, "Redline (rpm)", "redline_rpm", enginePage);
        addKeyed(revLimit_, "Rev limiter (rpm)", "rev_limit_rpm", enginePage);
        addKeyed(idle_, "Idle (rpm)", "idle_rpm", enginePage);
        addKeyed(compression_, "Compression ratio", "compression_ratio", enginePage);

        currentPage_ = intakePage;
        addChoice(fuelSystem_, "Fuel system",
            { "Automatic", "Port injection", "Direct injection", "Carburettor" });
        fuelSystem_.combo.setTooltip(utf8("Automatic is what the engine has in the world: a diesel injects into "
            "the cylinder, a two-stroke breathes through a carburettor, a four-stroke injects into its ports. "
            "A carburettor meters the fuel from the air it passes; nothing commands it. On a two-stroke, port "
            "injection feeds the crankcase and direct injection the cylinder once the exhaust port has shut."));
        addChoice(intakeStyle_, "Air intake", { "Automatic", "Airbox", "Pod filter", "Open trumpet" });
        intakeStyle_.combo.setTooltip(utf8("An airbox is the filter's housing. A pod filter is the element alone "
            "on the throttle. An open trumpet is the bare bellmouth, no filter at all: the loudest intake."));
        addChoice(twoStrokeIntake_, "Two-stroke intake",
            { "Reed on the crankcase", "Cylinder port with a reed", "Cylinder port (piston port)" });
        addChoice(throttles_, "Throttles",
            { "Automatic", "One for the engine", "One per cylinder", "One per cylinder, on the plenum" });
        throttles_.combo.setTooltip(utf8("Automatic is the family's: one body on a car, one per cylinder ahead of "
            "the plenum on a sport motorcycle. One per cylinder puts a plate in each cylinder's runner "
            "(individual throttle bodies), the sharpest response; on the plenum, the bodies stand side by side "
            "ahead of it. A two-stroke's carburettor already feeds "
            "its own cylinder; a diesel has no throttle."));
        addKeyed(throttleCount_, "Throttle bodies", "throttle_count", intakePage);
        addKeyed(throttleDiameter_, "Throttle bore (mm)", "throttle_diameter_mm", intakePage);
        addKeyed(runnerLength_, "Runner length (mm)", "intake_runner_length_mm", intakePage);
        addKeyed(runnerDiameter_, "Runner bore (mm)", "intake_runner_diameter_mm", intakePage);
        addKeyed(plenum_, "Plenum (L)", "plenum_volume_l", intakePage);
        addKeyed(airbox_, "Airbox (L)", "airbox_volume_l", intakePage);
        addKeyed(snorkelLength_, "Airbox snorkel (mm)", "inlet_duct_length_mm", intakePage);
        addKeyed(snorkelBore_, "Snorkel bore (mm)", "inlet_duct_diameter_mm", intakePage);
        addKeyed(bellmouth_, "Mouth lip (mm)", "bellmouth_diameter_mm", intakePage);
        addKeyed(injectionStart_, "Injection starts (deg)", "injection_start_deg", intakePage);
        addKeyed(injectionEnd_, "Injection ends (deg)", "injection_end_deg", intakePage);
        addKeyed(mainJet_, "Main jet (cc/min)", "carb_main_jet_flow", intakePage);
        addKeyed(pilotJet_, "Pilot jet (cc/min)", "carb_pilot_jet_flow", intakePage);
        addKeyed(venturi_, "Venturi (mm)", "carb_venturi_mm", intakePage);
        addKeyed(pumpStroke_, "Accelerator pump (cc)", "carb_pump_stroke_cc", intakePage);
        addKeyed(starterJet_, "Starter jet (cc/min)", "carb_starter_jet_flow", intakePage);

        currentPage_ = exhaustPage;
        addChoice(exhaustSystem_, "Exhaust system", { "Automatic", "Single", "Dual", "Dual with an H-pipe",
            "Dual with an X-pipe" });
        exhaustSystem_.combo.setTooltip(utf8("Single: the collectors merge into one pipe. Dual: one pipe per bank "
            "(a one-bank engine splits its collector). An H-pipe joins two banks' pipes by a short balance pipe; "
            "an X-pipe crosses them. Automatic keeps the family's layout. Every length is set below, before the "
            "engine is built."));
        addChoice(silencer_, "Silencer", { "Automatic", "Packed box", "Straight-through", "None" });
        silencer_.combo.setTooltip(utf8("A packed box is a quiet factory silencer; straight-through is a "
            "perforated core in packing, a sport one; none is a straight pipe."));
        addKeyed(primaryLength_, "Header primaries (mm)", "exhaust_primary_length_mm", exhaustPage);
        addKeyed(primaryDiameter_, "Primary bore (mm)", "exhaust_primary_diameter_mm", exhaustPage);
        addKeyed(collectorDiameter_, "Collector bore (mm)", "exhaust_collector_diameter_mm", exhaustPage);
        addKeyed(midpipeLength_, "Mid pipe length (mm)", "exhaust_midpipe_length_mm", exhaustPage);
        addKeyed(midpipeDiameter_, "Mid pipe bore (mm)", "exhaust_midpipe_diameter_mm", exhaustPage);
        addKeyed(splitPosition_, "Split from collector (mm)", "exhaust_split_position_mm", exhaustPage);
        addKeyed(crossoverPosition_, "H / X from collectors (mm)", "exhaust_crossover_position_mm", exhaustPage);
        addKeyed(balanceLength_, "Balance pipe length (mm)", "exhaust_balance_pipe_length_mm", exhaustPage);
        addKeyed(balanceDiameter_, "Balance pipe bore (mm)", "exhaust_balance_pipe_diameter_mm", exhaustPage);
        addKeyed(xCoupling_, "X-pipe coupling (0-1)", "exhaust_x_pipe_coupling", exhaustPage);
        addKeyed(silencerDiameter_, "Silencer body bore (mm)", "exhaust_silencer_diameter_mm", exhaustPage);
        addKeyed(silencerLength_, "Silencer body length (mm)", "exhaust_silencer_length_mm", exhaustPage);
        addKeyed(silencerLoss_, "Silencer flow loss", "exhaust_silencer_restriction", exhaustPage);
        addKeyed(tailpipe_, "Tailpipe (mm)", "exhaust_tailpipe_length_mm", exhaustPage);
        addKeyed(outletDiameter_, "Tip bore (mm)", "exhaust_outlet_diameter_mm", exhaustPage);
        addKeyed(chamberLength_, "Expansion chamber (mm)", "expansion_chamber_tuned_length_mm", exhaustPage);
        currentPage_ = enginePage;

        static constexpr std::array<const char*, 3> pageNames { "Engine", "Intake & fuel", "Exhaust" };
        for (std::size_t index = 0; index < pageButtons_.size(); ++index) {
            auto& button = pageButtons_[index];
            button.setButtonText(utf8(pageNames[index]));
            button.setClickingTogglesState(true);
            button.setRadioGroupId(1);
            button.onClick = [this, index] {
                if (!pageButtons_[index].getToggleState()) return;
                page_ = static_cast<int>(index);
                applyVisibility();
            };
            addAndMakeVisible(button);
        }
        pageButtons_.front().setToggleState(true, juce::dontSendNotification);

        table_.setModel(this);
        table_.setRowHeight(24);
        table_.getHeader().addColumn("Quantity", 1, 210);
        table_.getHeader().addColumn("Value", 2, 90);
        table_.getHeader().addColumn("Set by", 3, 70);
        table_.getHeader().addColumn("Rule", 4, 420);
        table_.getHeader().setStretchToFitActive(true);
        table_.setColour(juce::ListBox::backgroundColourId, ui::colours::panel);
        addAndMakeVisible(table_);

        overrideLabel_.setColour(juce::Label::textColourId, ui::colours::muted);
        addChildComponent(overrideLabel_);
        addChildComponent(overrideEditor_);
        overrideSet_.onClick = [this] { setOverride(); };
        overrideReset_.onClick = [this] { resetOverride(); };
        overrideEditor_.onReturnKey = [this] { setOverride(); };
        addChildComponent(overrideSet_);
        addChildComponent(overrideReset_);

        status_.setJustificationType(juce::Justification::topLeft);
        status_.setColour(juce::Label::textColourId, ui::colours::text);
        addAndMakeVisible(status_);
        advanced_.setClickingTogglesState(true);
        advanced_.onClick = [this] { showMode(); };
        build_.onClick = [this] { build(); };
        cancel_.onClick = [this] { cancel(); };
        addAndMakeVisible(advanced_);
        addAndMakeVisible(build_);
        addAndMakeVisible(cancel_);
        showMode();
        redesign();
    }

    ~DesignerContent() override {
        stopTimer();
        stopProbe();
    }

    /** Closes the window; a real-time check under way is abandoned. */
    void cancel() {
        stopProbe();
        build_.setEnabled(designed_.config.has_value());
        close_();
    }

    void paint(juce::Graphics& graphics) override {
        graphics.fillAll(ui::colours::background);
        graphics.setColour(ui::colours::text);
        graphics.setFont(ui::uiFont(18.0F, true));
        graphics.drawText(utf8("New engine"), 16, 10, 300, 28, juce::Justification::centredLeft);
        graphics.setColour(ui::colours::muted);
        graphics.setFont(ui::uiFont(13.0F));
        graphics.drawText(utf8("From nothing: say what the engine is, every other value follows from rules fitted to "
                               "real engines. A grey value is the rule's: type over it to set it."),
            16, 36, getWidth() - 32, 20, juce::Justification::centredLeft);
    }

    void resized() override {
        auto bounds = getLocalBounds().reduced(16);
        bounds.removeFromTop(52);
        auto buttons = bounds.removeFromBottom(34);
        cancel_.setBounds(buttons.removeFromRight(110));
        buttons.removeFromRight(8);
        build_.setBounds(buttons.removeFromRight(170));
        advanced_.setBounds(buttons.removeFromLeft(130));
        bounds.removeFromBottom(8);
        status_.setBounds(bounds.removeFromBottom(64));
        bounds.removeFromBottom(8);

        auto form = bounds.removeFromLeft(380);
        bounds.removeFromLeft(16);
        auto tabs = form.removeFromTop(30);
        const auto tabWidth = tabs.getWidth() / static_cast<int>(pageButtons_.size());
        for (auto& button : pageButtons_) button.setBounds(tabs.removeFromLeft(tabWidth).reduced(1, 0));
        form.removeFromTop(8);
        const auto fields = visibleFields();
        // A long page packs its rows closer rather than running off the window.
        const auto rowHeight = std::clamp(form.getHeight() / std::max(1, static_cast<int>(fields.size())), 22, 34);
        for (auto* field : fields) {
            auto row = form.removeFromTop(rowHeight);
            field->label.setBounds(row.removeFromLeft(180));
            field->control().setBounds(row.reduced(0, std::min(2, (rowHeight - 20) / 2)));
        }
        if (advanced_.getToggleState()) {
            auto edit = bounds.removeFromBottom(30);
            overrideLabel_.setBounds(edit.removeFromLeft(260));
            overrideReset_.setBounds(edit.removeFromRight(90));
            edit.removeFromRight(6);
            overrideSet_.setBounds(edit.removeFromRight(90));
            edit.removeFromRight(6);
            overrideEditor_.setBounds(edit);
            bounds.removeFromBottom(6);
        }
        table_.setBounds(bounds);
    }

private:
    struct Field final {
        juce::Label label;
        juce::TextEditor editor;
        juce::ComboBox combo;
        bool isCombo { false };
        int page { 0 };
        /** The design value this field sets by hand; empty for a spec field. */
        std::string key;
        juce::Component& control() { return isCombo ? static_cast<juce::Component&>(combo) : editor; }
    };

    static constexpr int enginePage = 0;
    static constexpr int intakePage = 1;
    static constexpr int exhaustPage = 2;

    void addField(Field& field, const char* label, const char* text) {
        field.page = currentPage_;
        field.label.setText(utf8(label), juce::dontSendNotification);
        field.label.setColour(juce::Label::textColourId, ui::colours::muted);
        field.editor.setText(utf8(text), false);
        field.editor.onTextChange = [this] { startTimer(250); };
        addAndMakeVisible(field.label);
        addAndMakeVisible(field.editor);
        fields_.push_back(&field);
    }

    /** A design value set before the build: empty, it shows the rule's value
        in grey and the rule decides. */
    void addKeyed(Field& field, const char* label, const char* key, int page) {
        addField(field, label, "");
        field.page = page;
        field.key = key;
        field.editor.setTooltip(utf8("Empty: the rule's value, shown in grey. Type a value to set it by hand."));
    }

    void addChoice(Field& field, const char* label, std::initializer_list<const char*> options) {
        field.page = currentPage_;
        field.isCombo = true;
        field.label.setText(utf8(label), juce::dontSendNotification);
        field.label.setColour(juce::Label::textColourId, ui::colours::muted);
        auto id = 1;
        for (const auto* option : options) field.combo.addItem(utf8(option), id++);
        field.combo.setSelectedItemIndex(0, juce::dontSendNotification);
        field.combo.onChange = [this] {
            showMode();
            redesign();
        };
        addAndMakeVisible(field.label);
        addAndMakeVisible(field.combo);
        fields_.push_back(&field);
    }

    [[nodiscard]] std::vector<Field*> visibleFields() {
        std::vector<Field*> visible;
        for (auto* field : fields_)
            if (field->label.isVisible()) visible.push_back(field);
        return visible;
    }

    /** Whether a field describes this engine, whatever page is shown. A
        keyed field shows when the last design derived its value. */
    [[nodiscard]] bool applies(const Field& field) const {
        const auto advanced = advanced_.getToggleState();
        const auto layout = layouts[static_cast<std::size_t>(std::max(0, layout_.combo.getSelectedItemIndex()))];
        if (!field.key.empty()) return designedKeys_.contains(field.key);
        // A rotary's rotors stand in line and fire as they are spaced; its
        // size is its displacement.
        if (rotarySelected()
            && (&field == &layout_ || &field == &bankAngle_ || &field == &bankCount_ || &field == &bore_
                || &field == &stroke_ || &field == &firingOrder_ || &field == &crankPins_
                || &field == &crankOffsets_ || &field == &bankAngles_))
            return false;
        if (&field == &bankAngle_) return layout == EngineLayout::vLayout || layout == EngineLayout::custom;
        if (&field == &bankCount_) return layout == EngineLayout::custom;
        if (&field == &boost_) return induction_.combo.getSelectedItemIndex() > 0;
        if (&field == &twoStrokeIntake_) return cycle_.combo.getSelectedItemIndex() == 1;
        if (&field == &throttles_)
            return cycle_.combo.getSelectedItemIndex() == 0 && fuel_.combo.getSelectedItemIndex() != 1;
        if (&field == &turbos_) return induction_.combo.getSelectedItemIndex() == 1;
        if (&field == &firingOrder_) return advanced && layout != EngineLayout::radial;
        if (&field == &crankPins_)
            return advanced && (layout == EngineLayout::vLayout || layout == EngineLayout::custom);
        if (&field == &crankOffsets_) return advanced;
        if (&field == &bankAngles_) return advanced && layout == EngineLayout::custom;
        return true;
    }

    [[nodiscard]] bool rotarySelected() const { return cycle_.combo.getSelectedItemIndex() == 2; }

    /** Shows the fields of the page shown that apply to this engine. */
    void applyVisibility() {
        cylinders_.label.setText(utf8(rotarySelected() ? "Rotors" : "Cylinders"), juce::dontSendNotification);
        displacement_.label.setText(utf8(rotarySelected() ? "Displacement (L, Mazda's)" : "or displacement (L)"),
            juce::dontSendNotification);
        displacement_.editor.setTooltip(rotarySelected()
            ? utf8("The whole engine's, as Mazda counts it: one face a rotor. A 13B (2 rotors) is 1.3 L; it sweeps "
                   "2.6 L in two turns, as a 2.6 L four-stroke breathes. 8 L on 4 rotors makes rotors of 2 L.")
            : juce::String());
        for (auto* field : fields_) {
            const auto visible = field->page == page_ && applies(*field);
            field->label.setVisible(visible);
            field->control().setVisible(visible);
        }
        resized();
        repaint();
    }

    void showMode() {
        const auto advanced = advanced_.getToggleState();
        applyVisibility();
        for (auto* component : std::initializer_list<juce::Component*> {
                 &overrideLabel_, &overrideEditor_, &overrideSet_, &overrideReset_ })
            component->setVisible(advanced);
        if (!advanced) overrides_.clear();
        resized();
        repaint();
        if (!advanced) redesign();
    }

    [[nodiscard]] Field* keyedField(const std::string& key) {
        for (auto* field : fields_)
            if (field->key == key) return field;
        return nullptr;
    }

    void timerCallback() override {
        stopTimer();
        redesign();
    }

    /** The spec the fields describe, or why they do not describe one. */
    [[nodiscard]] std::optional<EngineSpec> spec(juce::String& error) const {
        EngineSpec spec;
        spec.name = name_.editor.getText().trim().toStdString();
        spec.cycle = rotarySelected() ? EngineCycle::rotary
            : cycle_.combo.getSelectedItemIndex() == 1 ? EngineCycle::twoStroke : EngineCycle::fourStroke;
        spec.fuel = fuel_.combo.getSelectedItemIndex() == 1 ? FuelType::diesel : FuelType::gasoline;
        spec.use = uses[static_cast<std::size_t>(std::max(0, use_.combo.getSelectedItemIndex()))];
        spec.layout = rotarySelected() ? EngineLayout::inlineLayout
            : layouts[static_cast<std::size_t>(std::max(0, layout_.combo.getSelectedItemIndex()))];
        spec.induction = static_cast<Induction>(std::max(0, induction_.combo.getSelectedItemIndex()));
        // The fifth choice is a sequential pair.
        spec.sequentialTurbochargers = turbos_.combo.getSelectedItemIndex() == 4;
        spec.turbochargerCount = spec.sequentialTurbochargers ? 2U
            : static_cast<std::uint32_t>(std::max(0, turbos_.combo.getSelectedItemIndex()) + 1);
        const auto number = [this, &error](const Field& field, double& target) {
            if (!applies(field)) return true;
            const auto value = numberOf(field.editor.getText());
            if (!value) {
                error = field.label.getText() + utf8(" must be a positive number.");
                return false;
            }
            target = *value;
            return true;
        };
        auto cylinders = 0.0;
        auto banks = 0.0;
        if (!number(cylinders_, cylinders) || !number(bankAngle_, spec.bankAngleDegrees) || !number(bankCount_, banks)
            || !number(bore_, spec.boreMm) || !number(stroke_, spec.strokeMm)
            || !number(displacement_, spec.displacementLitres) || !number(boost_, spec.boostPressureRatio))
            return std::nullopt;
        if (cylinders != std::round(cylinders) || banks != std::round(banks)) {
            error = utf8("Cylinders and banks are whole numbers.");
            return std::nullopt;
        }
        spec.cylinderCount = static_cast<std::uint32_t>(cylinders);
        spec.bankCount = static_cast<std::uint32_t>(banks);
        if (spec.displacementLitres > 0.0 && spec.boreMm > 0.0 && spec.strokeMm > 0.0) {
            error = utf8("Give either bore and stroke or the displacement, not both.");
            return std::nullopt;
        }
        if (applies(firingOrder_)) {
            const auto order = numbersOf(firingOrder_.editor.getText());
            if (!order) {
                error = utf8("The firing order is a list of cylinder ids.");
                return std::nullopt;
            }
            for (const auto id : *order) spec.firingOrder.push_back(static_cast<std::uint32_t>(id));
        }
        if (applies(twoStrokeIntake_)) {
            const auto intake = twoStrokeIntake_.combo.getSelectedItemIndex();
            spec.twoStrokeIntake = intake > 0 ? TwoStrokeIntake::cylinderPort : TwoStrokeIntake::crankcaseReed;
            spec.twoStrokeIntakeReed = intake != 2;
        }
        if (applies(crankPins_))
            spec.crankPins = static_cast<CrankPins>(std::max(0, crankPins_.combo.getSelectedItemIndex()));
        if (applies(crankOffsets_)) {
            const auto offsets = numbersOf(crankOffsets_.editor.getText());
            if (!offsets) {
                error = utf8("The crank offsets are a list of degrees.");
                return std::nullopt;
            }
            spec.crankOffsetsDegrees = *offsets;
        }
        if (applies(bankAngles_)) {
            // Signed angles: read them as they are written.
            auto tokens = juce::StringArray::fromTokens(bankAngles_.editor.getText().replaceCharacters(",;", "  "),
                " ", "");
            tokens.removeEmptyStrings();
            for (const auto& token : tokens) {
                if (!token.containsOnly("-+0123456789.")) {
                    error = utf8("The bank angles are a list of degrees.");
                    return std::nullopt;
                }
                spec.bankAnglesDegrees.push_back(token.getDoubleValue());
            }
        }
        spec.fuelSystem = static_cast<FuelSystem>(std::max(0, fuelSystem_.combo.getSelectedItemIndex()));
        spec.intakeStyle = static_cast<IntakeStyle>(std::max(0, intakeStyle_.combo.getSelectedItemIndex()));
        if (applies(throttles_))
            spec.throttles = static_cast<ThrottleLayout>(std::max(0, throttles_.combo.getSelectedItemIndex()));
        spec.exhaustSystem = static_cast<ExhaustSystem>(std::max(0, exhaustSystem_.combo.getSelectedItemIndex()));
        spec.exhaustSilencer = static_cast<ExhaustSilencer>(std::max(0, silencer_.combo.getSelectedItemIndex()));
        spec.overrides = overrides_;
        // A value typed in a field is the hand-set value of its key, over one
        // set in the table. A field whose key the design no longer derives
        // is left out, or it would be refused as unknown.
        for (const auto* field : fields_) {
            if (field->key.empty() || !applies(*field)) continue;
            const auto text = field->editor.getText().trim();
            if (text.isEmpty()) continue;
            const auto value = numberOf(text);
            if (!value) {
                error = field->label.getText() + utf8(" must be a positive number.");
                return std::nullopt;
            }
            spec.overrides[field->key] = *value;
        }
        return spec;
    }

    /** A name from what the engine is ("Two-stroke Inline Twin"), until one
        is typed. */
    void suggestName() {
        if (nameTyped_) return;
        static constexpr std::array<const char*, 16> counts { "Single", "Twin", "Three", "Four", "Five", "Six",
            "Seven", "Eight", "Nine", "Ten", "Eleven", "Twelve", "Thirteen", "Fourteen", "Fifteen", "Sixteen" };
        static constexpr std::array<const char*, 5> layoutNames { "Inline", "V", "Flat", "Radial", "W" };
        const auto count = numberOf(cylinders_.editor.getText()).value_or(0.0);
        juce::String name;
        if (fuel_.combo.getSelectedItemIndex() == 1) name << "Diesel ";
        if (cycle_.combo.getSelectedItemIndex() == 1) name << "Two-stroke ";
        if (rotarySelected()) {
            name << (count >= 2.0 && count <= 16.0 && count == std::round(count)
                    ? juce::String(counts[static_cast<std::size_t>(count) - 1U]) : juce::String(juce::roundToInt(count)))
                 << "-Rotor";
            if (count == 1.0) name = "Single-Rotor";
        } else if (count == 1.0) {
            name << "Single";
        } else {
            name << layoutNames[static_cast<std::size_t>(
                        std::clamp(layout_.combo.getSelectedItemIndex(), 0, static_cast<int>(layoutNames.size()) - 1))]
                 << " ";
            if (count >= 2.0 && count <= 16.0 && count == std::round(count))
                name << counts[static_cast<std::size_t>(count) - 1U];
            else
                name << juce::String(juce::roundToInt(count));
        }
        name_.editor.setText(name, false);
    }

    void redesign() {
        suggestName();
        designed_ = {};
        juce::String error;
        if (!partsError_.empty()) error = utf8("The parts library did not load: ") + utf8(partsError_.c_str());
        else if (const auto described = spec(error)) designed_ = designEngine(*described, parts_);
        if (error.isEmpty() && !designed_.config) error = utf8(designed_.error.c_str());
        if (const auto& turbo = designed_.config; turbo && turbo->forcedInduction.enabled
            && turbo->forcedInduction.type == ForcedInductionType::turbocharger
            && turbo->forcedInduction.turbochargerCount > 1U && !turbo->forcedInduction.sequential) {
            const auto places = EngineSimulator::turbinePlaceCount(*turbo);
            if (turbo->forcedInduction.turbochargerCount > places) {
                error = utf8("This exhaust drives ") + juce::String(static_cast<int>(places))
                    + utf8(places == 1U ? " turbocharger" : " turbochargers")
                    + utf8(", one a collector: choose fewer, the automatic exhaust, or a sequential pair.");
                designed_ = {};
            }
        }
        build_.setEnabled(designed_.config.has_value() && !probing_);
        if (designed_.config) learnKeys();
        if (designed_.config) {
            const auto& config = *designed_.config;
            const auto balance = analyseCrankBalance(config);
            juce::String order;
            for (const auto id : config.firingOrder) order << (order.isEmpty() ? "" : "-") << static_cast<int>(id);
            juce::String intervals;
            auto even = true;
            for (const auto gap : balance.firingIntervalsDegrees) {
                even = even && std::abs(gap - balance.firingIntervalsDegrees.front()) < 0.5;
                intervals << (intervals.isEmpty() ? "" : "/") << juce::roundToInt(gap);
            }
            const auto power = std::find_if(designed_.values.begin(), designed_.values.end(),
                [](const DesignValue& value) { return value.key == "estimated_power_kw"; });
            status_.setColour(juce::Label::textColourId, ui::colours::text);
            const auto rotaryEngine = config.cycle == EngineCycle::rotary;
            status_.setText((rotaryEngine
                        ? juce::String(config.rotary.rotorCount) + utf8(" rotors of ")
                            + juce::String(juce::roundToInt(rotaryFaceDisplacementLitres(config.rotary) * 1'000.0))
                            + utf8(" cc a face (") + ui::fixed(breathingDisplacementLitres(config), 2)
                            + utf8(" L swept in two turns), ")
                        : ui::fixed(engineDisplacementLitres(config), 2) + utf8(" L, ")
                            + juce::String(config.cylinders.size()) + utf8(" cylinders, "))
                    + utf8("redline ")
                    + juce::String(juce::roundToInt(config.redlineRpm)) + utf8(" rpm, about ")
                    + (power != designed_.values.end() ? juce::String(juce::roundToInt(power->value)) : juce::String("?"))
                    + utf8(" kW (estimate).\nFires ") + order + utf8(even ? " evenly" : ", intervals ") + (even ? juce::String() : intervals)
                    + (rotaryEngine ? utf8(". A rotor reciprocates nothing: its eccentric is balanced by counterweights.")
                        : utf8(". Free primary force ") + ui::fixed(balance.primaryForce, 2) + utf8(", secondary ")
                            + ui::fixed(balance.secondaryForce, 2) + utf8("; couples ")
                            + ui::fixed(balance.primaryCouple, 2) + utf8(" / ") + ui::fixed(balance.secondaryCouple, 2)
                            + utf8(" (one cylinder's m r w², x pitch)."))
                    + utf8(" The ignition is a template, not yet calibrated."),
                juce::dontSendNotification);
        } else {
            status_.setColour(juce::Label::textColourId, ui::colours::critical);
            status_.setText(error, juce::dontSendNotification);
        }
        table_.updateContent();
        table_.repaint();
        showSelected();
    }

    /** The keys this design derives, and each keyed field's grey rule value.
        A failed design keeps the last ones, so its fields stay put. */
    void learnKeys() {
        std::set<std::string> keys;
        for (const auto& value : designed_.values) {
            if (!value.settable) continue;
            keys.insert(value.key);
            if (auto* field = keyedField(value.key))
                field->editor.setTextToShowWhenEmpty(shown(value.value) + (value.unit.empty() ? juce::String()
                    : " " + utf8(value.unit.c_str())), ui::colours::label);
        }
        if (keys == designedKeys_) return;
        designedKeys_ = std::move(keys);
        applyVisibility();
    }

    int getNumRows() override { return static_cast<int>(designed_.values.size()); }

    void paintRowBackground(juce::Graphics& graphics, int row, int, int, bool selected) override {
        graphics.fillAll(selected ? ui::colours::selection : row % 2 == 0 ? ui::colours::panel : ui::colours::panelRaised);
    }

    void paintCell(juce::Graphics& graphics, int row, int column, int width, int height, bool) override {
        if (row < 0 || row >= getNumRows()) return;
        const auto& value = designed_.values[static_cast<std::size_t>(row)];
        juce::String text;
        auto colour = ui::colours::text;
        switch (column) {
        case 1: text = utf8(value.label.c_str()); break;
        case 2:
            text = value.settable ? shown(value.value) + " " + utf8(value.unit.c_str()) : juce::String();
            colour = value.overridden ? ui::colours::accentLight : ui::colours::text;
            break;
        case 3:
            text = value.overridden ? utf8("you") : utf8("rule");
            colour = value.overridden ? ui::colours::accentLight : ui::colours::label;
            break;
        default: text = utf8(value.rule.c_str()); colour = ui::colours::muted; break;
        }
        graphics.setColour(colour);
        graphics.setFont(column == 2 ? ui::monoFont(13.0F, false) : ui::uiFont(13.0F));
        graphics.drawText(text, 6, 0, width - 8, height, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged(int) override { showSelected(); }

    [[nodiscard]] const DesignValue* selectedValue() const {
        const auto row = table_.getSelectedRow();
        if (row < 0 || row >= static_cast<int>(designed_.values.size())) return nullptr;
        const auto& value = designed_.values[static_cast<std::size_t>(row)];
        return value.settable ? &value : nullptr;
    }

    void showSelected() {
        const auto* value = selectedValue();
        overrideLabel_.setText(value ? utf8(value->label.c_str()) + (value->unit.empty() ? juce::String()
                                           : utf8(" (") + utf8(value->unit.c_str()) + utf8(")"))
                                     : utf8("Select a value to set it by hand"),
            juce::dontSendNotification);
        overrideEditor_.setText(value ? shown(value->value) : juce::String(), false);
        overrideEditor_.setEnabled(value != nullptr);
        overrideSet_.setEnabled(value != nullptr);
        overrideReset_.setEnabled(value != nullptr && value->overridden);
    }

    void setOverride() {
        const auto* value = selectedValue();
        if (value == nullptr) return;
        const auto text = overrideEditor_.getText().trim();
        if (text.isEmpty() || !text.containsOnly("-0123456789.")) return;
        if (auto* field = keyedField(value->key); field != nullptr && text.containsOnly("0123456789.")) {
            field->editor.setText(text, false);
            overrides_.erase(value->key);
        } else {
            overrides_[value->key] = text.getDoubleValue();
        }
        redesign();
    }

    void resetOverride() {
        if (const auto* value = selectedValue()) {
            const auto key = value->key;
            if (auto* field = keyedField(key)) field->editor.setText({}, false);
            overrides_.erase(key);
            redesign();
        }
    }

    void build() {
        // A field typed less than 250 ms ago has not redesigned yet: Build
        // copied the design before it (audit APP-06).
        if (isTimerRunning()) {
            stopTimer();
            redesign();
        }
        if (!designed_.config) return;
        auto config = *designed_.config;
        const auto voicing = loadAudioVoicing(catalogRoot_, "", "");
        if (!voicing) {
            status_.setColour(juce::Label::textColourId, ui::colours::critical);
            status_.setText(utf8("The default voicing did not load: ") + utf8(voicing.error.c_str()),
                juce::dontSendNotification);
            return;
        }
        config.audioVoicing = voicing.voicing;
        checkRealtimeThenBuild(std::move(config));
    }

    /** Real time is a hard limit: a design is run off-screen before it is built
     * (journal 2026-10-19: a 12-cylinder sport car, a two-stroke four and a
     * diesel V8 all came out under real time, and a quad-turbo W16 at half). */
    void checkRealtimeThenBuild(EngineConfig config) {
        if (probing_) return;
        if (probe_.joinable()) probe_.join();
        probing_ = true;
        build_.setEnabled(false);
        livePausedBefore_ = pauseLive_ ? pauseLive_(true) : false;
        status_.setColour(juce::Label::textColourId, ui::colours::text);
        status_.setText(utf8("Checking that this engine runs in real time on this computer, then finding its "
                             "knock-limited spark on the dyno (some seconds)…"),
            juce::dontSendNotification);
        cancelProbe_.store(false);
        auto safe = juce::Component::SafePointer<DesignerContent>(this);
        probe_ = std::thread([this, safe, config = std::move(config)]() mutable {
            auto capacity = measureRealtimeCapacity(config, 1.5, 30.0, &cancelProbe_);
            if (cancelProbe_.load()) return;
            // The template map is held under the spark this design knocks at
            // (journal 2026-10-28); if that cannot be measured, the knock
            // control alone holds it, as before.
            auto knockLimit = calibrateKnockLimit(config, &cancelProbe_);
            if (cancelProbe_.load()) return;
            if (knockLimit.error.empty()) config.ignition.knockLimitCurve = std::move(knockLimit.curve);
            juce::MessageManager::callAsync([safe, config = std::move(config), capacity]() mutable {
                if (safe) safe->probeFinished(std::move(config), capacity);
            });
        });
    }

    void stopProbe() {
        cancelProbe_.store(true);
        if (probe_.joinable()) probe_.join();
        if (probing_ && pauseLive_) pauseLive_(livePausedBefore_);
        probing_ = false;
    }

    void probeFinished(EngineConfig config, const RealtimeCapacity& capacity) {
        if (!probing_) return;
        probing_ = false;
        if (pauseLive_) pauseLive_(livePausedBefore_);
        build_.setEnabled(designed_.config.has_value());
        const auto rpm = juce::String(juce::roundToInt(capacity.measuredRpm > 0.0 ? capacity.measuredRpm
                                                                                     : capacity.holdRpm));
        if (capacity.error.empty() && capacity.factor >= realtimeCapacityMargin) {
            if (buildCallback_(config)) close_();
            return;
        }
        const auto message = capacity.error.empty()
            ? utf8("At ") + rpm + utf8(" rpm this computer runs the engine's physics at ")
                + ui::fixed(capacity.factor, 2) + utf8(utf8Times)
                + utf8(" real time; the sound and the 3-D view need about ")
                + ui::fixed(realtimeCapacityMargin, 2) + utf8(utf8Times)
                + utf8(". It will lag, then go dull and silent.\n\nEach cylinder costs physics time, and more so "
                       "at high speed: fewer cylinders or a lower redline bring it back.")
            : utf8("The real-time check did not finish (") + utf8(capacity.error.c_str())
                + utf8("), so whether this engine runs in real time is not known.");
        status_.setColour(juce::Label::textColourId, ui::colours::critical);
        status_.setText(message, juce::dontSendNotification);
        auto safe = juce::Component::SafePointer<DesignerContent>(this);
        ui::showOkCancel(this, juce::MessageBoxIconType::WarningIcon,
            utf8(capacity.error.empty() ? "Not real time" : "Real time not checked"), message,
            utf8("Build anyway"), utf8("Back"),
            [safe, config = std::move(config)](bool accepted) {
                if (safe && accepted && safe->buildCallback_(config)) safe->close_();
            });
    }

    static constexpr const char* utf8Times = "\xc3\x97";

    std::filesystem::path catalogRoot_;
    bool nameTyped_ { false };
    BuildCallback buildCallback_;
    PauseCallback pauseLive_;
    std::function<void()> close_;
    std::thread probe_;
    std::atomic<bool> cancelProbe_ { false };
    bool probing_ { false };
    bool livePausedBefore_ { false };
    PartsLibrary parts_;
    std::string partsError_;
    DesignedEngine designed_;
    std::map<std::string, double> overrides_;
    std::vector<Field*> fields_;
    std::set<std::string> designedKeys_;
    int currentPage_ { enginePage };
    int page_ { enginePage };
    std::array<juce::TextButton, 3> pageButtons_;
    Field name_, cycle_, fuel_, use_, layout_, cylinders_, bankAngle_, bankCount_, bore_, stroke_, displacement_,
        rotorRadius_, eccentricity_, rotorWidth_, induction_, boost_, turbos_, firingOrder_, crankPins_, crankOffsets_, bankAngles_;
    Field redline_, revLimit_, idle_, compression_;
    Field fuelSystem_, intakeStyle_, throttles_, twoStrokeIntake_, throttleCount_, throttleDiameter_, runnerLength_,
        runnerDiameter_, plenum_, airbox_, snorkelLength_, snorkelBore_, bellmouth_, injectionStart_, injectionEnd_, mainJet_, pilotJet_,
        venturi_, pumpStroke_, starterJet_;
    Field exhaustSystem_, silencer_, primaryLength_, primaryDiameter_, collectorDiameter_, midpipeLength_,
        midpipeDiameter_, splitPosition_, crossoverPosition_, balanceLength_, balanceDiameter_, xCoupling_,
        silencerDiameter_, silencerLength_, silencerLoss_, tailpipe_, outletDiameter_, chamberLength_;
    juce::TableListBox table_;
    juce::Label overrideLabel_;
    juce::TextEditor overrideEditor_;
    juce::TextButton overrideSet_ { utf8("Set") };
    juce::TextButton overrideReset_ { utf8("Rule") };
    juce::Label status_;
    juce::TextButton advanced_ { utf8("Advanced") };
    juce::TextButton build_ { utf8("Build and run") };
    juce::TextButton cancel_ { utf8("Cancel") };
};

EngineDesignerWindow::EngineDesignerWindow(std::filesystem::path catalogRoot, BuildCallback buildCallback,
                                           PauseCallback pauseLive)
    : juce::DocumentWindow("EngineLab - New engine", ui::colours::background, juce::DocumentWindow::closeButton,
          true) {
    content_ = new DesignerContent(std::move(catalogRoot), std::move(buildCallback), std::move(pauseLive),
        [this] { setVisible(false); });
    setContentOwned(content_, true);
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(1'000, 720, 2'000, 1'300);
    ui::centreWithinScreen(*this, 1'180, 800);
}

EngineDesignerWindow::~EngineDesignerWindow() = default;

void EngineDesignerWindow::closeButtonPressed() { content_->cancel(); }

} // namespace enginelab
