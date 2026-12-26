#include <enginelab/calibration/CalibrationEditing.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <functional>
#include <system_error>
#include <limits>
#include <type_traits>
#include <variant>

namespace enginelab::calibration {
namespace {

[[nodiscard]] double clampToLimits(const CalibrationMetadata& metadata, double value) noexcept {
    const auto low = metadata.hardLimits.minimum.value_or(-std::numeric_limits<double>::infinity());
    const auto high = metadata.hardLimits.maximum.value_or(std::numeric_limits<double>::infinity());
    return std::clamp(value, low, high);
}

/** The grid behind an entry: its values and its width and height. */
struct Grid final {
    std::vector<double>* values { nullptr };
    std::size_t columns { 1 };
    std::size_t rows { 1 };
    /** The axes' values, for what depends on their spacing; empty: even. */
    const std::vector<double>* xAxis { nullptr };
    const std::vector<double>* yAxis { nullptr };
};

/** How far `at` is from `first` to `last`, by the axis's values. */
[[nodiscard]] double fractionAlong(const std::vector<double>* axis, std::size_t first, std::size_t last,
                                   std::size_t at) noexcept {
    if (last <= first) return 0.0;
    if (axis != nullptr && last < axis->size() && (*axis)[last] > (*axis)[first])
        return ((*axis)[at] - (*axis)[first]) / ((*axis)[last] - (*axis)[first]);
    return static_cast<double>(at - first) / static_cast<double>(last - first);
}

[[nodiscard]] double operated(double value, CellOperation operation, double amount) noexcept {
    switch (operation) {
        case CellOperation::add: return value + amount;
        case CellOperation::scalePercent: return value * (1.0 + amount / 100.0);
        case CellOperation::set: return amount;
        case CellOperation::smooth:
        case CellOperation::interpolate: break;
    }
    return value;
}

bool applyToGrid(const CalibrationMetadata& metadata, const Grid& grid,
                 const std::vector<std::size_t>& selected, CellOperation operation, double amount) {
    auto& values = *grid.values;
    std::vector<std::size_t> cells;
    for (const auto index : selected)
        if (index < values.size()) cells.push_back(index);
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    if (cells.empty()) return false;
    const auto before = values;
    if (operation == CellOperation::smooth) {
        // Read from the unmodified values so the result does not depend on
        // the order cells are visited in.
        for (const auto index : cells) {
            const auto x = index % grid.columns;
            const auto y = index / grid.columns;
            auto sum = before[index];
            auto count = 1.0;
            const auto add = [&](std::size_t neighbour) { sum += before[neighbour]; count += 1.0; };
            if (x > 0) add(index - 1);
            if (x + 1 < grid.columns) add(index + 1);
            if (y > 0) add(index - grid.columns);
            if (y + 1 < grid.rows) add(index + grid.columns);
            values[index] = sum / count;
        }
    } else if (operation == CellOperation::interpolate) {
        auto left = grid.columns, right = std::size_t { 0 }, top = grid.rows, bottom = std::size_t { 0 };
        for (const auto index : cells) {
            left = std::min(left, index % grid.columns);
            right = std::max(right, index % grid.columns);
            top = std::min(top, index / grid.columns);
            bottom = std::max(bottom, index / grid.columns);
        }
        const auto at = [&](std::size_t x, std::size_t y) { return before[y * grid.columns + x]; };
        const auto topLeft = at(left, top);
        const auto topRight = at(right, top);
        const auto bottomLeft = at(left, bottom);
        const auto bottomRight = at(right, bottom);
        for (const auto index : cells) {
            const auto x = index % grid.columns;
            const auto y = index / grid.columns;
            const auto u = fractionAlong(grid.xAxis, left, right, x);
            const auto v = fractionAlong(grid.yAxis, top, bottom, y);
            values[index] = std::lerp(std::lerp(topLeft, topRight, u), std::lerp(bottomLeft, bottomRight, u), v);
        }
    } else {
        for (const auto index : cells) values[index] = operated(values[index], operation, amount);
    }
    for (const auto index : cells) values[index] = clampToLimits(metadata, values[index]);
    return values != before;
}

/** Text cut into rows of cells: by tabs, semicolons or commas (the first
 *  found in that order, for the whole text), blank lines skipped, each cell
 *  trimmed of spaces and quotes. */
struct TextTable final {
    std::vector<std::vector<std::string>> rows;
    /** Tabs or semicolons: a decimal comma reads as a point. */
    bool decimalComma { false };
};

[[nodiscard]] TextTable splitText(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    const auto separator = text.find('\t') != std::string_view::npos ? '\t'
        : text.find(';') != std::string_view::npos ? ';' : ',';
    const auto trim = [](std::string_view value) {
        while (!value.empty() && (value.front() == ' ' || value.front() == '"' || value.front() == '\''))
            value.remove_prefix(1);
        while (!value.empty() && (value.back() == ' ' || value.back() == '"' || value.back() == '\''
                                  || value.back() == '\r'))
            value.remove_suffix(1);
        return value;
    };
    TextTable table;
    table.decimalComma = separator != ',';
    std::size_t start = 0;
    while (start <= text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        const auto line = trim(text.substr(start, end - start));
        start = end + 1;
        if (line.empty()) continue;
        std::vector<std::string> cells;
        std::size_t cellStart = 0;
        while (cellStart <= line.size()) {
            auto cellEnd = line.find(separator, cellStart);
            if (cellEnd == std::string_view::npos) cellEnd = line.size();
            cells.emplace_back(trim(line.substr(cellStart, cellEnd - cellStart)));
            cellStart = cellEnd + 1;
        }
        table.rows.push_back(std::move(cells));
    }
    return table;
}

[[nodiscard]] bool parseNumber(std::string cell, bool decimalComma, double& value) {
    if (decimalComma) std::replace(cell.begin(), cell.end(), ',', '.');
    if (!cell.empty() && cell.front() == '+') cell.erase(cell.begin());
    if (cell.empty()) return false;
    const auto [parsedEnd, error] = std::from_chars(cell.data(), cell.data() + cell.size(), value);
    return error == std::errc {} && parsedEnd == cell.data() + cell.size() && std::isfinite(value);
}

/** The shortest text that reads back as the same double. */
[[nodiscard]] std::string shortest(double value) {
    std::array<char, 64> buffer {};
    const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    return error == std::errc {} ? std::string(buffer.data(), end) : std::string("0");
}

} // namespace

bool applyCellOperation(CalibrationEntry& entry, const std::vector<std::size_t>& selected,
                        CellOperation operation, double amount) {
    return std::visit([&](auto& calibrationEntry) {
        using T = std::decay_t<decltype(calibrationEntry)>;
        if constexpr (std::is_same_v<T, ScalarCalibration>) {
            if (std::find(selected.begin(), selected.end(), std::size_t { 0 }) == selected.end()) return false;
            if (operation == CellOperation::smooth || operation == CellOperation::interpolate) return false;
            const auto value = clampToLimits(calibrationEntry.metadata,
                operated(calibrationEntry.value, operation, amount));
            const auto changed = value != calibrationEntry.value;
            calibrationEntry.value = value;
            return changed;
        } else if constexpr (std::is_same_v<T, CalibrationCurve1D>) {
            return applyToGrid(calibrationEntry.metadata,
                Grid { &calibrationEntry.values, std::max<std::size_t>(1, calibrationEntry.values.size()), 1,
                       &calibrationEntry.axis.breakpoints },
                selected, operation, amount);
        } else {
            const auto columns = std::max<std::size_t>(1, calibrationEntry.xAxis.breakpoints.size());
            return applyToGrid(calibrationEntry.metadata,
                Grid { &calibrationEntry.values, columns, calibrationEntry.values.size() / columns,
                       &calibrationEntry.xAxis.breakpoints, &calibrationEntry.yAxis.breakpoints },
                selected, operation, amount);
        }
    }, entry);
}

double cellStep(const CalibrationMetadata& metadata) noexcept {
    return std::pow(10.0, 1.0 - static_cast<double>(std::clamp(metadata.displayPrecision, 0, 6)));
}

std::vector<std::size_t> cellRectangle(std::size_t anchor, std::size_t corner, std::size_t columns) {
    const auto width = std::max<std::size_t>(1, columns);
    const auto left = std::min(anchor % width, corner % width);
    const auto right = std::max(anchor % width, corner % width);
    const auto top = std::min(anchor / width, corner / width);
    const auto bottom = std::max(anchor / width, corner / width);
    std::vector<std::size_t> cells;
    for (auto y = top; y <= bottom; ++y)
        for (auto x = left; x <= right; ++x) cells.push_back(y * width + x);
    return cells;
}

GridShape gridShapeOf(const CalibrationEntry& entry) noexcept {
    return std::visit([](const auto& calibrationEntry) -> GridShape {
        using T = std::decay_t<decltype(calibrationEntry)>;
        if constexpr (std::is_same_v<T, ScalarCalibration>) {
            return { 1, 1 };
        } else if constexpr (std::is_same_v<T, CalibrationCurve1D>) {
            return { std::max<std::size_t>(1, calibrationEntry.values.size()), 1 };
        } else {
            const auto columns = std::max<std::size_t>(1, calibrationEntry.xAxis.breakpoints.size());
            return { columns, std::max<std::size_t>(1, calibrationEntry.values.size() / columns) };
        }
    }, entry);
}

CellBlock copyCells(const CalibrationEntry& entry, const std::vector<std::size_t>& selected) {
    const auto shape = gridShapeOf(entry);
    const auto cellCount = shape.columns * shape.rows;
    auto left = shape.columns, right = std::size_t { 0 }, top = shape.rows, bottom = std::size_t { 0 };
    for (const auto index : selected) {
        if (index >= cellCount) continue;
        left = std::min(left, index % shape.columns);
        right = std::max(right, index % shape.columns);
        top = std::min(top, index / shape.columns);
        bottom = std::max(bottom, index / shape.columns);
    }
    if (left > right || top > bottom) return {};
    const auto values = std::visit([](const auto& calibrationEntry) -> std::vector<double> {
        using T = std::decay_t<decltype(calibrationEntry)>;
        if constexpr (std::is_same_v<T, ScalarCalibration>) return { calibrationEntry.value };
        else return calibrationEntry.values;
    }, entry);
    CellBlock block;
    block.columns = right - left + 1;
    block.rows = bottom - top + 1;
    for (auto y = top; y <= bottom; ++y)
        for (auto x = left; x <= right; ++x) {
            const auto index = y * shape.columns + x;
            block.values.push_back(index < values.size() ? values[index] : 0.0);
        }
    return block;
}

std::string cellBlockToText(const CellBlock& block, int precision) {
    std::string text;
    const auto digits = std::clamp(precision, 0, 9);
    for (std::size_t row = 0; row < block.rows; ++row) {
        for (std::size_t column = 0; column < block.columns; ++column) {
            const auto index = row * block.columns + column;
            if (index >= block.values.size()) break;
            if (column > 0) text += '\t';
            std::array<char, 64> buffer {};
            const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(),
                                                    block.values[index], std::chars_format::fixed, digits);
            if (error == std::errc {}) text.append(buffer.data(), end);
        }
        text += '\n';
    }
    return text;
}

