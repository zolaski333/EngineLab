#pragma once

#include <enginelab/runtime/DataLogReader.hpp>

#include <juce_gui_extra/juce_gui_extra.h>

#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace enginelab::ui {

/** Where every part of the datalog viewer goes, for a content of `bounds`
    with `channels` numeric channels of which `selected` are plotted. Pure
    geometry, so EngineLab.AppLayout checks it at any size. */
struct DataLogViewerLayout final {
    juce::Rectangle<int> toolbar;
    juce::Rectangle<int> openButton;
    juce::Rectangle<int> lastButton;
    juce::Rectangle<int> fitButton;
    juce::Rectangle<int> fileLabel;
    /** The channel list's frame; its rows are in `channelRows`, in the
        list's own scrolled coordinates (x 0 at the list's left). */
    juce::Rectangle<int> channelList;
    std::vector<juce::Rectangle<int>> channelRows;
    /** The lanes and the time axis under them. */
    juce::Rectangle<int> plot;
    /** One lane a plotted channel, top to bottom. */
    std::vector<juce::Rectangle<int>> lanes;
    juce::Rectangle<int> timeAxis;
    /** The cursor's time and the text channels (the logger's limits). */
    juce::Rectangle<int> readout;
};

inline constexpr int dataLogViewerMinimumWidth = 760;
inline constexpr int dataLogViewerMinimumHeight = 460;
inline constexpr int dataLogChannelRowHeight = 24;

[[nodiscard]] DataLogViewerLayout layoutDataLogViewer(juce::Rectangle<int> bounds, int channels, int selected);

/**
 * The datalog viewer (Test > Open a datalog): a CSV written by the
 * datalogger (key 9), its channels picked in a list and plotted against
 * time, one lane each. The wheel zooms about the mouse, a drag pans, a
 * double click (or Fit) shows the whole log, and the cursor's line reads
 * every plotted channel and the active limits at its time.
 *
 * Read-only and away from the engine: the file is read on a thread of its
 * own (DataLogReader), and nothing here reaches the runtime, the physics or
 * the sound. A paint reads the min/max pyramid, a few buckets a pixel
 * column, whatever the log's length.
 */
class DataLogViewer final : public juce::Component, private juce::AsyncUpdater {
public:
    DataLogViewer();
    ~DataLogViewer() override;

    /** Starts reading `file` on the loader thread and returns at once; the
        log shows when the read is done. A read already running is cancelled. */
    void open(const juce::File& file);
    /** Shows `log` now (tests, and the loader's hand-over). */
    void setLog(std::shared_ptr<const DataLog> next, const juce::File& file);
    /** The file the "Last log" button opens (the logger's last), or none. */
    void setLastLog(const juce::File& file);

    [[nodiscard]] bool loading() const noexcept { return loading_.load(); }
    /** Applies a finished read now rather than at the next message (tests). */
    void collectLoaded() { handleUpdateNowIfNeeded(); }

    [[nodiscard]] const DataLog* log() const noexcept { return log_.get(); }
    [[nodiscard]] const std::vector<bool>& selection() const noexcept { return selected_; }
    void setSelected(int channel, bool shown);
    [[nodiscard]] DataLogWindow window() const noexcept { return window_; }
    void setWindow(DataLogWindow window);
    /** The cursor's time, or NaN when there is none. */
    [[nodiscard]] double cursorSeconds() const noexcept { return cursorSeconds_; }
    void setCursorSeconds(double seconds);
    /** The cursor's readout, one line: its time, every plotted channel's
        value and the text channels' values at the nearest row. */
    [[nodiscard]] juce::String readoutText() const;
    [[nodiscard]] juce::String statusText() const { return fileLabel_.getText(); }
    [[nodiscard]] juce::Rectangle<int> plotArea() const noexcept { return layout_.plot; }
    [[nodiscard]] const DataLogViewerLayout& layout() const noexcept { return layout_; }
    [[nodiscard]] juce::Button& channelButton(int channel) { return *channelButtons_[static_cast<std::size_t>(channel)]; }

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    class Loader;

    void handleAsyncUpdate() override;
    void chooseFile();
    void rebuildChannelButtons();
    void paintLane(juce::Graphics&, juce::Rectangle<int> lane, std::size_t channel) const;
    void paintTimeAxis(juce::Graphics&) const;
    [[nodiscard]] double secondsAtX(float x) const;
    [[nodiscard]] float xAtSeconds(double seconds) const;
    [[nodiscard]] int selectedCount() const;

    std::shared_ptr<const DataLog> log_;
    juce::File file_;
    juce::File lastLog_;
    DataLogWindow window_ {};
    std::vector<bool> selected_;
    double cursorSeconds_ { std::numeric_limits<double>::quiet_NaN() };
    double dragStartSeconds_ {};
    DataLogWindow dragStartWindow_ {};
    DataLogViewerLayout layout_;

    juce::TextButton openButton_;
    juce::TextButton lastButton_;
    juce::TextButton fitButton_;
    juce::Label fileLabel_;
    juce::Component channelHolder_;
    juce::Viewport channelViewport_;
    std::vector<std::unique_ptr<juce::ToggleButton>> channelButtons_;
    std::unique_ptr<juce::FileChooser> chooser_;

    std::unique_ptr<Loader> loader_;
    std::atomic<bool> loading_ { false };
    std::mutex pendingMutex_;
    std::shared_ptr<const DataLog> pending_;
    juce::File pendingFile_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DataLogViewer)
};

class DataLogViewerWindow final : public juce::DocumentWindow {
public:
    DataLogViewerWindow();
    ~DataLogViewerWindow() override;

    void closeButtonPressed() override;
    [[nodiscard]] DataLogViewer& viewer() noexcept { return *viewer_; }

private:
    DataLogViewer* viewer_ {};
    juce::TooltipWindow tooltips_ { this, 650 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DataLogViewerWindow)
};

} // namespace enginelab::ui
