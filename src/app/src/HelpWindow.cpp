#include <enginelab/app/HelpWindow.hpp>

#include <enginelab/app/ActionMap.hpp>
#include <enginelab/app/Theme.hpp>

namespace enginelab {
namespace ui {

juce::StringArray startHintLines(const ActionMap& keys) {
    return { utf8("Press ") + keyCapText(keys.shortcut(AppAction::ignition)) + utf8(": ignition on"),
             utf8("Hold ") + keyCapText(keys.shortcut(AppAction::starter)) + utf8(" until the engine runs, then let go"),
             utf8("Hold ") + keyCapText(keys.shortcut(AppAction::throttleQuarter)) + utf8(" for a little throttle, ")
                 + keyCapText(keys.shortcut(AppAction::throttleFull)) + utf8(" for all of it") };
}

StartHint::StartHint() { setInterceptsMouseClicks(false, false); }

void StartHint::setLines(juce::StringArray lines) {
    if (lines == lines_) return;
    lines_ = std::move(lines);
    repaint();
}

void StartHint::paint(juce::Graphics& g) {
    const auto bounds = getLocalBounds().toFloat().reduced(0.5F);
    g.setColour(colours::panel.withAlpha(0.94F));
    g.fillRoundedRectangle(bounds, 6.0F);
    g.setColour(colours::label.withAlpha(0.5F));
    g.drawRoundedRectangle(bounds, 6.0F, 1.0F);
    auto area = getLocalBounds().reduced(16, 10);
    g.setColour(colours::text);
    g.setFont(uiFont(15.0F));
    g.drawText(utf8("Start the engine"), area.removeFromTop(24), juce::Justification::centredLeft, true);
    g.setFont(uiFont(14.0F));
    for (int index = 0; index < lines_.size(); ++index) {
        auto line = area.removeFromTop(24);
        g.setColour(colours::label);
        g.drawText(juce::String(index + 1), line.removeFromLeft(20), juce::Justification::centredLeft, false);
        g.setColour(colours::text);
        g.drawText(lines_[index], line, juce::Justification::centredLeft, true);
    }
}

bool StartHint::needed(const juce::File& marker) { return !marker.existsAsFile(); }

void StartHint::done(const juce::File& marker) {
    (void)marker.getParentDirectory().createDirectory();
    (void)marker.replaceWithText("An engine has been started: the first-start steps are not shown again.\n");
}

namespace {
/** `[words](target)` as its words; bold, italic and code without marks. */
[[nodiscard]] juce::String withoutMarks(juce::String line) {
    for (auto open = line.indexOfChar('['); open >= 0; open = line.indexOfChar(open + 1, '[')) {
        const auto middle = line.indexOf(open, "](");
        const auto close = middle > open ? line.indexOfChar(middle, ')') : -1;
        if (close < 0) continue;
        const auto target = line.substring(middle + 2, close);
        const auto words = line.substring(open + 1, middle);
        line = line.substring(0, open) + words
            + (target.startsWith("http") && target != words ? " (" + target + ")" : juce::String())
            + line.substring(close + 1);
    }
    line = line.replace("**", "").replace("`", "");
    // An italic mark touches a word; a lone star is a star.
    juce::String plain;
    for (int index = 0; index < line.length(); ++index) {
        const auto space = [&line](int at) {
            return at < 0 || at >= line.length() || juce::CharacterFunctions::isWhitespace(line[at]);
        };
        if (line[index] != '*' || (space(index - 1) && space(index + 1))) plain << juce::String::charToString(line[index]);
    }
    return plain;
}
} // namespace

std::vector<HelpText> readableMarkdown(const juce::String& markdown) {
    std::vector<HelpText> page;
    juce::StringArray lines;
    lines.addLines(markdown);
    juce::String body;
    const auto endBody = [&] {
        if (body.trim().isNotEmpty()) page.push_back({ HelpText::Style::body, body.trimCharactersAtStart("\n").trimEnd() + "\n\n" });
        body.clear();
    };
    auto code = false;
    for (const auto& line : lines) {
        const auto start = line.trimStart();
        if (start.startsWith("```")) {
            code = !code;
            continue;
        }
        if (code) {
            body << "    " << line << "\n";
            continue;
        }
        if (start.startsWith("![")) continue;
        if (line.startsWithChar('#')) {
            endBody();
            page.push_back({ line.startsWith("# ") ? HelpText::Style::title : HelpText::Style::heading,
                             withoutMarks(line.trimCharactersAtStart("#").trim()) + "\n" });
            continue;
        }
        // The file breaks its lines at 80 columns; a paragraph, a list item
        // or a table row is one line here.
        const auto starts = start.isEmpty() || start.startsWith("- ") || start.startsWith("* ")
            || start.startsWithChar('|')
            || (start.initialSectionContainingOnly("0123456789").isNotEmpty()
                && start.fromFirstOccurrenceOf(".", false, false).startsWithChar(' ')
                && start.upToFirstOccurrenceOf(".", false, false).containsOnly("0123456789"));
        if (start.isEmpty()) body << "\n\n";
        else if (starts && body.isNotEmpty() && !body.endsWithChar('\n')) body << "\n" << start;
        else body << (body.isEmpty() || body.endsWithChar('\n') ? "" : " ") << start;
    }
    endBody();
    // Marks may run over a line break: removed once the paragraphs are whole.
    for (auto& part : page)
        if (part.style == HelpText::Style::body) {
            auto text = withoutMarks(part.text);
            while (text.contains("\n\n\n")) text = text.replace("\n\n\n", "\n\n");
            part.text = text;
        }
    return page;
}

} // namespace ui

class HelpWindow::Content final : public juce::Component {
public:
    Content() {
        text.setMultiLine(true, true);
        text.setReadOnly(true);
        text.setCaretVisible(false);
        text.setScrollbarsShown(true);
        text.setPopupMenuEnabled(true);
        text.setColour(juce::TextEditor::backgroundColourId, ui::colours::panel);
        text.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        text.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        copy.setButtonText(ui::utf8("Copy the version"));
        copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard(copied); };
        addAndMakeVisible(text);
        addChildComponent(copy);
        setSize(720, 640);
    }
    void resized() override {
        auto area = getLocalBounds().reduced(12);
        if (copy.isVisible()) copy.setBounds(area.removeFromBottom(30).removeFromLeft(160));
        text.setBounds(area.withTrimmedBottom(copy.isVisible() ? 8 : 0));
    }
    void paint(juce::Graphics& g) override { g.fillAll(ui::colours::panel); }

