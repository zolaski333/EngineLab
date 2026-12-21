#include <enginelab/app/DataLogViewerWindow.hpp>

#include <enginelab/app/Theme.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <utility>

namespace enginelab::ui {
namespace {

constexpr int margin = 10;
constexpr int gap = 8;
constexpr int toolbarHeight = 30;
constexpr int listWidth = 190;
constexpr int axisHeight = 22;
constexpr int readoutHeight = 24;
constexpr int laneGap = 4;

/** Lanes take turns through these, so two neighbours never share one. */
const std::array<juce::Colour, 6> laneColours { colours::accent, colours::intake, colours::ok,
                                                 colours::pressureLow, colours::exhaust, colours::critical };

/** The path in the encoding each platform's `path` is native in (as MainComponent's pathOf). */
[[nodiscard]] std::filesystem::path pathOf(const juce::File& file) {
#if defined(_WIN32)
    return std::filesystem::path(file.getFullPathName().toWideCharPointer());
#else
    return std::filesystem::path(file.getFullPathName().toRawUTF8());
#endif
}

[[nodiscard]] juce::String text(const std::string& value) { return juce::String::fromUTF8(value.c_str()); }

[[nodiscard]] juce::String formatValue(double value) {
    if (!std::isfinite(value)) return "--";
    const auto magnitude = std::abs(value);
    const auto decimals = magnitude >= 1'000.0 ? 0 : magnitude >= 100.0 ? 1 : magnitude >= 1.0 ? 2 : 3;
    return fixed(value, decimals);
}

[[nodiscard]] juce::String formatSeconds(double seconds, double span) {
    const auto decimals = span >= 100.0 ? 0 : span >= 10.0 ? 1 : span >= 1.0 ? 2 : 3;
    return fixed(seconds, decimals) + " s";
}

/** A tick step of 1, 2 or 5 times a power of ten, about `pixels` apart. */
[[nodiscard]] double tickStep(double span, double width, double pixels) {
    if (!(span > 0.0) || !(width > 0.0)) return 1.0;
    const auto raw = span * pixels / width;
    const auto power = std::pow(10.0, std::floor(std::log10(raw)));
    for (const auto factor : { 1.0, 2.0, 5.0, 10.0 })
        if (raw <= factor * power) return factor * power;
    return 10.0 * power;
}

} // namespace

DataLogViewerLayout layoutDataLogViewer(juce::Rectangle<int> bounds, int channels, int selected) {
    DataLogViewerLayout layout;
    auto area = bounds.reduced(margin);
    layout.toolbar = area.removeFromTop(toolbarHeight);
    auto bar = layout.toolbar;
    layout.openButton = bar.removeFromLeft(96);
    bar.removeFromLeft(gap);
    layout.lastButton = bar.removeFromLeft(96);
    bar.removeFromLeft(gap);
    layout.fitButton = bar.removeFromLeft(64);
    bar.removeFromLeft(gap * 2);
    layout.fileLabel = bar;
    area.removeFromTop(gap);

    layout.channelList = area.removeFromLeft(std::min(listWidth, area.getWidth() / 3));
    area.removeFromLeft(gap);
    for (int channel = 0; channel < std::max(channels, 0); ++channel)
        layout.channelRows.emplace_back(0, channel * dataLogChannelRowHeight, layout.channelList.getWidth(),
                                        dataLogChannelRowHeight);

    layout.readout = area.removeFromBottom(readoutHeight);
    area.removeFromBottom(gap / 2);
    layout.plot = area;
    auto lanes = area;
    layout.timeAxis = lanes.removeFromBottom(axisHeight);
    const auto count = std::max(selected, 0);
    if (count > 0) {
        // Equal lanes; the pixels left over go one each to the first lanes,
        // so the lanes fill the plot to its last row.
        const auto usable = std::max(0, lanes.getHeight() - laneGap * (count - 1));
        const auto each = usable / count;
        auto extra = usable - each * count;
        auto y = lanes.getY();
        for (int lane = 0; lane < count; ++lane) {
            const auto height = each + (extra > 0 ? 1 : 0);
            if (extra > 0) --extra;
            layout.lanes.emplace_back(lanes.getX(), y, lanes.getWidth(), height);
            y += height + laneGap;
        }
    }
    return layout;
}

class DataLogViewer::Loader final : public juce::Thread {
public:
    Loader(DataLogViewer& owner, juce::File file) : juce::Thread("EngineLab datalog reader"), owner_(owner),
                                                    file_(std::move(file)) {}
    ~Loader() override {
        cancel_.store(true);
        stopThread(10'000);
    }

    void run() override {
        auto log = std::make_shared<DataLog>(readDataLogFile(pathOf(file_), &cancel_));
        if (cancel_.load() || threadShouldExit()) return;
        {
            const std::scoped_lock lock(owner_.pendingMutex_);
            owner_.pending_ = std::move(log);
            owner_.pendingFile_ = file_;
        }
        owner_.loading_.store(false);
        owner_.triggerAsyncUpdate();
    }

private:
    DataLogViewer& owner_;
    juce::File file_;
    std::atomic<bool> cancel_ { false };
};

DataLogViewer::DataLogViewer() {
    openButton_.setButtonText(utf8("Open\xE2\x80\xA6"));
    openButton_.setTooltip(utf8("Open a CSV written by the datalogger (key 9)"));
    openButton_.onClick = [this] { chooseFile(); };
    lastButton_.setButtonText("Last log");
    lastButton_.setTooltip("Open the last log the datalogger wrote");
    lastButton_.setEnabled(false);
    lastButton_.onClick = [this] { if (lastLog_.existsAsFile()) open(lastLog_); };
    fitButton_.setButtonText("Fit");
    fitButton_.setTooltip(utf8("Show the whole log (double click, or Home)"));
    fitButton_.onClick = [this] { if (log_) setWindow(dataLogFit(*log_)); };
    fileLabel_.setFont(uiFont(14.0F));
    fileLabel_.setColour(juce::Label::textColourId, colours::muted);
    fileLabel_.setText(utf8("No log open. Open\xE2\x80\xA6 reads a CSV from the datalogger (Test menu, key 9)."),
                       juce::dontSendNotification);
    for (auto* child : std::initializer_list<juce::Component*> { &openButton_, &lastButton_, &fitButton_, &fileLabel_ })
        addAndMakeVisible(child);
    channelViewport_.setViewedComponent(&channelHolder_, false);
    channelViewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(channelViewport_);
    setWantsKeyboardFocus(true);
    setSize(1'100, 640);
}

DataLogViewer::~DataLogViewer() {
    cancelPendingUpdate();
    loader_.reset();
}

void DataLogViewer::open(const juce::File& file) {
    loader_.reset(); // cancels a read still running
    cancelPendingUpdate();
    {
        const std::scoped_lock lock(pendingMutex_);
        pending_.reset();
    }
    loading_.store(true);
    fileLabel_.setText(utf8("Reading ") + file.getFullPathName() + utf8("\xE2\x80\xA6"), juce::dontSendNotification);
    loader_ = std::make_unique<Loader>(*this, file);
    (void)loader_->startThread(juce::Thread::Priority::low);
}

void DataLogViewer::handleAsyncUpdate() {
    std::shared_ptr<const DataLog> ready;
    juce::File readFile;
    {
        const std::scoped_lock lock(pendingMutex_);
        ready = std::move(pending_);
        readFile = pendingFile_;
    }
    if (ready) setLog(std::move(ready), readFile);
}

void DataLogViewer::setLog(std::shared_ptr<const DataLog> next, const juce::File& file) {
    log_ = std::move(next);
    file_ = file;
    selected_.assign(log_ ? log_->channels.size() : 0, false);
    // A first look: the logger's rpm, throttle and torque, or the first three.
    if (log_) {
        int shown = 0;
        for (std::size_t channel = 0; channel < log_->channels.size(); ++channel) {
            const auto& name = log_->channels[channel].name;
            if (name == "rpm" || name == "throttle_pct" || name == "torque_nm") {
                selected_[channel] = true;
                ++shown;
            }
        }
        for (std::size_t channel = 0; shown == 0 && channel < std::min<std::size_t>(3, selected_.size()); ++channel)
            selected_[channel] = true;
    }
    juce::String status;
    if (!log_) {
        status = "No log open.";
    } else if (!log_->ok()) {
        status = file.getFileName() + ": " + text(log_->error);
    } else {
        status = file.getFileName() + "  |  " + juce::String(static_cast<juce::int64>(log_->rows())) + " rows, "
            + fixed(log_->endSeconds() - log_->startSeconds(), 1) + " s, "
            + juce::String(static_cast<int>(log_->channels.size())) + " channels";
        if (log_->skippedRows > 0) {
            status += "  |  " + juce::String(static_cast<juce::int64>(log_->skippedRows))
                + (log_->skippedRows == 1 ? " row skipped" : " rows skipped");
            if (!log_->issues.empty())
                status += " (first: line " + juce::String(static_cast<juce::int64>(log_->issues.front().line))
                    + ", " + text(log_->issues.front().reason) + ")";
        }
    }
    fileLabel_.setText(status, juce::dontSendNotification);
    fileLabel_.setTooltip(file.getFullPathName());
    window_ = log_ ? dataLogFit(*log_) : DataLogWindow { 0.0, 1.0 };
    cursorSeconds_ = std::numeric_limits<double>::quiet_NaN();
    rebuildChannelButtons();
    resized();
    repaint();
}

void DataLogViewer::setLastLog(const juce::File& file) {
    lastLog_ = file;
    lastButton_.setEnabled(file.existsAsFile());
    lastButton_.setTooltip(file.existsAsFile() ? "Open " + file.getFullPathName()
                                               : juce::String("No log recorded in this session yet"));
}

void DataLogViewer::chooseFile() {
    auto folder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("EngineLab logs");
    if (!folder.isDirectory()) folder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    chooser_ = std::make_unique<juce::FileChooser>("Open a datalog", folder, "*.csv");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<DataLogViewer>(this)](const juce::FileChooser& chooser) {
                              if (safe == nullptr) return;
                              const auto file = chooser.getResult();
                              if (file.existsAsFile()) safe->open(file);
                          });
}

void DataLogViewer::rebuildChannelButtons() {
    channelButtons_.clear();
    if (!log_) return;
    for (std::size_t channel = 0; channel < log_->channels.size(); ++channel) {
        const auto& source = log_->channels[channel];
        auto label = text(source.name);
        if (!source.unit.empty()) label += " (" + text(source.unit) + ")";
        auto button = std::make_unique<juce::ToggleButton>(label);
        button->setToggleState(selected_[channel], juce::dontSendNotification);
        button->onClick = [this, channel] {
            setSelected(static_cast<int>(channel), channelButtons_[channel]->getToggleState());
        };
        channelHolder_.addAndMakeVisible(*button);
        channelButtons_.push_back(std::move(button));
    }
}

void DataLogViewer::setSelected(int channel, bool shown) {
    if (channel < 0 || static_cast<std::size_t>(channel) >= selected_.size()) return;
    selected_[static_cast<std::size_t>(channel)] = shown;
    auto& button = channelButtons_[static_cast<std::size_t>(channel)];
    if (button->getToggleState() != shown) button->setToggleState(shown, juce::dontSendNotification);
    resized();
    repaint();
}

void DataLogViewer::setWindow(DataLogWindow window) {
    window_ = log_ ? dataLogPan(*log_, window, 0.0) : window;
    repaint();
}

void DataLogViewer::setCursorSeconds(double seconds) {
    cursorSeconds_ = seconds;
    repaint();
}

int DataLogViewer::selectedCount() const {
    return static_cast<int>(std::count(selected_.begin(), selected_.end(), true));
}

void DataLogViewer::resized() {
    layout_ = layoutDataLogViewer(getLocalBounds(), static_cast<int>(channelButtons_.size()), selectedCount());
    openButton_.setBounds(layout_.openButton);
    lastButton_.setBounds(layout_.lastButton);
    fitButton_.setBounds(layout_.fitButton);
    fileLabel_.setBounds(layout_.fileLabel);
    channelViewport_.setBounds(layout_.channelList);
    const auto rowsHeight = static_cast<int>(channelButtons_.size()) * dataLogChannelRowHeight;
    channelHolder_.setSize(layout_.channelList.getWidth() - channelViewport_.getScrollBarThickness(),
                           std::max(rowsHeight, 1));
    for (std::size_t row = 0; row < channelButtons_.size(); ++row)
        channelButtons_[row]->setBounds(layout_.channelRows[row].withWidth(channelHolder_.getWidth()).reduced(4, 1));
}

double DataLogViewer::secondsAtX(float x) const {
    const auto plot = layout_.plot.toFloat();
    if (plot.getWidth() <= 0.0F) return window_.start;
    return window_.start + window_.span() * static_cast<double>((x - plot.getX()) / plot.getWidth());
}

float DataLogViewer::xAtSeconds(double seconds) const {
    const auto plot = layout_.plot.toFloat();
    if (!(window_.span() > 0.0)) return plot.getX();
    return plot.getX() + static_cast<float>((seconds - window_.start) / window_.span()) * plot.getWidth();
}

juce::String DataLogViewer::readoutText() const {
    if (!log_ || log_->rows() == 0) return {};
    if (!std::isfinite(cursorSeconds_)) return utf8("Move over the plot to read it; wheel zooms, drag pans, "
                                                    "double click fits.");
    const auto row = dataLogNearestRow(*log_, cursorSeconds_);
    auto line = "t " + fixed(log_->time[row], 3) + " s";
    for (std::size_t channel = 0; channel < log_->channels.size(); ++channel) {
        if (!selected_[channel]) continue;
        const auto& source = log_->channels[channel];
        line += "   " + text(source.name) + " " + formatValue(source.values[row]);
        if (!source.unit.empty()) line += " " + text(source.unit);
    }
    for (const auto& textChannel : log_->textChannels)
        line += "   " + text(textChannel.name) + " " + text(textChannel.table[textChannel.rows[row]]);
    return line;
}

void DataLogViewer::paint(juce::Graphics& g) {
    g.fillAll(colours::panel);
    fillCard(g, layout_.plot.toFloat(), cornerRadius, colours::well, colours::line);
    g.setFont(uiFont(14.0F));
    if (!log_ || !log_->ok() || log_->rows() == 0 || layout_.lanes.empty()) {
        g.setColour(colours::muted);
        const auto message = !log_ ? utf8("Open a datalog to plot it.")
            : !log_->ok()          ? juce::String("This file is not a log the viewer can read.")
            : log_->rows() == 0    ? juce::String("The log holds no rows.")
                                   : juce::String("Tick a channel on the left to plot it.");
        g.drawFittedText(message, layout_.plot.reduced(12), juce::Justification::centred, 2);
        return;
    }
    std::size_t lane = 0;
    for (std::size_t channel = 0; channel < selected_.size() && lane < layout_.lanes.size(); ++channel)
        if (selected_[channel]) paintLane(g, layout_.lanes[lane++], channel);
    paintTimeAxis(g);
    if (std::isfinite(cursorSeconds_)) {
        const auto x = xAtSeconds(log_->time[dataLogNearestRow(*log_, cursorSeconds_)]);
        if (x >= static_cast<float>(layout_.plot.getX()) && x <= static_cast<float>(layout_.plot.getRight())) {
            g.setColour(colours::text.withAlpha(0.7F));
            g.drawVerticalLine(juce::roundToInt(x), static_cast<float>(layout_.plot.getY()),
                               static_cast<float>(layout_.timeAxis.getY()));
        }
    }
    g.setColour(colours::text);
    g.setFont(monoFont(13.0F, false));
    g.drawFittedText(readoutText(), layout_.readout, juce::Justification::centredLeft, 1, 0.8F);
}

void DataLogViewer::paintLane(juce::Graphics& g, juce::Rectangle<int> lane, std::size_t channelIndex) const {
    const auto& channel = log_->channels[channelIndex];
    const auto colour = laneColours[channelIndex % laneColours.size()];
    g.setColour(colours::grid);
    g.drawRect(lane);
    const auto area = lane.reduced(2, 4);
    const auto columns = std::max(1, area.getWidth());
    const auto envelope = dataLogEnvelope(*log_, channelIndex, window_.start, window_.end, columns);
    // The vertical scale fits what is in the window.
    auto low = std::numeric_limits<double>::infinity();
    auto high = -std::numeric_limits<double>::infinity();
    for (const auto& column : envelope) {
        if (column.empty) continue;
        low = std::min(low, static_cast<double>(column.minimum));
        high = std::max(high, static_cast<double>(column.maximum));
    }
    const auto first = dataLogRowAtOrAfter(*log_, window_.start);
    const auto last = std::min(log_->rows(), dataLogRowAtOrAfter(*log_, window_.end) + 1);
    const auto sparse = last - first <= static_cast<std::size_t>(columns);
    // Sparse: the rows beside the window join the line to its edges.
    const auto from = sparse && first > 0 ? first - 1 : first;
    const auto to = sparse ? std::min(log_->rows(), last + 1) : last;
    if (sparse) {
        for (auto row = from; row < to; ++row) {
            const auto value = static_cast<double>(channel.values[row]);
            if (!std::isfinite(value)) continue;
            low = std::min(low, value);
            high = std::max(high, value);
        }
    }
    if (!(low <= high)) {
        g.setColour(colours::label);
        g.setFont(uiFont(13.0F));
        g.drawText(text(channel.name) + ": no value here", area, juce::Justification::centred);
        return;
    }
    if (high - low < 1.0e-9) {
        low -= 1.0;
        high += 1.0;
    }
    const auto pad = (high - low) * 0.06;
    low -= pad;
    high += pad;
    const auto top = static_cast<float>(area.getY());
    const auto height = static_cast<float>(area.getHeight());
    const auto y = [&](double value) { return top + static_cast<float>((high - value) / (high - low)) * height; };

    g.saveState();
    g.reduceClipRegion(lane);
    g.setColour(colour);
    if (sparse) {
        juce::Path path;
        bool started = false;
        for (auto row = from; row < to; ++row) {
            const auto value = static_cast<double>(channel.values[row]);
            if (!std::isfinite(value)) {
                started = false;
                continue;
            }
            const auto point = juce::Point<float>(xAtSeconds(log_->time[row]), y(value));
            if (!started) path.startNewSubPath(point);
            else path.lineTo(point);
            started = true;
        }
        g.strokePath(path, juce::PathStrokeType(1.4F));
    } else {
        // One bar a pixel column, stretched to meet its neighbour so the
        // trace stays joined.
        const DataLogColumn* previous = nullptr;
        for (int column = 0; column < columns; ++column) {
            const auto& cell = envelope[static_cast<std::size_t>(column)];
            if (cell.empty) continue;
            auto minimum = static_cast<double>(cell.minimum);
            auto maximum = static_cast<double>(cell.maximum);
            if (previous != nullptr) {
                minimum = std::min(minimum, static_cast<double>(previous->maximum));
                maximum = std::max(maximum, static_cast<double>(previous->minimum));
            }
            const auto yTop = y(maximum);
            const auto yBottom = std::max(y(minimum), yTop + 1.0F);
            g.drawVerticalLine(area.getX() + column, yTop, yBottom);
            previous = &cell;
        }
    }
    g.restoreState();

    // The name and the scale, over the trace's top left.
    auto label = text(channel.name);
    if (!channel.unit.empty()) label += " (" + text(channel.unit) + ")";
    label += "   " + formatValue(high - pad) + " / " + formatValue(low + pad);
    g.setFont(uiFont(13.0F, true));
    const auto labelArea = area.withHeight(16).withWidth(std::min(area.getWidth(), 360));
    g.setColour(colours::well.withAlpha(0.75F));
    g.fillRect(labelArea.withWidth(std::min(labelArea.getWidth(), juce::roundToInt(
        juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), label)) + 8)));
    g.setColour(colour);
    g.drawText(label, labelArea.translated(4, 0), juce::Justification::centredLeft, true);
}

