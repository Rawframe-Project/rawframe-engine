#pragma once

// Paths over a grid of cells, as a tile game walks one: each cell open at
// a cost a meter, or closed, searched by Maul Nav on four neighbours or
// eight, the same path on every platform for the same grid. Maul Nav's
// types stay inside this module.

#include "rawframe/navigation/navmesh.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace rawframe::navigation {

/// The most cells a grid has each way, Maul Nav's bound.
inline constexpr std::int32_t kMostGridSide = 32768;
/// The most costs a grid's open cells may have besides one: Maul Nav
/// holds each as an area of its own.
inline constexpr std::size_t kMostGridCosts = 62;
/// The cheapest and the dearest a meter across an open cell may cost.
inline constexpr double kLeastGridCost = 0.001;
inline constexpr double kMostGridCost = 1'000'000;

/// A cell, its column from the left and its row from the first.
struct GridCell {
    std::int32_t column = 0;
    std::int32_t row = 0;
    friend bool operator==(const GridCell&, const GridCell&) = default;
};

/// A grid: `columns` by `rows` cells, each `cellSize` meters a side, and
/// each cell's cost a meter, row by row from the first, each from the
/// left; nought closes a cell.
struct GridSettings {
    std::int32_t columns = 0;
    std::int32_t rows = 0;
    double cellSize = 1;
    std::vector<double> costs;
};

/// The neighbours a search steps to: all eight, a diagonal only past two
/// open cells so no step cuts a closed corner; or the four across a side.
enum class GridMoves : std::uint8_t {
    Eight,
    Four,
};

/// A grid path: how it ended (`OffMesh` from a closed cell, `Partial` short
/// of an end it cannot reach), the cells it turns at from the start on,
/// last the end or, short of it, where Maul Nav's search left it; what it
/// costs, each step its length times the mean of its two cells' costs; and
/// its length in meters.
struct GridPath {
    PathEnd end = PathEnd::OffMesh;
    std::vector<GridCell> cells;
    double cost = 0;
    double length = 0;
};

class Grid {
public:
    /// The grid `settings` lays out; refused (`Invalid`) for a side of no
    /// cell or past kMostGridSide, a cell size not above nought or not
    /// finite, a cost for other than every cell, a cost that is neither
    /// nought nor from kLeastGridCost to kMostGridCost, or more than
    /// kMostGridCosts costs besides one.
    [[nodiscard]] static result::Result<std::unique_ptr<Grid>> create(const GridSettings& settings);

    Grid(const Grid&) = delete;
    Grid& operator=(const Grid&) = delete;
    ~Grid();

    /// The cheapest path from `from` to `to` on `moves`; refused
    /// (`Invalid`) for a cell outside the grid.
    [[nodiscard]] result::Result<GridPath> path(GridCell from, GridCell to, GridMoves moves);

    [[nodiscard]] std::int32_t columns() const noexcept;
    [[nodiscard]] std::int32_t rows() const noexcept;

    struct State;

private:
    explicit Grid(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::navigation