CellBlock cellBlockFromText(std::string_view text) {
    const auto table = splitText(text);
    CellBlock block;
    for (const auto& cells : table.rows) {
        std::vector<double> row;
        for (const auto& cell : cells) {
            if (cell.empty()) {
                row.push_back(std::numeric_limits<double>::quiet_NaN());
                continue;
            }
            double value = 0.0;
            if (!parseNumber(cell, table.decimalComma, value)) return {};
            row.push_back(value);
        }
        // Trailing empty cells (a spreadsheet's ragged export) are dropped;
        // an empty cell inside the row is not a number.
        while (!row.empty() && std::isnan(row.back())) row.pop_back();
        if (row.empty() || std::any_of(row.begin(), row.end(), [](double value) { return std::isnan(value); }))
            return {};
        if (block.rows == 0) block.columns = row.size();
        else if (row.size() != block.columns) return {};
        block.values.insert(block.values.end(), row.begin(), row.end());
        ++block.rows;
    }
    if (block.values.empty()) return {};
    return block;
}

bool pasteCells(CalibrationEntry& entry, std::size_t topLeft, const CellBlock& block) {
    if (block.empty() || block.columns == 0) return false;
    const auto shape = gridShapeOf(entry);
    if (topLeft >= shape.columns * shape.rows) return false;
    const auto left = topLeft % shape.columns;
    const auto top = topLeft / shape.columns;
    std::vector<std::size_t> cells;
    std::vector<double> pasted;
    for (std::size_t row = 0; row < block.rows && top + row < shape.rows; ++row)
        for (std::size_t column = 0; column < block.columns && left + column < shape.columns; ++column) {
            const auto source = row * block.columns + column;
            if (source >= block.values.size()) continue;
            cells.push_back((top + row) * shape.columns + left + column);
            pasted.push_back(block.values[source]);
        }
    auto changed = false;
    for (std::size_t index = 0; index < cells.size(); ++index)
        changed = applyCellOperation(entry, { cells[index] }, CellOperation::set, pasted[index]) || changed;
    return changed;
}