void DataLogViewer::paintTimeAxis(juce::Graphics& g) const {
    const auto axis = layout_.timeAxis;
    g.setColour(colours::line);
    g.drawHorizontalLine(axis.getY(), static_cast<float>(axis.getX()), static_cast<float>(axis.getRight()));
    const auto step = tickStep(window_.span(), axis.getWidth(), 90.0);
    g.setFont(monoFont(12.0F, false));
    for (auto tick = std::ceil(window_.start / step) * step; tick <= window_.end; tick += step) {
        const auto x = xAtSeconds(tick);
        g.setColour(colours::grid);
        g.drawVerticalLine(juce::roundToInt(x), static_cast<float>(layout_.plot.getY()), static_cast<float>(axis.getY()));
        g.setColour(colours::label);
        g.drawText(formatSeconds(tick, window_.span()), juce::Rectangle<float>(x - 45.0F, static_cast<float>(axis.getY() + 3),
                                                                           90.0F, 16.0F),
                   juce::Justification::centred);
    }
}

void DataLogViewer::mouseDown(const juce::MouseEvent& event) {
    grabKeyboardFocus();
    dragStartSeconds_ = secondsAtX(event.position.x);
    dragStartWindow_ = window_;
}

void DataLogViewer::mouseDrag(const juce::MouseEvent& event) {
    if (!log_ || !layout_.plot.contains(event.getMouseDownPosition())) return;
    const auto plotWidth = static_cast<double>(std::max(1, layout_.plot.getWidth()));
    const auto delta = -static_cast<double>(event.getDistanceFromDragStartX()) / plotWidth * dragStartWindow_.span();
    window_ = dataLogPan(*log_, dragStartWindow_, delta);
    cursorSeconds_ = secondsAtX(event.position.x);
    repaint();
}