    juce::TextEditor text;
    juce::TextButton copy;
    juce::String copied;
};

HelpWindow::HelpWindow()
    : juce::DocumentWindow("EngineLab", ui::colours::panel, juce::DocumentWindow::closeButton) {
    content_ = new Content();
    setContentOwned(content_, true);
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(420, 320, 2000, 2000);
    ui::centreWithinScreen(*this, getWidth(), getHeight());
}

void HelpWindow::closeButtonPressed() { setVisible(false); }

void HelpWindow::show(const juce::String& title, const std::vector<ui::HelpText>& page, const juce::String& copied) {
    fill(title, page, copied);
    setVisible(true);
    toFront(true);
}

void HelpWindow::fill(const juce::String& title, const std::vector<ui::HelpText>& page, const juce::String& copied) {
    setName(title);
    auto& editor = content_->text;
    editor.clear();
    for (const auto& part : page) {
        const auto size = part.style == ui::HelpText::Style::title ? 22.0F
            : part.style == ui::HelpText::Style::heading ? 18.0F : 15.0F;
        editor.setFont(ui::uiFont(size));
        editor.setColour(juce::TextEditor::textColourId, ui::colours::text);
        editor.insertTextAtCaret(part.text);
    }
    editor.moveCaretToTop(false);
    content_->copied = copied;
    content_->copy.setVisible(copied.isNotEmpty());
    content_->resized();
}

juce::String HelpWindow::text() const { return content_->text.getText(); }

} // namespace enginelab
