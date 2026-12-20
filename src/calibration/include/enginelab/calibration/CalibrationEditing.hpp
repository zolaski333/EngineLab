#pragma once

#include <enginelab/calibration/CalibrationTypes.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace enginelab::calibration {

/** What a tuner does to a block of selected cells at once. */
enum class CellOperation {
    /** Adds `amount` to every selected cell. */
    add,
    /** Scales every selected cell by (1 + amount / 100). */
    scalePercent,
    /** Sets every selected cell to `amount`. */
    set,
    /** Each selected cell becomes the mean of itself and its neighbours along
     *  both axes (selected or not): one pass of a 3x3 cross filter. */
    smooth,
    /** Fills the selection's rectangle by bilinear interpolation between its
     *  four corner cells (a curve: linearly between its two ends). */
    interpolate
};

/**
 * Applies `operation` to the cells `selected` (row-major indices: y * columns
 * + x; a scalar has the one cell 0). Results are clamped to the entry's hard
 * limits; indices outside the entry are ignored. Returns whether any value
 * changed.
 */
bool applyCellOperation(CalibrationEntry& entry, const std::vector<std::size_t>& selected,
                        CellOperation operation, double amount = 0.0);

/** The step of a "+" or "-" click: ten units of the entry's last displayed
 *  digit (0.1 for an entry shown with two decimals, 10 for whole numbers). */
[[nodiscard]] double cellStep(const CalibrationMetadata& metadata) noexcept;

/** The cells of the rectangle spanned by two cells of a grid `columns` wide. */
[[nodiscard]] std::vector<std::size_t> cellRectangle(std::size_t anchor, std::size_t corner,
                                                     std::size_t columns);

/** An entry's grid: its columns and rows (a scalar is 1 x 1, a curve one
 *  row). */
struct GridShape final {
    std::size_t columns { 1 };
    std::size_t rows { 1 };
};
[[nodiscard]] GridShape gridShapeOf(const CalibrationEntry& entry) noexcept;

/** A rectangle of values copied from a grid, row-major. */
struct CellBlock final {
    std::size_t columns { 0 };
    std::size_t rows { 0 };
    std::vector<double> values;
    [[nodiscard]] bool empty() const noexcept { return values.empty(); }
};

/** The block of `entry` spanned by `selected` (its bounding rectangle: a cell
 *  inside it that was not selected is copied too). Empty when no index is
 *  inside the entry. */
[[nodiscard]] CellBlock copyCells(const CalibrationEntry& entry, const std::vector<std::size_t>& selected);

/** The block as a spreadsheet holds it on the clipboard: cells separated by
 *  tabs, rows by newlines, `precision` decimals. */
[[nodiscard]] std::string cellBlockToText(const CellBlock& block, int precision);

/** A block read back from a spreadsheet's clipboard or a CSV row set: cells
 *  separated by tabs, semicolons or commas (one separator for the whole
 *  text, the first found in that order); with tabs or semicolons a decimal
 *  comma reads as a point (a French spreadsheet's 13,2). Rows may differ in
 *  length only by trailing empty cells. Empty when a cell is not a finite
 *  number or the rows are ragged. */
[[nodiscard]] CellBlock cellBlockFromText(std::string_view text);

/** Pastes `block` with its top-left cell on `topLeft` (row-major index),
 *  clipped at the grid's right and bottom edges, clamped to the entry's hard
 *  limits. Returns whether any value changed. */
bool pasteCells(CalibrationEntry& entry, std::size_t topLeft, const CellBlock& block);

/**
 * A table or curve as CSV, as a spreadsheet opens it. A table: a first row of
 * the entry's id then the X breakpoints, then one row a Y breakpoint, the Y
 * breakpoint first, then its values. A curve: a first row of the axis's id
 * then its breakpoints, a second row of the entry's id then its values.
 * Breakpoints as stored; values times `valueScale` (the tuner's display
 * scale: a methanol AFR map is written in methanol AFR). Numbers in their
 * shortest exact form, a point for decimals. Empty for a scalar.
 */
[[nodiscard]] std::string entryToCsv(const CalibrationEntry& entry, double valueScale = 1.0);

/**
 * Reads CSV laid out as entryToCsv writes it (commas; or semicolons or tabs,
 * with decimal commas) into `entry`: its breakpoints and values, values
 * divided by `valueScale`. The first cell (an id) is not checked, so one
 * map's CSV can go into another of the same size. Refused, `entry`
 * untouched and `error` saying why, when the size differs from the entry's,
 * a cell is not a number, an axis is not strictly increasing or a value is
 * outside the entry's hard limits.
 */
bool entryFromCsv(CalibrationEntry& entry, std::string_view csv, double valueScale, std::string& error);

/** Which axis of an entry: a curve has only X. */
enum class AxisSide { x, y };

/** What a moved breakpoint does to the values. */
enum class AxisEdit {
    /** The map's surface is kept: every cell becomes the old map read at its
     *  new breakpoints (bilinearly, clamped at the ends, as the ECU reads
     *  it). Cells whose breakpoints did not move keep their exact value;
     *  the engine runs as before at every breakpoint, and only between
     *  breakpoints does the coarser or finer grid change anything. */
    reinterpolate,
    /** The cells keep their numbers and now stand at the new breakpoint
     *  (the moved row or column means another speed or load). */
    keepValues
};

/** Moves breakpoint `index` of `side` to `value`. It must stay strictly
 *  between its neighbours. Returns whether the entry changed; `error` says
 *  why when it was refused (empty when the value was already there). */
bool setBreakpoint(CalibrationEntry& entry, AxisSide side, std::size_t index, double value, AxisEdit mode,
                   std::string& error);

/** Where an operating point falls on an entry's grid, in cells: column 2.3
 *  is 30 % of the way from column 2's breakpoint to column 3's, clamped at
 *  the ends as the ECU reads the map. */
struct GridPoint final {
    double column { 0.0 };
    double row { 0.0 };
};

/** The engine's speed and load on `entry`'s grid: a table on engine speed
 *  and normalised load, or a curve on either. Nothing for another axis (a
 *  coolant temperature, a time) or a single value. */
[[nodiscard]] std::optional<GridPoint> operatingCell(const CalibrationEntry& entry, double rpm, double normalizedLoad);

/** Each cell of `current` minus `reference` read at the same place: at the
 *  cell's own breakpoints, bilinearly and clamped at the ends (as the ECU
 *  reads a map), so two maps on different axes compare where the engine
 *  runs. Nothing when the two are not the same kind (a table and a curve). */
[[nodiscard]] std::optional<std::vector<double>> differenceFrom(const CalibrationEntry& current,
                                                                const CalibrationEntry& reference);

} // namespace enginelab::calibration
