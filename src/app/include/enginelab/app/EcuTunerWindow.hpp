#pragma once

#include <enginelab/calibration/CalibrationFileHotReloader.hpp>
#include <enginelab/calibration/CalibrationEditing.hpp>
#include <enginelab/calibration/EcuCalibration.hpp>
#include <enginelab/app/Widgets.hpp>

#include <juce_gui_extra/juce_gui_extra.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace enginelab {

class EcuTunerComponent;

/** How the selected map is shown: its cells, its curves (one line a load
 *  row against engine speed), its surface (a 3-D grid, dragged to turn), or
 *  its cells with the surface beside them (a curve's plot under its cells). */
enum class EcuMapViewMode { table, curves, surface, tableAndSurface };

/** The selected map drawn beside its cells or in their place. It draws what
 *  the tuner holds: the values as shown, the selection, the comparison's
 *  reference and the operating point. A click on it selects the nearest
 *  cell; the edits stay in the table and the tool row. */
class EcuMapView final : public juce::Component {
public:
    explicit EcuMapView(EcuTunerComponent& owner);
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    /** The cell whose value is drawn nearest to `position`, none within
     *  40 px. */
    [[nodiscard]] std::optional<std::size_t> cellNear(juce::Point<float> position) const;
    /** Where cell `index`'s value is drawn, in this view's coordinates. */
    [[nodiscard]] std::optional<juce::Point<float>> pointOf(std::size_t index) const;
    /** Where the operating point is drawn (nothing off a speed/load map). */
    [[nodiscard]] std::optional<juce::Point<float>> operatingPoint() const;
    /** The surface's turn (radians about the vertical) and tilt. */
    void setOrientation(double yaw, double pitch);

    /** What the view draws: the map read from the tuner. */
    struct Data final {
        std::size_t columns { 0 };
        std::size_t rows { 0 };
        /** X breakpoints; Y breakpoints (one zero for a curve). */
        std::vector<double> xs;
        std::vector<double> ys;
        /** Values as shown, and the comparison's (NaN where none). */
        std::vector<double> values;
        std::vector<double> reference;
        double minimum { 0.0 };
        double maximum { 1.0 };
        /** The whole map's range, folded rows included: the cells' colours. */
        double colourMinimum { 0.0 };
        double colourMaximum { 1.0 };
        int precision { 2 };
        bool curve { false };
        /** The operating point in cells, and the map's value there. */
        std::optional<calibration::GridPoint> operating;
        double operatingValue { 0.0 };
    };

private:
    [[nodiscard]] bool collect(Data& data) const;
    [[nodiscard]] bool asSurface(const Data& data) const;
    [[nodiscard]] juce::Point<float> pointOf(const Data& data, std::size_t index) const;
    [[nodiscard]] juce::Rectangle<float> plotArea(bool surface) const;
    [[nodiscard]] juce::Point<float> curvePoint(const Data& data, double x, double value) const;
    /** A grid position (cells) and a value projected on the surface. */
    [[nodiscard]] juce::Point<float> surfacePoint(const Data& data, double column, double row, double value) const;
    [[nodiscard]] float surfaceDepth(const Data& data, double column, double row) const;
    void paintCurves(juce::Graphics&, const Data& data) const;
    void paintSurface(juce::Graphics&, const Data& data) const;

    /** What the drawing shows but for the operating point, which moves
     *  thirty times a second: the drawing is kept while this holds. */
    struct Still final {
        std::vector<double> xs;
        std::vector<double> ys;
        std::vector<double> values;
        std::vector<double> reference;
        std::vector<std::size_t> selection;
        double colourMinimum { 0.0 };
        double colourMaximum { 0.0 };
        double yaw { 0.0 };
        double pitch { 0.0 };
        double scale { 0.0 };
        juce::Rectangle<int> bounds;
        bool surface { false };
        [[nodiscard]] bool sameAs(const Still& other) const;
    };

    EcuTunerComponent& owner_;
    Still still_;
    juce::Image drawing_;
    double yaw_ { 0.65 };
    double pitch_ { 0.62 };
    double dragYaw_ { 0.0 };
    double dragPitch_ { 0.0 };
};