void DataLogViewer::mouseMove(const juce::MouseEvent& event) {
    if (!log_ || !layout_.plot.contains(event.getPosition())) return;
    setCursorSeconds(secondsAtX(event.position.x));
}

void DataLogViewer::mouseDoubleClick(const juce::MouseEvent& event) {
    if (log_ && layout_.plot.contains(event.getPosition())) setWindow(dataLogFit(*log_));
}

void DataLogViewer::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) {
    if (!log_ || !layout_.plot.contains(event.getPosition())) return;
    const auto amount = std::abs(wheel.deltaY) >= std::abs(wheel.deltaX) ? wheel.deltaY : -wheel.deltaX;
    if (amount == 0.0F) return;
    const auto factor = std::pow(0.5, static_cast<double>(amount) * 2.0);
    window_ = dataLogZoom(*log_, window_, secondsAtX(event.position.x), factor);
    cursorSeconds_ = secondsAtX(event.position.x);
    repaint();
}

bool DataLogViewer::keyPressed(const juce::KeyPress& key) {
    if (!log_) return false;
    const auto centre = 0.5 * (window_.start + window_.end);
    if (key == juce::KeyPress::homeKey) setWindow(dataLogFit(*log_));
    else if (key.getTextCharacter() == '+' || key.getTextCharacter() == '=')
        setWindow(dataLogZoom(*log_, window_, centre, 0.5));
    else if (key.getTextCharacter() == '-') setWindow(dataLogZoom(*log_, window_, centre, 2.0));
    else if (key == juce::KeyPress::leftKey) setWindow(dataLogPan(*log_, window_, -0.2 * window_.span()));
    else if (key == juce::KeyPress::rightKey) setWindow(dataLogPan(*log_, window_, 0.2 * window_.span()));
    else return false;
    return true;
}

DataLogViewerWindow::DataLogViewerWindow()
    : juce::DocumentWindow(utf8("Datalog viewer"), colours::panel, juce::DocumentWindow::closeButton) {
    viewer_ = new DataLogViewer();
    setContentOwned(viewer_, true);
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(dataLogViewerMinimumWidth, dataLogViewerMinimumHeight, 4'000, 3'000);
    centreWithinScreen(*this, getWidth(), getHeight());
}

DataLogViewerWindow::~DataLogViewerWindow() = default;

void DataLogViewerWindow::closeButtonPressed() { setVisible(false); }

} // namespace enginelab::ui
