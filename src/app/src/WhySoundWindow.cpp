#include <enginelab/app/WhySoundWindow.hpp>

#include <enginelab/app/Theme.hpp>

#include <algorithm>
#include <cmath>

namespace enginelab {
namespace ui {
namespace {

constexpr int introGap = 12;
constexpr int headingGap = 6;
constexpr int lineGap = 5;
constexpr int sectionGap = 14;

const char* const introText =
    "Read-only. Firing intervals, pulse rates and lengths come from the engine's geometry and the published "
    "telemetry; every acoustic frequency is a plane-wave estimate, marked in the margin.";

[[nodiscard]] juce::Font fontFor(SoundExplanationView::Row::Kind kind) {
    switch (kind) {
    case SoundExplanationView::Row::Kind::intro: return uiFont(14.0F);
    case SoundExplanationView::Row::Kind::heading: return sectionFont();
    case SoundExplanationView::Row::Kind::line: break;
    }
    return uiFont(15.0F);
}

[[nodiscard]] juce::Colour colourFor(const SoundExplanationView::Row& row) {
    switch (row.kind) {
    case SoundExplanationView::Row::Kind::intro: return colours::muted;
    case SoundExplanationView::Row::Kind::heading: return colours::label;
    case SoundExplanationView::Row::Kind::line: break;
    }
    return row.estimate ? colours::muted : colours::text;
}

[[nodiscard]] juce::TextLayout layoutOf(const SoundExplanationView::Row& row, int width) {
    juce::AttributedString text;
    text.setWordWrap(juce::AttributedString::byWord);
    text.append(row.text, fontFor(row.kind), colourFor(row));
    juce::TextLayout layout;
    layout.createLayout(text, static_cast<float>(std::max(1, width)));
    return layout;
}

} // namespace

void SoundExplanationView::setSections(const std::vector<SoundExplanationSection>& sections) {
    auto same = sections.size() == sections_.size();
    for (std::size_t index = 0; same && index < sections.size(); ++index) {
        same = sections[index].title == sections_[index].title
            && sections[index].lines.size() == sections_[index].lines.size();
        for (std::size_t line = 0; same && line < sections[index].lines.size(); ++line)
            same = sections[index].lines[line].text == sections_[index].lines[line].text
                && sections[index].lines[line].estimate == sections_[index].lines[line].estimate;
    }
    if (same) return;
    sections_ = sections;
    const auto height = preferredHeight(getWidth());
    if (height != getHeight()) setSize(getWidth(), height);
    else resized();
    repaint();
}

std::vector<SoundExplanationView::Row> SoundExplanationView::layoutFor(int width) const {
    std::vector<Row> rows;
    const auto textWidth = std::max(40, width - 2 * margin);
    const auto lineWidth = std::max(40, textWidth - markerWidth);
    auto y = margin;
    const auto place = [&rows, &y](Row row, int x, int rowWidth, int gapAfter) {
        const auto height = static_cast<int>(std::ceil(layoutOf(row, rowWidth).getHeight()));
        row.bounds = { x, y, rowWidth, std::max(1, height) };
        y += row.bounds.getHeight() + gapAfter;
        rows.push_back(std::move(row));
    };
    place({ Row::Kind::intro, {}, false, juce::String::fromUTF8(introText) }, margin, textWidth, introGap);
    for (const auto& section : sections_) {
        place({ Row::Kind::heading, {}, false, juce::String::fromUTF8(section.title.c_str()) }, margin, textWidth,
              headingGap);
        for (const auto& line : section.lines)
            place({ Row::Kind::line, {}, line.estimate, juce::String::fromUTF8(line.text.c_str()) },
                  margin + markerWidth, lineWidth, lineGap);
        y += sectionGap - lineGap;
    }
    return rows;
}

int SoundExplanationView::preferredHeight(int width) const {
    const auto rows = layoutFor(width);
    return rows.empty() ? 2 * margin : rows.back().bounds.getBottom() + margin;
}

void SoundExplanationView::resized() { rows_ = layoutFor(getWidth()); }

void SoundExplanationView::paint(juce::Graphics& g) {
    g.fillAll(colours::panel);
    const auto clip = g.getClipBounds();
    for (const auto& row : rows_) {
        if (!row.bounds.intersects(clip)) continue;
        if (row.estimate) {
            g.setColour(colours::accentDeep);
            g.fillRect(juce::Rectangle<int>(margin, row.bounds.getY() + 3, 3, std::max(1, row.bounds.getHeight() - 6)));
        }
        layoutOf(row, row.bounds.getWidth()).draw(g, row.bounds.toFloat());
    }
}

} // namespace ui

class WhySoundWindow::Content final : public juce::Component {
public:
    Content() {
        viewport_.setViewedComponent(&view_, false);
        viewport_.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport_);
        setSize(720, 640);
    }

    void resized() override {
        viewport_.setBounds(getLocalBounds());
        const auto width = std::max(1, viewport_.getWidth() - viewport_.getScrollBarThickness());
        view_.setSize(width, view_.preferredHeight(width));
    }

    void paint(juce::Graphics& g) override { g.fillAll(ui::colours::panel); }

    ui::SoundExplanationView& view() noexcept { return view_; }

private:
    juce::Viewport viewport_;
    ui::SoundExplanationView view_;
};

WhySoundWindow::WhySoundWindow()
    : juce::DocumentWindow(ui::utf8("Why this sound"), ui::colours::panel, juce::DocumentWindow::closeButton) {
    content_ = new Content();
    setContentOwned(content_, true);
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(420, 320, 2000, 2000);
    ui::centreWithinScreen(*this, getWidth(), getHeight());
}

WhySoundWindow::~WhySoundWindow() = default;

void WhySoundWindow::closeButtonPressed() { setVisible(false); }

void WhySoundWindow::refresh(const EngineConfig& config, const EngineState& state) {
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto engineChanged = config.name != geometry_.engineName || config.cylinders.size() != geometry_.cylinderCount;
    if (engineChanged || now - geometryReadAtMs_ >= geometryIntervalMs) {
        geometry_ = analyseSoundGeometry(config);
        geometryReadAtMs_ = now;
        textReadAtMs_ = -1.0e12;
    }
    if (now - textReadAtMs_ < textIntervalMs) return;
    textReadAtMs_ = now;
    if (content_ != nullptr) content_->view().setSections(explainSound(geometry_, state));
}

void WhySoundWindow::refreshNow(const EngineConfig& config, const EngineState& state) {
    geometryReadAtMs_ = -1.0e12;
    textReadAtMs_ = -1.0e12;
    refresh(config, state);
}

ui::SoundExplanationView& WhySoundWindow::view() noexcept { return content_->view(); }

juce::Component* WhySoundWindow::content() const noexcept { return content_; }

} // namespace enginelab
