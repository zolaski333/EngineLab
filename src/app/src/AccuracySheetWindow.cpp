#include <enginelab/app/AccuracySheetWindow.hpp>

#include <enginelab/app/Theme.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace enginelab {
namespace {

using ui::utf8;

/** Gaps beyond this are outside the project's envelope against makers
    (tests/reference-data/catalog-manufacturer-sources.md: the common 15 %). */
constexpr double envelopePercent = 15.0;

constexpr int nameRowHeight = 24;
constexpr int figureRowHeight = 20;
constexpr int textRowHeight = 18;
constexpr int blockGap = 12;
constexpr int sidePadding = 16;
/** Room above the first block for the running engine's highlight. */
constexpr int topPadding = 8;
constexpr int columnWidths[] { 80, 180, 180, 96, 160, 96 };

[[nodiscard]] std::optional<double> number(const juce::String& field) {
    const auto text = field.trim();
    if (text.isEmpty() || !text.containsOnly("0123456789.-+eE")) return std::nullopt;
    const auto value = text.getDoubleValue();
    return std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
}

[[nodiscard]] juce::String rpmText(double rpm) {
    auto digits = juce::String(static_cast<long long>(std::llround(rpm)));
    for (auto at = digits.length() - 3; at > 0; at -= 3) digits = digits.substring(0, at) + "," + digits.substring(at);
    return digits + " rpm";
}

[[nodiscard]] juce::String figureText(double value, double rpm, const juce::String& unit) {
    return ui::fixed(value, 1) + " " + unit + "  @ " + rpmText(rpm);
}

[[nodiscard]] juce::Colour gapColour(std::optional<double> gap, bool accepted) {
    if (!gap) return ui::colours::muted;
    if (std::abs(*gap) <= envelopePercent) return ui::colours::ok;
    return accepted ? ui::colours::warn : ui::colours::critical;
}

[[nodiscard]] int blockHeight(const AccuracyEngine& engine) {
    auto height = nameRowHeight + 2 * figureRowHeight + textRowHeight;
    if (engine.power.note.isNotEmpty() || engine.torque.note.isNotEmpty()) height += textRowHeight;
    return height + blockGap;
}

[[nodiscard]] juce::String sourceLine(const AccuracyEngine& engine) {
    if (engine.power.source == engine.torque.source) return utf8("Source: ") + engine.power.source;
    return utf8("Power: ") + engine.power.source + utf8("; torque: ") + engine.torque.source;
}

[[nodiscard]] juce::String noteLine(const AccuracyEngine& engine) {
    if (engine.power.note == engine.torque.note) return engine.power.note;
    if (engine.power.note.isEmpty()) return utf8("Torque: ") + engine.torque.note;
    if (engine.torque.note.isEmpty()) return utf8("Power: ") + engine.power.note;
    return utf8("Power: ") + engine.power.note + utf8("; torque: ") + engine.torque.note;
}

} // namespace

