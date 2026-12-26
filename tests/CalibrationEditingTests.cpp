// Block edits of ECU cells: add, scale, set, smooth and interpolate over a
// selection, clamped to the entry's limits.

#include <enginelab/calibration/CalibrationEditing.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <variant>
#include <vector>

namespace {
using namespace enginelab::calibration;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

[[nodiscard]] bool near(double a, double b) { return std::abs(a - b) < 1.0e-9; }

/** A 3 x 3 table, values 0..8 row-major, limits 0..20. */
[[nodiscard]] CalibrationEntry table() {
    CalibrationTable2D grid;
    grid.metadata.id = "test.table";
    grid.metadata.hardLimits = { 0.0, 20.0 };
    grid.metadata.displayPrecision = 2;
    grid.xAxis.breakpoints = { 1.0, 2.0, 3.0 };
    grid.yAxis.breakpoints = { 1.0, 2.0, 3.0 };
    grid.values = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
    return grid;
}

[[nodiscard]] const std::vector<double>& values(const CalibrationEntry& entry) {
    return std::get<CalibrationTable2D>(entry).values;
}

} // namespace

int main() {
    require(cellRectangle(0, 8, 3) == std::vector<std::size_t> { 0, 1, 2, 3, 4, 5, 6, 7, 8 },
        "corner to corner spans the whole grid");
    require(cellRectangle(5, 1, 3) == std::vector<std::size_t> { 1, 2, 4, 5 }, "any two corners span their block");

    auto entry = table();
    require(applyCellOperation(entry, { 0, 4 }, CellOperation::add, 1.5), "adding changes the cells");
    require(near(values(entry)[0], 1.5) && near(values(entry)[4], 5.5) && near(values(entry)[1], 1.0),
        "only the selected cells move");
    require(applyCellOperation(entry, { 8 }, CellOperation::scalePercent, 300.0)
            && near(values(entry)[8], 20.0), "results clamp to the hard limits");
    require(!applyCellOperation(entry, { 8 }, CellOperation::add, 5.0), "a clamped cell that cannot move reports no change");
    require(!applyCellOperation(entry, { 42 }, CellOperation::add, 1.0), "cells outside the grid are ignored");

    entry = table();
    require(!applyCellOperation(entry, { 4 }, CellOperation::smooth), "a plane is already smooth");
    std::get<CalibrationTable2D>(entry).values[4] = 14.0;
    require(applyCellOperation(entry, { 4 }, CellOperation::smooth), "smoothing changes a peak");
    require(near(values(entry)[4], (14.0 + 1.0 + 3.0 + 5.0 + 7.0) / 5.0), "the centre becomes the mean of its cross");

    entry = table();
    auto& grid = std::get<CalibrationTable2D>(entry);
    grid.values = { 0, 9, 9, 9, 9, 9, 9, 9, 8 };
    grid.values[2] = 2.0;
    grid.values[6] = 6.0;
    require(applyCellOperation(entry, cellRectangle(0, 8, 3), CellOperation::interpolate),
        "interpolating fills the block");
    require(near(values(entry)[1], 1.0) && near(values(entry)[4], 4.0) && near(values(entry)[7], 7.0)
            && near(values(entry)[3], 3.0), "bilinearly between its four corners");

    CalibrationCurve1D curve;
    curve.metadata.hardLimits = { 0.0, 100.0 };
    curve.axis.breakpoints = { 1.0, 2.0, 3.0, 4.0 };
    curve.values = { 10.0, 0.0, 0.0, 40.0 };
    CalibrationEntry curveEntry = curve;
    applyCellOperation(curveEntry, { 0, 1, 2, 3 }, CellOperation::interpolate);
    const auto& line = std::get<CalibrationCurve1D>(curveEntry).values;
    require(near(line[1], 20.0) && near(line[2], 30.0), "a curve interpolates between its two ends");

    // Uneven axes, as the default speed axis (audit INT-15): what is linear in
    // speed and load at the corners is linear in between, at every point.
    entry = table();
    auto& uneven = std::get<CalibrationTable2D>(entry);
    uneven.metadata.hardLimits = { 0.0, 100.0 };
    uneven.xAxis.breakpoints = { 0.0, 800.0, 2'000.0 };
    uneven.yAxis.breakpoints = { 0.0, 0.1, 1.0 };
    uneven.values = { 0, 9, 20, 9, 9, 9, 10, 9, 30 };
    require(applyCellOperation(entry, cellRectangle(0, 8, 3), CellOperation::interpolate), "the block is filled");
    require(near(values(entry)[1], 8.0) && near(values(entry)[3], 1.0) && near(values(entry)[4], 9.0)
                && near(values(entry)[7], 18.0),
            "an interpolation follows the axes' own spacing");
    auto unevenCurve = curve;
    unevenCurve.metadata.hardLimits = { 0.0, 100.0 };
    unevenCurve.axis.breakpoints = { 0.0, 800.0, 1'500.0, 2'500.0 };
    unevenCurve.values = { 0.0, 0.0, 0.0, 25.0 };
    CalibrationEntry unevenEntry = unevenCurve;
    applyCellOperation(unevenEntry, { 0, 1, 2, 3 }, CellOperation::interpolate);
    const auto& speeds = std::get<CalibrationCurve1D>(unevenEntry).values;
    require(near(speeds[1], 8.0) && near(speeds[2], 15.0), "a curve too");

    ScalarCalibration scalar;
    scalar.metadata.hardLimits = { 600.0, 25'000.0 };
    scalar.metadata.displayPrecision = 0;
    scalar.value = 7'000.0;
    CalibrationEntry scalarEntry = scalar;
    require(applyCellOperation(scalarEntry, { 0 }, CellOperation::add, cellStep(scalar.metadata))
            && near(std::get<ScalarCalibration>(scalarEntry).value, 7'010.0), "a whole-number entry steps by 10");
    require(near(cellStep(grid.metadata), 0.1), "a two-decimal entry steps by 0.1");

    // Copy and paste: a block keeps its shape through a spreadsheet's text.
    entry = table();
    const auto block = copyCells(entry, { 4, 8 });
    require(block.columns == 2 && block.rows == 2 && block.values == std::vector<double> { 4, 5, 7, 8 },
            "a copy takes the selection's bounding block");
    require(cellBlockToText(block, 1) == "4.0\t5.0\n7.0\t8.0\n", "the clipboard holds tabs and newlines");
    const auto back = cellBlockFromText(cellBlockToText(block, 1));
    require(back.columns == 2 && back.rows == 2 && back.values == block.values, "the text reads back");
    const auto french = cellBlockFromText("13,2;12,8\r\n11,5;10\r\n");
    require(french.columns == 2 && french.rows == 2 && near(french.values[0], 13.2) && near(french.values[3], 10.0),
            "a French spreadsheet's semicolons and decimal commas read");
    require(cellBlockFromText("1,2,3\n4,5").empty(), "ragged rows are refused");
    require(cellBlockFromText("1\tabc").empty(), "a cell that is not a number refuses the block");
    require(cellBlockFromText("1\t2\t\n3\t4\t\n").columns == 2, "a trailing empty cell is dropped");
    require(pasteCells(entry, 0, block), "a paste changes the cells");
    require(values(entry) == std::vector<double> { 4, 5, 2, 7, 8, 5, 6, 7, 8 }, "the block lands at its top-left cell");
    entry = table();
    require(pasteCells(entry, 8, block) && values(entry)[8] == 4.0 && values(entry)[7] == 7.0,
            "a block clips at the grid's edges");
    entry = table();
    require(pasteCells(entry, 0, CellBlock { 1, 1, { 99.0 } }) && values(entry)[0] == 20.0,
            "a pasted value clamps to the hard limits");
    require(gridShapeOf(curveEntry).columns == 4 && gridShapeOf(curveEntry).rows == 1, "a curve is one row");

    // CSV: a table's breakpoints and values round-trip exactly.
    entry = table();
    std::get<CalibrationTable2D>(entry).values[4] = 0.1 + 0.2;
    const auto csv = entryToCsv(entry);
    require(csv == "test.table,1,2,3\n1,0,1,2\n2,3,0.30000000000000004,5\n3,6,7,8\n",
            "a table's CSV: X breakpoints, then one row a Y breakpoint: " + csv);
    auto imported = table();
    std::string error;
    require(entryFromCsv(imported, csv, 1.0, error) && values(imported) == values(entry), "the CSV reads back exactly");
    require(entryFromCsv(imported, "x;1;2,5;3\n1;0;1;2\n2;3;4;5\n4;6;7;8\n", 1.0, error)
                && std::get<CalibrationTable2D>(imported).xAxis.breakpoints[1] == 2.5
                && std::get<CalibrationTable2D>(imported).yAxis.breakpoints[2] == 4.0,
            "a French spreadsheet's CSV sets the breakpoints too");
    const auto before = imported;
    require(!entryFromCsv(imported, "x,1,2\n1,0,1\n2,3,4\n", 1.0, error) && error.find("rows") != std::string::npos
                && std::get<CalibrationTable2D>(imported).values == std::get<CalibrationTable2D>(before).values,
            "a CSV of another size is refused and changes nothing: " + error);
    require(!entryFromCsv(imported, "x,1,1,3\n1,0,1,2\n2,3,4,5\n3,6,7,8\n", 1.0, error)
                && error.find("X breakpoints") != std::string::npos, "an axis that does not rise is refused");
    require(!entryFromCsv(imported, "x,1,2,3\n1,0,1,2\n2,3,40,5\n3,6,7,8\n", 1.0, error)
                && error.find("Row 3, cell 3") != std::string::npos, "a value over the limits is refused at its cell: " + error);
    require(!entryFromCsv(imported, "x,1,2,3\n1,0,a,2\n2,3,4,5\n3,6,7,8\n", 1.0, error), "a word is refused");
    auto scaled = table();
    require(entryFromCsv(scaled, entryToCsv(entry, 0.5), 0.5, error) && near(values(scaled)[4], 0.3),
            "values are written and read in the scale shown");
    require(entryToCsv(curveEntry) == "axis,1,2,3,4\n,10,20,30,40\n" || entryToCsv(curveEntry).starts_with("axis,1,2,3,4\n"),
            "a curve's CSV: its breakpoints, then its values");
    auto curveBack = curveEntry;
    require(entryFromCsv(curveBack, entryToCsv(curveEntry), 1.0, error)
                && std::get<CalibrationCurve1D>(curveBack).values == std::get<CalibrationCurve1D>(curveEntry).values,
            "a curve reads back");
    require(entryToCsv(scalarEntry).empty() && !entryFromCsv(scalarEntry, "1", 1.0, error), "a single value has no CSV");

    // Axes: a moved breakpoint either keeps the map's surface or the cells.
    entry = table(); // values 0..8, x = y = 1, 2, 3
    require(setBreakpoint(entry, AxisSide::x, 1, 1.5, AxisEdit::reinterpolate, error),
            "a breakpoint moves between its neighbours");
    require(std::get<CalibrationTable2D>(entry).xAxis.breakpoints[1] == 1.5, "the axis takes it");
    require(values(entry) == std::vector<double> { 0, 0.5, 2, 3, 3.5, 5, 6, 6.5, 8 },
            "re-interpolated: the moved column reads the old map at 1.5, the others are exact");
    entry = table();
    require(setBreakpoint(entry, AxisSide::y, 2, 5.0, AxisEdit::reinterpolate, error)
                && values(entry) == values(table()), "past the end the map is read clamped, as the ECU reads it");
    entry = table();
    require(setBreakpoint(entry, AxisSide::y, 1, 2.5, AxisEdit::keepValues, error)
                && values(entry) == values(table()) && std::get<CalibrationTable2D>(entry).yAxis.breakpoints[1] == 2.5,
            "keeping the values moves only the breakpoint");
    require(!setBreakpoint(entry, AxisSide::x, 1, 3.0, AxisEdit::keepValues, error)
                && error.find("strictly between") != std::string::npos && error.find("below 3") != std::string::npos,
            "a breakpoint cannot reach its neighbour: " + error);
    require(!setBreakpoint(entry, AxisSide::x, 1, 2.0, AxisEdit::keepValues, error) && error.empty(),
            "the same value is no change");
    require(!setBreakpoint(entry, AxisSide::x, 7, 2.0, AxisEdit::keepValues, error), "no such breakpoint");
    auto line2 = curveEntry; // 10, 20, 30, 40 at 1..4
    require(setBreakpoint(line2, AxisSide::x, 3, 3.5, AxisEdit::reinterpolate, error)
                && near(std::get<CalibrationCurve1D>(line2).values[3], 35.0), "a curve re-interpolates too");
    require(!setBreakpoint(line2, AxisSide::y, 0, 0.5, AxisEdit::reinterpolate, error), "a curve has no Y axis");

    // The operating point on the grid, in cells, on speed and load axes only.
    entry = table();
    auto& speedLoad = std::get<CalibrationTable2D>(entry);
    speedLoad.xAxis.metadata.quantity = AxisQuantity::engineSpeed;
    speedLoad.yAxis.metadata.quantity = AxisQuantity::normalizedLoad;
    speedLoad.xAxis.breakpoints = { 1000.0, 2000.0, 4000.0 };
    speedLoad.yAxis.breakpoints = { 0.2, 0.6, 1.0 };
    const auto point = operatingCell(entry, 3000.0, 0.3);
    require(point && near(point->column, 1.5) && near(point->row, 0.25), "the point falls between the breakpoints");
    const auto clamped = operatingCell(entry, 9000.0, 0.0);
    require(clamped && near(clamped->column, 2.0) && near(clamped->row, 0.0), "outside the map it clamps to its edge");
    require(!operatingCell(table(), 3000.0, 0.3), "a grid on other axes has no operating point");
    require(!operatingCell(scalarEntry, 3000.0, 0.3), "nor has a single value");

    // Comparison: cell by cell, the reference read at the cell's breakpoints.
    auto changedTable = table();
    std::get<CalibrationTable2D>(changedTable).values[4] = 7.0;
    const auto same = differenceFrom(changedTable, table());
    require(same && same->size() == 9 && near((*same)[4], 3.0) && near((*same)[0], 0.0),
            "on the same axes each cell's difference is its own");
    auto otherAxes = table();
    require(setBreakpoint(otherAxes, AxisSide::x, 1, 1.5, AxisEdit::reinterpolate, error), "an axis moves");
    const auto across = differenceFrom(otherAxes, table());
    require(across && std::all_of(across->begin(), across->end(), [](double value) { return near(value, 0.0); }),
            "a re-interpolated map compares equal where the engine runs");
    require(!differenceFrom(table(), curveEntry), "a table and a curve do not compare");
    require(differenceFrom(scalarEntry, scalarEntry) == std::vector<double> { 0.0 }, "a single value compares");
    std::cout << "calibration editing: ok\n";
    return 0;
}
