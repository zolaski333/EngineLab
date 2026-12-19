#include <enginelab/app/OffByDefaultWindow.hpp>

#include <enginelab/app/Theme.hpp>
#include <enginelab/foundation/OffByDefaultFeatures.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

namespace enginelab {
namespace {

using ui::utf8;

constexpr int sidePadding = 16;
constexpr int topPadding = 8;
constexpr int sectionHeight = 30;
constexpr int nameHeight = 22;
constexpr int lineGap = 3;
constexpr int blockGap = 14;
constexpr FeatureSwitch sections[] { FeatureSwitch::engineFile, FeatureSwitch::ecuTable, FeatureSwitch::appSetting };

[[nodiscard]] juce::String text(std::string_view view) {
    return juce::String::fromUTF8(view.data(), static_cast<int>(view.size()));
}

[[nodiscard]] juce::String sectionTitle(FeatureSwitch kind) {
    switch (kind) {
    case FeatureSwitch::engineFile: return utf8("SAVED WITH THE ENGINE");
    case FeatureSwitch::ecuTable: return utf8("IN THE ECU TABLES");
    case FeatureSwitch::appSetting: return utf8("SETTINGS OF THE APP");
    }
    return {};
}

/** A label in the label colour, then its text. */
[[nodiscard]] juce::AttributedString labelled(const juce::String& label, const juce::String& body,
                                              juce::Colour bodyColour) {
    juce::AttributedString string;
    string.setWordWrap(juce::AttributedString::byWord);
    string.append(label, ui::uiFont(13.0F), ui::colours::label);
    string.append(body, ui::uiFont(13.0F), bodyColour);
    return string;
}

[[nodiscard]] juce::AttributedString plain(const juce::String& body) {
    juce::AttributedString string;
    string.setWordWrap(juce::AttributedString::byWord);
    string.append(body, ui::uiFont(14.0F), ui::colours::text);
    return string;
}

[[nodiscard]] juce::String keysText(const OffByDefaultFeature& feature) {
    juce::String keys;
    for (const auto key : feature.keys) {
        if (key.empty()) continue;
        if (keys.isNotEmpty()) keys << utf8(", ");
        keys << text(key);
    }
    return keys;
}

} // namespace

/** Every feature as a block under its switch's section: its name, what it
    does, where it is turned on, its cost and its switch. */
class OffByDefaultWindow::Table final : public juce::Component {
public:
    Table() { setSize(980, 400); }

    void resized() override { layOut(); }

    [[nodiscard]] int preferredHeight() const noexcept { return height_; }
    [[nodiscard]] const std::vector<Row>& rows() const noexcept { return rows_; }

    void setWidthAndLayOut(int width) {
        layOutAt(width);
        setSize(width, height_);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(ui::colours::panel);
        for (const auto& header : headers_) {
            g.setFont(ui::sectionFont());
            g.setColour(ui::colours::label);
            g.drawText(header.second, juce::Rectangle<int>(sidePadding, header.first, getWidth() - 2 * sidePadding,
                                                           sectionHeight),
                       juce::Justification::bottomLeft, false);
            g.setColour(ui::colours::line);
            g.fillRect(sidePadding, header.first + sectionHeight + 2, getWidth() - 2 * sidePadding, 1);
        }
        for (const auto& block : blocks_) {
            const auto& feature = offByDefaultFeatures[block.feature];
            g.setFont(ui::uiMediumFont(16.0F));
            g.setColour(ui::colours::accent);
            g.drawText(text(feature.name), juce::Rectangle<int>(sidePadding, block.y, block.width, nameHeight),
                       juce::Justification::centredLeft, true);
            auto y = static_cast<float>(block.y + nameHeight);
            for (const auto& layout : block.layouts) {
                layout.draw(g, { static_cast<float>(sidePadding), y, static_cast<float>(block.width),
                                 layout.getHeight() });
                y += layout.getHeight() + static_cast<float>(lineGap);
            }
        }
    }

private:
    struct Block final {
        std::size_t feature {};
        int y {};
        int width {};
        std::array<juce::TextLayout, 4> layouts;
    };

    void layOut() {
        if (laidOutWidth_ != getWidth()) layOutAt(getWidth());
    }