/** ECU-style map editor backed by transactional realtime calibration snapshots. */
class EcuTunerComponent final : public juce::Component, private juce::Timer {
public:
    explicit EcuTunerComponent(std::shared_ptr<calibration::CalibrationStore> store);
    ~EcuTunerComponent() override;

    void paint(juce::Graphics&) override;
    void paintOverChildren(juce::Graphics&) override;
    /** A click selects a cell (Shift: the block to it, Ctrl: one cell more or
     *  less); dragged on to other cells, it selects the block spanned. */
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void resized() override;
    void focusOfChildComponentChanged(FocusChangeType cause) override;
    /** Docked in the main window, under the engine view or in its place:
     *  where it is short, its narrow form (one header row, the file, axis
     *  and trace commands in a menu, 20 px rows), and the keyboard shared
     *  with the engine. A cell clicked, the map holds the keys mapKey()
     *  lists, wherever the click after it (a throttle button, the gears);
     *  every other key drives the engine, from a cell too. Escape, or a
     *  click in the engine view, gives them all back to the engine. */
    void setDocked(bool docked);
    [[nodiscard]] bool docked() const noexcept { return docked_; }
    /** Whether the narrow form is drawn at this size. */
    [[nodiscard]] bool compact() const noexcept;
    /** The keys of a map being edited: digits, point, comma and minus, the
     *  arrows, Tab, Enter, Escape, Page Up and Down, Home, End, Delete,
     *  Backspace, and Ctrl with C, V, A, Z or Y. */
    [[nodiscard]] static bool mapKey(const juce::KeyPress& key);
    [[nodiscard]] bool holdsKeys() const noexcept { return docked_ && holdsKeys_; }
    /** Gives the keyboard back to the engine; a number typed is taken. */
    void releaseKeys();
    /** A key pressed elsewhere in the main window: used (and true) when the
     *  map holds the keys and it is one of its own. A digit is typed into
     *  the selection. */
    bool takeKey(const juce::KeyPress& key);
    /** Docked: a key typed here that is the engine's, and the state of the
     *  keys held; the main window's keyPressed and keyStateChanged. */
    std::function<bool(const juce::KeyPress&)> onEngineKey;
    std::function<bool(bool isKeyDown)> onEngineKeyState;
    /** The keys were given back while the keyboard was here. */
    std::function<void()> onKeysReleased;
    /** The Detach (docked) or Dock (its own window) button. */
    std::function<void()> onPlacement;
    void setOperatingPoint(double rpm, double normalizedLoad);
    /** The highest load the engine reads its maps at, for the draft given
     *  (calibration::highestMapLoad). The rows past the first breakpoint
     *  over it are folded; without this every row shows. A higher load
     *  reached by the engine unfolds its rows. */
    void setLoadCeiling(std::function<double(const calibration::CalibrationDraft&)> ceiling);
    /** Shows the folded rows, or folds them again. */
    void setAllRowsShown(bool shown);
    [[nodiscard]] bool allRowsShown() const noexcept { return allRowsShown_; }
    /** The load rows shown now, and those the engine does not reach. */
    [[nodiscard]] std::size_t shownRows() const noexcept { return shownRows_; }
    [[nodiscard]] std::size_t unreachedRows() const noexcept { return yCount_ - reachedRows_; }
    /** One line on the map of `id`: its value here, what the ECU applies and
     *  why (explainAppliedValue). Asked five times a second at most. */
    std::function<std::string(const std::string& id)> explainApplied;
    [[nodiscard]] juce::String appliedText() const { return nowLabel_.getText(); }
    /** What the dyno has to say of the edits, right of that line: the torque
     *  held and what the last one did to it. Empty off the dyno. */
    struct DynoLine final {
        juce::String text;
        juce::Colour colour;
    };
    std::function<DynoLine()> describeDyno;
    [[nodiscard]] const juce::Label& dynoLabel() const noexcept { return dynoLabel_; }
    void setSessionLocked(bool locked);
    /** The fuel in the tank. A spark engine's target AFR map is stored in
     *  petrol AFR (lambda x 14.7); it is shown and typed in this fuel's own
     *  AFR, so a methanol map reads 5.8 where petrol reads 13.2. */
    void setFuel(const std::string& name, double stoichiometricAirFuelRatio, bool diesel);
    /** What a stored value of `id` reads on screen (1 but for a spark
     *  engine's target AFR). */
    [[nodiscard]] double displayScaleOf(const std::string& id) const noexcept;
    /** Whether the engine could take VTEC cams (not a two-stroke). The
     *  VTEC button shows the ECU's switch when the tables carry VTEC
     *  settings, otherwise offers to fit the cams (onFitVtecCams). */
    void setVtecFittable(bool fittable);
    /** Asks the owner to fit VTEC cams to the running engine. */
    std::function<void()> onFitVtecCams;
    /** The VTEC button's text now (for tests). */
    [[nodiscard]] juce::String vtecButtonText() const { return vtecButton_.getButtonText(); }
    [[nodiscard]] bool vtecButtonVisible() const { return vtecOffered_; }
    /** Presses the VTEC button, as a click does. */
    void pressVtecButton();
    /** Anti-lag's switch: shown when the tables carry it (a turbocharged
     *  petrol engine); its speed, air, spark, mixture and cut are tables of
     *  their own. Its text now, whether it shows, and a press (for tests). */
    [[nodiscard]] juce::String antiLagButtonText() const { return antiLagButton_.getButtonText(); }
    [[nodiscard]] bool antiLagButtonVisible() const { return antiLagOffered_; }
    void pressAntiLagButton();
    /** Completes tables loaded from a file (LOAD and its hot reload) with
        the settings the file predates. */
    void setTableCompletion(calibration::DraftCompletion complete);