std::string entryToCsv(const CalibrationEntry& entry, double valueScale) {
    std::string csv;
    const auto row = [&csv](const std::string& head, const auto& numbers, double scale) {
        csv += head;
        for (const auto value : numbers) {
            csv += ',';
            csv += shortest(value * scale);
        }
        csv += '\n';
    };
    if (const auto* curve = std::get_if<CalibrationCurve1D>(&entry)) {
        row(curve->axis.metadata.id.empty() ? std::string("axis") : curve->axis.metadata.id,
            curve->axis.breakpoints, 1.0);
        row(curve->metadata.id, curve->values, valueScale);
    } else if (const auto* table = std::get_if<CalibrationTable2D>(&entry)) {
        row(table->metadata.id, table->xAxis.breakpoints, 1.0);
        const auto columns = table->xAxis.breakpoints.size();
        for (std::size_t y = 0; y < table->yAxis.breakpoints.size(); ++y) {
            const auto first = table->values.begin() + static_cast<std::ptrdiff_t>(std::min(y * columns, table->values.size()));
            const auto last = table->values.begin()
                + static_cast<std::ptrdiff_t>(std::min((y + 1) * columns, table->values.size()));
            row(shortest(table->yAxis.breakpoints[y]), std::vector<double>(first, last), valueScale);
        }
    }
    return csv;
}