juce::StringArray splitCsvLine(const juce::String& line) {
    juce::StringArray fields;
    juce::String field;
    auto quoted = false;
    for (auto p = line.getCharPointer(); !p.isEmpty();) {
        const auto c = p.getAndAdvance();
        if (quoted) {
            if (c == '"') {
                if (*p == '"') {
                    field << '"';
                    ++p;
                } else {
                    quoted = false;
                }
            } else {
                field << juce::String::charToString(c);
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            fields.add(field);
            field.clear();
        } else if (c != '\r') {
            field << juce::String::charToString(c);
        }
    }
    fields.add(field);
    return fields;
}

AccuracySheet parseAccuracySheet(const juce::String& text) {
    AccuracySheet sheet;
    juce::StringArray lines;
    lines.addLines(text);
    juce::StringArray header;
    for (const auto& line : lines) {
        if (line.trim().isEmpty()) continue;
        if (line.startsWithChar('#')) {
            sheet.provenance.add(line.substring(1).trim());
            continue;
        }
        const auto fields = splitCsvLine(line);
        if (header.isEmpty()) {
            header = fields;
            for (const auto* column : { "engine", "metric", "maker_value", "maker_rpm", "sim_peak", "sim_peak_rpm",
                                        "sim_at_maker_rpm", "hold_at_maker_rpm", "source", "note" })
                if (!header.contains(column)) {
                    sheet.error = utf8("The sheet has no column ") + column;
                    return sheet;
                }
            continue;
        }
        if (fields.size() != header.size()) {
            sheet.error = utf8("A row of the sheet has ") + juce::String(fields.size()) + utf8(" fields, not ")
                        + juce::String(header.size());
            return sheet;
        }
        const auto field = [&](const char* column) { return fields[header.indexOf(column)]; };
        AccuracyFigure figure;
        figure.maker = number(field("maker_value"));
        figure.makerRpm = number(field("maker_rpm")).value_or(0.0);
        const auto peak = number(field("sim_peak"));
        const auto peakRpm = number(field("sim_peak_rpm"));
        if (!peak || !peakRpm) {
            sheet.error = utf8("A row of the sheet has no simulated peak: ") + field("engine");
            return sheet;
        }
        figure.simulatedPeak = *peak;
        figure.simulatedPeakRpm = *peakRpm;
        figure.atMakerRpm = number(field("sim_at_maker_rpm"));
        figure.hold = field("hold_at_maker_rpm");
        figure.source = field("source");
        figure.note = field("note");
        const auto name = field("engine");
        if (sheet.engines.empty() || sheet.engines.back().name != name) sheet.engines.push_back({ name, {}, {} });
        const auto metric = field("metric");
        if (metric == "power_kw") sheet.engines.back().power = std::move(figure);
        else if (metric == "torque_nm") sheet.engines.back().torque = std::move(figure);
        else {
            sheet.error = utf8("Unknown figure in the sheet: ") + metric;
            return sheet;
        }
    }
    if (sheet.engines.empty() && sheet.error.isEmpty()) sheet.error = utf8("The sheet lists no engine");
    return sheet;
}

AccuracySheet loadAccuracySheet(const juce::File& file) {
    if (!file.existsAsFile()) {
        AccuracySheet missing;
        missing.error = file.getFullPathName() + utf8(" is missing: scripts/accuracy-sheet.ps1 writes it");
        return missing;
    }
    return parseAccuracySheet(file.loadFileAsString());
}

juce::File accuracySheetFile(const juce::File& catalogRoot) {
    return catalogRoot.getChildFile("assets").getChildFile("accuracy-sheet.csv");
}

std::optional<double> gapPercent(std::optional<double> simulated, std::optional<double> maker) {
    if (!simulated || !maker || !(*maker > 0.0)) return std::nullopt;
    return (*simulated - *maker) / *maker * 100.0;
}

juce::String describeGap(std::optional<double> gap) {
    if (!gap) return utf8("no maker figure");
    return (*gap > 0.0 ? utf8("+") : juce::String()) + ui::fixed(*gap, 1) + utf8(" %");
}

/** Every engine as a block: its name, its power and torque rows, its source
    and its note. */
class AccuracySheetWindow::Table final : public juce::Component {
public:
    explicit Table(AccuracySheet sheet) : sheet_(std::move(sheet)) { setSize(980, preferredHeight()); }

    [[nodiscard]] int preferredHeight() const {
        auto height = topPadding;
        for (const auto& engine : sheet_.engines) height += blockHeight(engine);
        return std::max(height, 40);
    }

    void setRunningEngine(const juce::String& name) {
        running_ = name;
        repaint();
    }

    /** The top of the running engine's block, if it is on the sheet. */
    [[nodiscard]] std::optional<int> runningEngineY() const {
        auto y = topPadding;
        for (const auto& engine : sheet_.engines) {
            if (engine.name == running_) return y;
            y += blockHeight(engine);
        }
        return std::nullopt;
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(ui::colours::panel);
        auto y = topPadding;
        for (const auto& engine : sheet_.engines) {
            const auto height = blockHeight(engine);
            auto block = juce::Rectangle<int>(0, y, getWidth(), height - blockGap).reduced(sidePadding, 0);
            if (engine.name == running_)
                ui::fillCard(g, block.toFloat().expanded(8.0F, 4.0F), 6.0F, ui::colours::selection, ui::colours::lineStrong);
            auto name = block.removeFromTop(nameRowHeight);
            g.setFont(ui::uiMediumFont(16.0F));
            g.setColour(engine.name == running_ ? ui::colours::accent : ui::colours::text);
            g.drawFittedText(engine.name + (engine.name == running_ ? utf8("   (running)") : juce::String()),
                             name, juce::Justification::centredLeft, 1);
            paintFigure(g, block.removeFromTop(figureRowHeight), utf8("Power"), engine.power, utf8("kW"));
            paintFigure(g, block.removeFromTop(figureRowHeight), utf8("Torque"), engine.torque, utf8("N.m"));
            g.setFont(ui::uiFont(13.0F));
            g.setColour(ui::colours::muted);
            g.drawFittedText(sourceLine(engine), block.removeFromTop(textRowHeight), juce::Justification::centredLeft, 1);
            const auto note = noteLine(engine);
            if (note.isNotEmpty()) {
                g.setColour(ui::colours::accent);
                g.drawFittedText(note, block.removeFromTop(textRowHeight), juce::Justification::centredLeft, 1);
            }
            y += height;
        }
    }

private:
    void paintFigure(juce::Graphics& g, juce::Rectangle<int> row, const juce::String& label,
                     const AccuracyFigure& figure, const juce::String& unit) const {
        const auto column = [&row](int index) { return row.removeFromLeft(columnWidths[index]); };
        g.setFont(ui::uiFont(14.0F));
        g.setColour(ui::colours::label);
        g.drawFittedText(label, column(0), juce::Justification::centredLeft, 1);
        g.setFont(ui::monoFont(13.0F, false));
        g.setColour(ui::colours::text);
        g.drawFittedText(figure.maker ? figureText(*figure.maker, figure.makerRpm, unit) : utf8("no maker figure"),
                         column(1), juce::Justification::centredLeft, 1);
        g.drawFittedText(figureText(figure.simulatedPeak, figure.simulatedPeakRpm, unit), column(2),
                         juce::Justification::centredLeft, 1);
        const auto accepted = figure.note.startsWith("Accepted");
        const auto peakGap = gapPercent(figure.simulatedPeak, figure.maker);
        g.setColour(gapColour(peakGap, accepted));
        g.drawFittedText(peakGap ? describeGap(peakGap) : utf8("-"), column(3), juce::Justification::centredLeft, 1);
        g.setColour(ui::colours::text);
        auto held = figure.atMakerRpm ? ui::fixed(*figure.atMakerRpm, 1) + " " + unit : utf8("-");
        if (figure.atMakerRpm && figure.hold != "PASS") held << utf8(" (not held)");
        g.drawFittedText(held, column(4), juce::Justification::centredLeft, 1);
        const auto heldGap = gapPercent(figure.atMakerRpm, figure.maker);
        g.setColour(gapColour(heldGap, accepted));
        g.drawFittedText(heldGap ? describeGap(heldGap) : utf8("-"), column(5), juce::Justification::centredLeft, 1);
    }

    AccuracySheet sheet_;
    juce::String running_ {};
};

class AccuracySheetWindow::Content final : public juce::Component {
public:
    static constexpr int headerHeight = 112;

    Content(AccuracySheet sheet, juce::String running)
        : error_(sheet.error), provenance_(sheet.provenance.size() > 1 ? sheet.provenance[1] : juce::String()),
          table_(std::move(sheet)) {
        table_.setRunningEngine(running);
        viewport_.setViewedComponent(&table_, false);
        viewport_.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport_);
        setSize(1'000, 720);
    }

    void setRunningEngine(const juce::String& name) {
        table_.setRunningEngine(name);
        if (const auto y = table_.runningEngineY()) viewport_.setViewPosition(0, std::max(0, *y - 8));
    }

    [[nodiscard]] Table& table() noexcept { return table_; }

    void paint(juce::Graphics& g) override {
        g.fillAll(ui::colours::panel);
        auto area = getLocalBounds().removeFromTop(headerHeight).reduced(sidePadding, 10);
        g.setFont(ui::uiMediumFont(18.0F));
        g.setColour(ui::colours::text);
        g.drawFittedText(utf8("How close each catalogue engine is to its maker"), area.removeFromTop(24),
                         juce::Justification::centredLeft, 1);
        g.setFont(ui::uiFont(13.0F));
        g.setColour(ui::colours::muted);
        const auto intro = error_.isNotEmpty()
            ? error_
            : utf8("Simulated figures come from a deterministic dyno run at full throttle (peaks over a 500 rpm grid, "
                   "production mesh), maker figures from the source shown. Gaps beyond 15 % are red; accepted "
                   "exceptions are amber. An engine without a sourced figure has none.");
        g.drawFittedText(intro, area.removeFromTop(36), juce::Justification::topLeft, 2);
        g.setFont(ui::uiFont(12.0F));
        g.drawFittedText(provenance_, area.removeFromTop(16), juce::Justification::centredLeft, 1);
        auto columns = area.removeFromTop(18);
        g.setFont(ui::sectionFont());
        g.setColour(ui::colours::label);
        const char* titles[] { "", "Maker", "Simulated peak", "Gap", "At the maker's speed", "Gap" };
        for (auto index = 0; index < 6; ++index)
            g.drawFittedText(utf8(titles[index]), columns.removeFromLeft(columnWidths[index]),
                             juce::Justification::centredLeft, 1);
    }

    void resized() override {
        viewport_.setBounds(getLocalBounds().withTrimmedTop(headerHeight));
        table_.setSize(std::max(viewport_.getMaximumVisibleWidth(), 900), table_.preferredHeight());
    }

private:
    juce::String error_;
    juce::String provenance_;
    Table table_;
    juce::Viewport viewport_;
};

AccuracySheetWindow::AccuracySheetWindow(AccuracySheet sheet, juce::String runningEngine)
    : juce::DocumentWindow(utf8("Accuracy sheet"), ui::colours::panel, juce::DocumentWindow::closeButton) {
    content_ = new Content(std::move(sheet), runningEngine);
    setContentOwned(content_, true);
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(900, 400, 2'400, 2'000);
    ui::centreWithinScreen(*this, getWidth(), getHeight());
    content_->setRunningEngine(runningEngine);
}

AccuracySheetWindow::~AccuracySheetWindow() = default;

void AccuracySheetWindow::closeButtonPressed() { setVisible(false); }

void AccuracySheetWindow::setRunningEngine(const juce::String& name) {
    if (content_ != nullptr) content_->setRunningEngine(name);
}

juce::Component& AccuracySheetWindow::table() noexcept { return content_->table(); }

} // namespace enginelab