    /** One page, on a tab of its own: a table or curve, or single-value
     *  settings of one theme shown together, one row each (anti-lag, VTEC,
     *  pops; the idle, the limits and the knock control on one page). */
    struct Page final {
        /** The entry's id, or "<prefix>.*" for a group. */
        std::string id;
        std::string title;
        /** Its tab's name. */
        std::string tab;
        /** The entries on the page: one, or the group's settings in order. */
        std::vector<std::string> members;
        [[nodiscard]] bool group() const noexcept { return id.ends_with(".*"); }
    };
    /** The pages in the tabs' order: spark, mixture, boost, limits, then the
     *  equipment's, then what this tuner does not know. */
    [[nodiscard]] static std::vector<Page> pagesOf(const calibration::CalibrationSnapshot& snapshot);

    /** The keyboard on the cells, as a spreadsheet's: the arrows move the
     *  selected cell (Shift extends the block), Tab and Shift+Tab move along
     *  a row, Ctrl+C and Ctrl+V copy and paste, Ctrl+A selects every cell,
     *  Ctrl+Z and Ctrl+Y (or Ctrl+Shift+Z) undo and redo, Page Up and Page
     *  Down step the selection, Escape restores the cell being typed. Enter
     *  takes the typed value. Returns whether the key was used. */
    bool handleKey(const juce::KeyPress& key);
    /** A key pressed in cell `index`'s field: handleKey, after noting that a
     *  number is being typed for the whole selection. Taken (Enter, or
     *  leaving the cell), the number goes into every cell that was selected
     *  when it was typed, as one edit. A page of single values, whose rows
     *  are different settings, takes it in its own row alone. */
    bool cellKeyPressed(const juce::KeyPress& key, std::size_t index);
    bool keyPressed(const juce::KeyPress& key) override;
    /** The selection as a spreadsheet's clipboard holds it (tabs and
     *  newlines, the values as shown), also put on the system clipboard. */
    juce::String copySelection();
    /** Pastes a spreadsheet's clipboard text (tabs, semicolons or commas)
     *  with its top-left cell on the selection's; one value fills the whole
     *  selection. Published live as one edit (one undo step). */
    bool pasteText(const juce::String& text);
    /** Where Ctrl+C writes and Ctrl+V reads: the system clipboard (a test
     *  gives its own string). */
    std::function<void(const juce::String&)> writeClipboard;
    std::function<juce::String()> readClipboard;
    /** The number the Set, Add and % tools apply (tests type in it). */
    [[nodiscard]] juce::TextEditor& amountField() noexcept { return amountField_; }
    /** Shows a warning (a dialog in the app; a test keeps the text). */
    std::function<void(const juce::String& title, const juce::String& message)> showWarning;
    /** The page's table or curve as CSV (entryToCsv, the values as shown);
     *  empty on a page of single values. */
    [[nodiscard]] juce::String exportCsv() const;
    /** Reads CSV into the page's table or curve, breakpoints and values,
     *  published live as one edit; a refusal is shown and changes nothing. */
    bool importCsv(const juce::String& csv);
    /** Moves breakpoint `index` of the page's X (or Y) axis to the number
     *  typed, as a double-click on the axis does: the cells re-interpolated
     *  (the default) or kept (axisEditKeepsValues). One live edit. */
    bool commitBreakpoint(bool yAxis, std::size_t index, const juce::String& text);
    void setAxisEditKeepsValues(bool keep);
    [[nodiscard]] bool axisEditKeepsValues() const noexcept { return axisEditKeepsValues_; }
    /** The operating point's trace on the map: shown or not, how many
     *  points it holds (the last 90 moves), and where the latest is drawn
     *  (nothing on a page whose axes are not speed and load). */
    void setTraceShown(bool shown);
    [[nodiscard]] bool traceShown() const noexcept { return traceShown_; }
    [[nodiscard]] std::size_t traceLength() const noexcept { return trace_.size(); }
    [[nodiscard]] std::optional<juce::Point<float>> tracePosition() const;
    /** The grid's area on screen (empty on a page of single values). */
    [[nodiscard]] juce::Rectangle<int> gridArea() const noexcept { return gridArea_; }
    /** The comparison: with the original (the tables as the tuner first
     *  opened them this session, or as last loaded from a file), with
     *  another calibration file (its JSON text), or none. While on, each
     *  cell is tinted by its difference (warm above, cool below) and shows
     *  it; the description line sums it up. A reference on other axes is
     *  read at the map's breakpoints (calibration::differenceFrom). */
    void compareWithOriginal();
    bool compareWithJson(const std::string& json, const juce::String& name);
    void stopComparing();
    [[nodiscard]] bool comparing() const noexcept { return reference_.has_value(); }
    /** Cell `index`'s difference from the reference, as shown; nothing when
     *  not comparing or the reference lacks the map. */
    [[nodiscard]] std::optional<double> cellDifference(std::size_t index) const;
    [[nodiscard]] juce::String comparisonSummary() const { return comparisonSummary_; }
    /** The map's cells, its curves or its surface (a page of single values
     *  is always its rows). */
    void setView(EcuMapViewMode mode);
    [[nodiscard]] EcuMapViewMode view() const noexcept { return view_; }
    /** The curves or surface view's component (hidden in the table view, and
     *  where the cells and the surface do not fit side by side). */
    [[nodiscard]] EcuMapView& mapView() noexcept { return mapView_; }
    /** The selected cells (row-major), and a click on one (for tests). */
    [[nodiscard]] const std::vector<std::size_t>& selectedCells() const noexcept { return selection_; }
    void selectCell(std::size_t index);
    /** The page shown now: its id, and the text of cell `index` (tests). */
    [[nodiscard]] juce::String shownPageId() const { return selectedCalibrationId(); }
    [[nodiscard]] juce::String cellText(std::size_t index) const;
    /** Shows the page of entry or page `id`. */
    void showPage(const std::string& id);
    [[nodiscard]] ui::SegmentedControl& tabs() noexcept { return tabs_; }

private:
    /** Hands the cells' keys to the tuner before a cell's own editor. */
    struct CellKeys final : juce::KeyListener {
        explicit CellKeys(EcuTunerComponent& owner) : owner_(owner) {}
        bool keyPressed(const juce::KeyPress& key, juce::Component* cell) override;
        bool keyStateChanged(bool isKeyDown, juce::Component* cell) override;
        EcuTunerComponent& owner_;
    };
    /** Docked, the amount field's: letters drive the engine from it too. */
    struct AmountKeys final : juce::KeyListener {
        explicit AmountKeys(EcuTunerComponent& owner) : owner_(owner) {}
        bool keyPressed(const juce::KeyPress& key, juce::Component* field) override;
        bool keyStateChanged(bool isKeyDown, juce::Component* field) override;
        EcuTunerComponent& owner_;
    };
    /** Docked: hands a typed character that is not the map's to the engine,
     *  and keeps one that is no part of a number out of the field. Nothing
     *  of the tuner may be touched after it returns true: the key may have
     *  replaced the engine, and the tuner with it. */
    [[nodiscard]] bool routeTyped(const juce::KeyPress& key);
    [[nodiscard]] bool engineKeyState(bool isKeyDown) const;
    /** Escape, docked: the cell being typed restored, then the keys back. */
    void escapeDocked();
    /** The positions that differ between the window's form and the narrow
     *  one: where the grid, the drawn views and a page of single values
     *  start, what the tool row takes at the bottom, the margins. */
    struct Metrics final {
        int margin;
        int columnLabelsY;
        int columnLabelsHeight;
        int rowLabelsWidth;
        int gridLeft;
        int gridTop;
        int viewTop;
        int groupTop;
        int bottom;
        int minimumCellWidth;
        int maximumCellWidth;
        int minimumRowHeight;
    };
    [[nodiscard]] Metrics metrics() const noexcept;
    void layOutHeader();
    void layOutCompactHeader();
    void layOutTools();
    void layOutCompactTools();
    /** The narrow form's menu: files, CSV, axes, trace. */
    void showMoreMenu();
    void addCsvItems(juce::PopupMenu& menu) const;
    /** The tabs of the pages that fit `width`, the others in a menu. */
    void layOutTabs(juce::Rectangle<int> area);
    void chooseTab(int index);
    void choosePage(std::size_t index);
    void showOtherPagesMenu();
    /** The VTEC and anti-lag switches at the row's right end where
     *  `needed` px stay for the rest; in the menu otherwise. */
    void layOutSwitches(juce::Rectangle<int>& row, int needed);
    /** Whether the page is a map, and whether its cells are on screen. */
    [[nodiscard]] bool mapPage() const noexcept { return cellIds_.empty() && !xLabels_.empty(); }
    [[nodiscard]] bool cellsShown() const noexcept {
        return !mapPage() || view_ == EcuMapViewMode::table || view_ == EcuMapViewMode::tableAndSurface;
    }
    /** The cells of the rows shown: every index below it. */
    [[nodiscard]] std::size_t shownCells() const noexcept;
    /** Counts the rows the engine reaches; whether the shown ones changed. */
    bool updateShownRows();
    void updateAppliedText(bool now);
    void updateDynoText();
    /** The dyno's line, when it has one, takes the right of the applied value's. */
    void placeAppliedLine();
    /** The part of the table the trace is drawn on. */
    [[nodiscard]] juce::Rectangle<int> traceArea() const;
    /** Where the engine's speed and load are written. */
    [[nodiscard]] juce::Rectangle<int> operatingTextArea() const;
    /** What a click on cell `index` does, on the table or on the relief. */
    void clickCell(std::size_t index, juce::ModifierKeys mods);
    /** The amount field's number (a decimal comma reads as a point) applied
     *  to the selection: set to it, add it, or scale by it in percent. */
    void applyAmount(calibration::CellOperation operation);
    /** Commits every cell whose text was typed but not yet taken. */
    void commitPending();
    /** Shows the selected entry's values again after an edit, in the same
     *  editors when its shape is unchanged (the typed cell keeps its focus),
     *  otherwise rebuilt. */
    void refreshValues();
    /** Selects one cell (or extends the block to it) and focuses it. */
    void moveSelectionTo(std::size_t index, bool extend);
    void focusCell(std::size_t index);
    /** The selection's bounding rectangle's top-left cell. */
    [[nodiscard]] std::size_t selectionTopLeft() const;
    void timerCallback() override;
    void reloadFromSnapshot(bool preserveSelection = true);
    void rebuildCells();
    void rebuildGroupPage(const Page& page);
    void updateActiveCellHighlight();
    /** A cell's mouse, keys, Enter and loss of focus. */
    void wireCell(juce::TextEditor& editor, std::size_t index);
    /** Takes the cell's typed text; whether it was published. */
    bool commitCell(std::size_t valueIndex);
    /** The cell drawn at `position`, clamped to a map's grid. */
    [[nodiscard]] std::optional<std::size_t> cellAt(juce::Point<int> position) const;
    void applyTool(calibration::CellOperation operation, double amount);
    void stepHistory(bool undo);
    /** Publishes `edited` live; on success `previous` goes on the undo stack. */
    bool publishEdit(calibration::CalibrationEntry edited, const calibration::CalibrationEntry& previous);
    void updateToolState();
    void updateVtecButton();
    void updateAntiLagButton();
    void chooseCalibrationToLoad();
    void chooseCalibrationToSave();
    /** The cells' differences from the reference, and their tint. */
    void updateDifferences();
    void showCompareMenu();
    void showViewMenu();
    void updateViewVisibility();
    void chooseReferenceFile();
    [[nodiscard]] std::optional<juce::Point<float>> traceAt(double rpm, double load) const;
    void chooseCsvToImport();
    void chooseCsvToExport();
    void showIssues(const calibration::PublishResult&, const juce::String& title);
    [[nodiscard]] juce::String selectedCalibrationId() const;
    [[nodiscard]] const Page* selectedPage() const;
    /** The entry a cell edits: the page's table, or a group's row. */
    [[nodiscard]] std::string entryIdOfCell(std::size_t valueIndex) const;
    /** The entry the tools act on: the selected one, or the selected row's. */
    [[nodiscard]] std::string toolEntryId() const;
    void selectPageOf(const std::string& entryId);