bool entryFromCsv(CalibrationEntry& entry, std::string_view csv, double valueScale, std::string& error) {
    if (!(valueScale > 0.0) || !std::isfinite(valueScale)) valueScale = 1.0;
    if (std::holds_alternative<ScalarCalibration>(entry)) {
        error = "A single value has no CSV form: type it.";
        return false;
    }
    const auto text = splitText(csv);
    auto rows = text.rows;
    // A spreadsheet pads short rows with empty cells: drop trailing ones.
    for (auto& cells : rows)
        while (cells.size() > 1 && cells.back().empty()) cells.pop_back();
    const auto shape = gridShapeOf(entry);
    const auto curve = std::holds_alternative<CalibrationCurve1D>(entry);
    const auto expectedRows = curve ? std::size_t { 2 } : shape.rows + 1;
    const auto describe = [&] {
        return curve ? "a curve's CSV is 2 rows (its breakpoints, then its values) of "
                + std::to_string(shape.columns + 1) + " cells"
            : "this table's CSV is " + std::to_string(expectedRows) + " rows of " + std::to_string(shape.columns + 1)
                + " cells: the X breakpoints, then one row a Y breakpoint and its values";
    };
    if (rows.size() != expectedRows) {
        error = "The file has " + std::to_string(rows.size()) + " rows; " + describe() + ".";
        return false;
    }
    for (std::size_t row = 0; row < rows.size(); ++row) {
        if (rows[row].size() != shape.columns + 1) {
            error = "Row " + std::to_string(row + 1) + " has " + std::to_string(rows[row].size()) + " cells; "
                + describe() + ".";
            return false;
        }
    }
    const auto number = [&](std::size_t row, std::size_t column, double& value) {
        if (parseNumber(rows[row][column], text.decimalComma, value)) return true;
        error = "Row " + std::to_string(row + 1) + ", cell " + std::to_string(column + 1) + " (\""
            + rows[row][column] + "\") is not a number.";
        return false;
    };
    std::vector<double> xBreakpoints(shape.columns);
    std::vector<double> yBreakpoints;
    std::vector<double> values;
    for (std::size_t column = 0; column < shape.columns; ++column)
        if (!number(0, column + 1, xBreakpoints[column])) return false;
    for (std::size_t row = 1; row < rows.size(); ++row) {
        if (!curve) {
            double breakpoint = 0.0;
            if (!number(row, 0, breakpoint)) return false;
            yBreakpoints.push_back(breakpoint);
        }
        for (std::size_t column = 0; column < shape.columns; ++column) {
            double value = 0.0;
            if (!number(row, column + 1, value)) return false;
            values.push_back(value / valueScale);
        }
    }
    const auto increasing = [](const std::vector<double>& axis) {
        return std::adjacent_find(axis.begin(), axis.end(), std::greater_equal<>()) == axis.end();
    };
    if (!increasing(xBreakpoints) || !increasing(yBreakpoints)) {
        error = std::string("The ") + (increasing(xBreakpoints) ? "Y" : "X")
            + " breakpoints must rise strictly from one to the next.";
        return false;
    }
    const auto& metadata = metadataOf(entry);
    for (std::size_t index = 0; index < values.size(); ++index) {
        const auto value = values[index];
        const auto low = metadata.hardLimits.minimum.value_or(-std::numeric_limits<double>::infinity());
        const auto high = metadata.hardLimits.maximum.value_or(std::numeric_limits<double>::infinity());
        if (value >= low && value <= high) continue;
        error = "Row " + std::to_string(index / shape.columns + 2) + ", cell "
            + std::to_string(index % shape.columns + 2) + ": " + shortest(value * valueScale)
            + " is outside the map's limits (" + shortest(low * valueScale) + " to " + shortest(high * valueScale) + ").";
        return false;
    }
    if (auto* curveEntry = std::get_if<CalibrationCurve1D>(&entry)) {
        curveEntry->axis.breakpoints = std::move(xBreakpoints);
        curveEntry->values = std::move(values);
    } else if (auto* table = std::get_if<CalibrationTable2D>(&entry)) {
        table->xAxis.breakpoints = std::move(xBreakpoints);
        table->yAxis.breakpoints = std::move(yBreakpoints);
        table->values = std::move(values);
    }
    error.clear();
    return true;
}