    void layOutAt(int width) {
        laidOutWidth_ = width;
        blocks_.clear();
        headers_.clear();
        rows_.clear();
        const auto textWidth = std::max(200, width - 2 * sidePadding);
        auto y = topPadding;
        for (const auto kind : sections) {
            headers_.emplace_back(y, sectionTitle(kind));
            y += sectionHeight + 10;
            for (std::size_t index = 0; index < offByDefaultFeatures.size(); ++index) {
                const auto& feature = offByDefaultFeatures[index];
                if (feature.kind != kind) continue;
                Block block;
                block.feature = index;
                block.y = y;
                block.width = textWidth;
                const juce::AttributedString strings[] {
                    plain(text(feature.description)),
                    labelled(utf8("Turned on in: "), text(feature.whereOn), ui::colours::text),
                    labelled(utf8("Cost: "), text(feature.cost) + utf8("  (") + text(feature.costSource) + utf8(")"),
                             ui::colours::muted),
                    labelled(utf8("Switch: "), keysText(feature), ui::colours::faint),
                };
                auto textHeight = 0;
                for (std::size_t line = 0; line < block.layouts.size(); ++line) {
                    block.layouts[line].createLayout(strings[line], static_cast<float>(textWidth));
                    textHeight += static_cast<int>(std::ceil(block.layouts[line].getHeight())) + lineGap;
                }
                const auto height = nameHeight + textHeight;
                rows_.push_back({ text(feature.name), { sidePadding, y, textWidth, height }, textHeight });
                blocks_.push_back(std::move(block));
                y += height + blockGap;
            }
        }
        height_ = y + topPadding;
    }

    std::vector<Block> blocks_;
    std::vector<std::pair<int, juce::String>> headers_;
    std::vector<Row> rows_;
    int height_ { 0 };
    int laidOutWidth_ { -1 };
};

class OffByDefaultWindow::Content final : public juce::Component {
public:
    static constexpr int headerHeight = 84;

    Content() {
        viewport_.setViewedComponent(&table_, false);
        viewport_.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport_);
        setSize(1'000, 720);
    }

    [[nodiscard]] Table& table() noexcept { return table_; }
    [[nodiscard]] const Table& table() const noexcept { return table_; }

    void paint(juce::Graphics& g) override {
        g.fillAll(ui::colours::panel);
        auto area = getLocalBounds().removeFromTop(headerHeight).reduced(sidePadding, 10);
        g.setFont(ui::uiMediumFont(18.0F));
        g.setColour(ui::colours::text);
        g.drawFittedText(utf8("Features off by default (") + juce::String(offByDefaultFeatures.size()) + utf8(")"),
                         area.removeFromTop(24), juce::Justification::centredLeft, 1);
        g.setFont(ui::uiFont(13.0F));
        g.setColour(ui::colours::muted);
        g.drawFittedText(utf8("Every new feature ships off: a new or loaded engine runs without these until you turn "
                              "them on. Costs are measured ones, with the journal entry's date "
                              "(docs/journal.md); \"not measured\" means none measures it."),
                         area, juce::Justification::topLeft, 3);
    }

    void resized() override {
        viewport_.setBounds(getLocalBounds().withTrimmedTop(headerHeight));
        table_.setWidthAndLayOut(std::max(viewport_.getMaximumVisibleWidth(), minimumWidth - 20));
    }

private:
    Table table_;
    juce::Viewport viewport_;
};

OffByDefaultWindow::OffByDefaultWindow()
    : juce::DocumentWindow(utf8("Features off by default"), ui::colours::panel, juce::DocumentWindow::closeButton) {
    content_ = new Content();
    setContentOwned(content_, true);
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(minimumWidth, 400, 2'400, 2'000);
    ui::centreWithinScreen(*this, getWidth(), getHeight());
}

OffByDefaultWindow::~OffByDefaultWindow() = default;

void OffByDefaultWindow::closeButtonPressed() { setVisible(false); }

juce::Component& OffByDefaultWindow::table() noexcept { return content_->table(); }

std::vector<OffByDefaultWindow::Row> OffByDefaultWindow::rows() const { return content_->table().rows(); }

} // namespace enginelab