    std::shared_ptr<calibration::CalibrationStore> store_;
    calibration::CalibrationDraft draft_;
    std::unique_ptr<calibration::CalibrationFileHotReloader> hotReloader_;
    calibration::DraftCompletion completeTables_;
    std::uint64_t baseRevision_ {};
    double operatingRpm_ {};
    double operatingLoad_ {};
    bool rebuilding_ { false };
    bool sessionLocked_ { false };
    std::string fuelName_;
    double afrDisplayScale_ { 1.0 };
    /** A spark engine whose fuel is known: its AFR map reads in that fuel. */
    bool fuelAfr_ { false };

    ui::SegmentedControl tabs_ { juce::StringArray {}, ui::SegmentedControl::Style::tabs };
    std::vector<Page> pages_;
    std::size_t pageIndex_ { 0 };
    /** The pages with a tab: the first ones; the others in the last tab's
     *  menu. */
    std::size_t tabbedPages_ { 0 };
    /** The load rows on screen, and those the engine reaches. */
    std::function<double(const calibration::CalibrationDraft&)> loadCeiling_;
    double highestLoadSeen_ { 0.0 };
    std::size_t shownRows_ { 1 };
    std::size_t reachedRows_ { 1 };
    bool allRowsShown_ { false };
    juce::TextButton rowsButton_;
    juce::Label nowLabel_;
    juce::Label dynoLabel_;
    juce::Rectangle<int> appliedRow_;
    std::uint32_t appliedAtMs_ { 0 };
    /** On a group page, the entry of each row (empty on a table's page). */
    std::vector<std::string> cellIds_;
    std::vector<std::unique_ptr<juce::Label>> rowLabels_;
    juce::TextButton stepDownButton_ { "-" };
    juce::TextButton stepUpButton_ { "+" };
    juce::TextButton percentDownButton_ { "-5 %" };
    juce::TextButton percentUpButton_ { "+5 %" };
    /** "Set to" on the selection: a number, then Set (or Enter), Add or %. */
    juce::Component amountBox_;
    juce::TextEditor amountField_;
    juce::TextButton setButton_ { "Set" };
    juce::TextButton addButton_ { "Add" };
    juce::TextButton scaleButton_ { "%" };
    juce::TextButton smoothButton_ { "Smooth" };
    juce::TextButton interpolateButton_ { "Interpolate" };
    juce::TextButton undoButton_ { "Undo" };
    juce::TextButton redoButton_ { "Redo" };
    juce::Label selectionLabel_;
    std::vector<std::size_t> selection_;
    std::size_t selectionAnchor_ {};
    /** The block's moving corner (the cell the arrows move from). */
    std::size_t selectionCursor_ {};
    CellKeys cellKeys_ { *this };
    AmountKeys amountKeys_ { *this };
    bool docked_ { false };
    bool holdsKeys_ { false };
    /** The number being typed in `cell` for every one of `cells` (the block
     *  selected as it was typed: by the time the field reports its focus
     *  lost, a click elsewhere has already changed the selection). */
    struct BlockTyping final {
        std::size_t cell { 0 };
        std::vector<std::size_t> cells;
    };
    std::optional<BlockTyping> blockTyping_;
    /** A left click held on the cells, and whether it reached another one. */
    bool dragSelecting_ { false };
    bool draggedToBlock_ { false };
    std::vector<calibration::CalibrationEntry> undo_;
    std::vector<calibration::CalibrationEntry> redo_;
    juce::TextButton loadButton_ { "Load" };
    juce::TextButton saveButton_ { "Save" };
    juce::TextButton moreButton_ { "More" };
    juce::TextButton placementButton_ { "Dock" };
    static constexpr std::size_t traceCapacity = 90;
    /** The operating point's last moves, (rpm, normalised load), oldest first. */
    std::deque<std::pair<double, double>> trace_;
    bool traceShown_ { true };
    juce::Rectangle<int> gridArea_;
    juce::TextButton compareButton_ { "Compare" };
    /** The tables as first opened (or last loaded): "the original". */
    calibration::CalibrationDraft original_;
    std::optional<calibration::CalibrationDraft> reference_;
    juce::String referenceName_;
    /** Each cell's difference from the reference, as shown (NaN: none). */
    std::vector<double> differences_;
    int differencePrecision_ { 2 };
    juce::String comparisonSummary_;
    juce::TextButton viewButton_ { "Table + 3-D" };
    EcuMapViewMode view_ { EcuMapViewMode::tableAndSurface };
    EcuMapView mapView_ { *this };
    friend class EcuMapView;
    bool axisEditKeepsValues_ { false };
    juce::TextButton vtecButton_ { "Fit VTEC cams" };
    juce::TextButton antiLagButton_ { "Anti-lag off" };
    bool vtecFittable_ { false };
    /** The switches the engine has, on screen or in the menu. */
    bool vtecOffered_ { false };
    bool antiLagOffered_ { false };
    juce::Label statusLabel_;
    juce::Label descriptionLabel_;
    std::vector<std::unique_ptr<juce::Label>> xLabels_;
    std::vector<std::unique_ptr<juce::Label>> yLabels_;
    std::vector<std::unique_ptr<juce::TextEditor>> valueEditors_;
    std::vector<juce::String> committedTexts_;
    std::size_t xCount_ { 1 };
    std::size_t yCount_ { 1 };
    std::unique_ptr<juce::FileChooser> fileChooser_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EcuTunerComponent)
};

/** The tuner in a window of its own (a second screen). It shows a tuner the
 *  main window owns, which moves between the two. */
class EcuTunerWindow final : public juce::DocumentWindow {
public:
    EcuTunerWindow();
    ~EcuTunerWindow() override;
    void closeButtonPressed() override;
    /** Takes the tuner in and comes to the front, where it was last. */
    void show(EcuTunerComponent& tuner);
    /** Lets the tuner go and hides. */
    void release();

private:
    /** Its own tooltips: a tooltip window parented to another window shows
        none over this one. */
    juce::TooltipWindow tooltips_ { this, 650 };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EcuTunerWindow)
};

} // namespace enginelab