bool setBreakpoint(CalibrationEntry& entry, AxisSide side, std::size_t index, double value, AxisEdit mode,
                   std::string& error) {
    error.clear();
    auto* curve = std::get_if<CalibrationCurve1D>(&entry);
    auto* table = std::get_if<CalibrationTable2D>(&entry);
    CalibrationAxis* axis = curve != nullptr ? (side == AxisSide::x ? &curve->axis : nullptr)
        : table != nullptr ? (side == AxisSide::x ? &table->xAxis : &table->yAxis) : nullptr;
    if (axis == nullptr || index >= axis->breakpoints.size()) {
        error = "This map has no such breakpoint.";
        return false;
    }
    if (!std::isfinite(value)) {
        error = "A breakpoint is a finite number.";
        return false;
    }
    auto breakpoints = axis->breakpoints;
    if (breakpoints[index] == value) return false;
    const auto below = index > 0 ? breakpoints[index - 1] : -std::numeric_limits<double>::infinity();
    const auto above = index + 1 < breakpoints.size() ? breakpoints[index + 1] : std::numeric_limits<double>::infinity();
    if (!(value > below && value < above)) {
        error = "A breakpoint must stay strictly between its neighbours";
        if (index > 0) error += " (above " + shortest(below);
        if (index + 1 < breakpoints.size()) error += std::string(index > 0 ? ", " : " (") + "below " + shortest(above);
        error += ").";
        return false;
    }
    breakpoints[index] = value;
    if (mode == AxisEdit::reinterpolate) {
        if (curve != nullptr) {
            const auto old = *curve;
            for (std::size_t column = 0; column < curve->values.size() && column < breakpoints.size(); ++column)
                curve->values[column] = old.sampleClamped(breakpoints[column]);
        } else {
            const auto old = *table;
            const auto& xs = side == AxisSide::x ? breakpoints : old.xAxis.breakpoints;
            const auto& ys = side == AxisSide::y ? breakpoints : old.yAxis.breakpoints;
            for (std::size_t y = 0; y < ys.size(); ++y)
                for (std::size_t x = 0; x < xs.size(); ++x)
                    if (y * xs.size() + x < table->values.size())
                        table->values[y * xs.size() + x] = old.sampleClamped(xs[x], ys[y]);
        }
    }
    axis->breakpoints = std::move(breakpoints);
    return true;
}


std::optional<GridPoint> operatingCell(const CalibrationEntry& entry, double rpm, double normalizedLoad) {
    const auto coordinate = [&](const CalibrationAxis& axis) -> std::optional<double> {
        if (axis.breakpoints.empty()) return std::nullopt;
        double value = 0.0;
        if (axis.metadata.quantity == AxisQuantity::engineSpeed) value = rpm;
        else if (axis.metadata.quantity == AxisQuantity::normalizedLoad) value = normalizedLoad;
        else return std::nullopt;
        if (!std::isfinite(value)) return std::nullopt;
        const auto interval = axis.locateClamped(value);
        return static_cast<double>(interval.lowerIndex)
            + (interval.upperIndex > interval.lowerIndex ? interval.fraction : 0.0);
    };
    if (const auto* curve = std::get_if<CalibrationCurve1D>(&entry)) {
        const auto column = coordinate(curve->axis);
        if (!column) return std::nullopt;
        return GridPoint { *column, 0.0 };
    }
    if (const auto* table = std::get_if<CalibrationTable2D>(&entry)) {
        if (table->xAxis.metadata.quantity != AxisQuantity::engineSpeed
            || table->yAxis.metadata.quantity != AxisQuantity::normalizedLoad) return std::nullopt;
        const auto column = coordinate(table->xAxis);
        const auto row = coordinate(table->yAxis);
        if (!column || !row) return std::nullopt;
        return GridPoint { *column, *row };
    }
    return std::nullopt;
}


std::optional<std::vector<double>> differenceFrom(const CalibrationEntry& current, const CalibrationEntry& reference) {
    if (current.index() != reference.index()) return std::nullopt;
    if (const auto* scalar = std::get_if<ScalarCalibration>(&current))
        return std::vector<double> { scalar->value - std::get<ScalarCalibration>(reference).value };
    if (const auto* curve = std::get_if<CalibrationCurve1D>(&current)) {
        const auto& other = std::get<CalibrationCurve1D>(reference);
        if (other.values.empty()) return std::nullopt;
        std::vector<double> difference;
        for (std::size_t index = 0; index < curve->values.size() && index < curve->axis.breakpoints.size(); ++index)
            difference.push_back(curve->values[index] - other.sampleClamped(curve->axis.breakpoints[index]));
        return difference;
    }
    const auto& table = std::get<CalibrationTable2D>(current);
    const auto& other = std::get<CalibrationTable2D>(reference);
    if (other.values.empty()) return std::nullopt;
    std::vector<double> difference;
    const auto columns = table.xAxis.breakpoints.size();
    for (std::size_t index = 0; index < table.values.size() && columns > 0; ++index) {
        const auto y = index / columns;
        if (y >= table.yAxis.breakpoints.size()) break;
        difference.push_back(table.values[index]
            - other.sampleClamped(table.xAxis.breakpoints[index % columns], table.yAxis.breakpoints[y]));
    }
    return difference;
}

} // namespace enginelab::calibration
