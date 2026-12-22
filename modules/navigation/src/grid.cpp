#include "rawframe/navigation/grid.h"

#include "rawframe/navigation/errors.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <maul-nav/bake.h>
#include <maul-nav/flow.h>
#include <maul-nav/query.h>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::navigation {

namespace {

std::unexpected<result::Error> invalid(std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kNavigationDomain, code(NavigationError::Invalid), why)
            .error()};
}

/// The first area a cost other than one takes: 0 is closed, 1 costs one.
constexpr std::size_t kFirstCostedArea = 2;

} // namespace

struct Grid::State {
    std::vector<mnavAreaType> areas;
    mnavGrid grid{};
    mnavQueryFilter filter = mnavDefaultQueryFilter();
    mnavQuery* query = nullptr;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        mnavDestroyQuery(query);
    }
};

Grid::Grid(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

struct GridFlow::State {
    mnavGridFlow* field = nullptr;
    /// The grid that last built it; null before, or after a build that
    /// failed.
    const Grid::State* on = nullptr;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        mnavDestroyGridFlow(field);
    }
};

GridFlow::GridFlow(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

GridFlow::~GridFlow() = default;

result::Result<std::unique_ptr<GridFlow>> GridFlow::create(std::size_t cells) {
    if (cells < 1 || cells > kMostGridFlowCells) {
        return invalid("a grid flow field holds 1 to " + std::to_string(kMostGridFlowCells) + " cells");
    }
    mnavGridFlowDef def = mnavDefaultGridFlowDef();
    def.cells = static_cast<std::int32_t>(cells);
    auto state = std::make_unique<State>();
    if (mnavCreateGridFlow(&def, &state->field) != mnav_success) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::ResourceExhausted,
                                                           kNavigationDomain,
                                                           code(NavigationError::Limit),
                                                           "a grid flow field could not be made")
                                                  .error()};
    }
    return std::unique_ptr<GridFlow>{new GridFlow{std::move(state)}};
}

result::Status Grid::buildFlow(GridFlow& flow, std::span<const GridCell> goals, GridMoves moves) {
    State& state = *state_;
    GridFlow::State& field = *flow.state_;
    field.on = nullptr;
    const auto kInside = [&state](GridCell cell) {
        return cell.column >= 0 && cell.row >= 0 && cell.column < state.grid.width && cell.row < state.grid.height;
    };
    if (goals.size() > kMostGridFlowGoals || !std::ranges::all_of(goals, kInside)) {
        return invalid("a grid flow field's goals are at most " + std::to_string(kMostGridFlowGoals) +
                       " of the grid's cells");
    }
    std::array<mnavCell, kMostGridFlowGoals> cells{};
    for (std::size_t at = 0; at < goals.size(); ++at) {
        cells[at] = mnavCell{.x = goals[at].column, .y = goals[at].row};
    }
    state.grid.moves = moves == GridMoves::Four ? mnav_gridMovesFour : mnav_gridMovesEight;
    const mnavResult kBuilt = mnavGridFlow_Build(
        field.field, &state.grid, cells.data(), static_cast<std::int32_t>(goals.size()), &state.filter);
    if (kBuilt == mnav_errorCapacity) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::ResourceExhausted,
                                                           kNavigationDomain,
                                                           code(NavigationError::Limit),
                                                           "a grid has more cells than its flow field holds room for")
                                                  .error()};
    }
    if (kBuilt != mnav_success) {
        return std::unexpected<result::Error>{
            invalid("a grid flow field was refused").error().withContext("outcome", std::to_string(kBuilt))};
    }
    field.on = &state;
    return {};
}

result::Result<GridFlowStep> Grid::flowStep(const GridFlow& flow, GridCell from) const {
    const State& state = *state_;
    if (flow.state_->on != &state) {
        return invalid("a grid flow field is read by the grid that built it");
    }
    if (from.column < 0 || from.row < 0 || from.column >= state.grid.width || from.row >= state.grid.height) {
        return invalid("a grid flow step is from one of the grid's cells");
    }
    mnavCellFlow way{};
    const mnavResult kRead = mnavGridFlow_GetFlow(flow.state_->field, mnavCell{.x = from.column, .y = from.row}, &way);
    if (kRead != mnav_success) {
        return std::unexpected<result::Error>{
            invalid("a grid flow field could not be read").error().withContext("outcome", std::to_string(kRead))};
    }
    GridFlowStep step{.next = from};
    if (!std::isfinite(way.cost)) {
        return step;
    }
    step.found = true;
    step.next = GridCell{.column = way.next.x, .row = way.next.y};
    step.arrived = step.next == from;
    step.cost = way.cost;
    return step;
}

Grid::~Grid() = default;

result::Result<std::unique_ptr<Grid>> Grid::create(const GridSettings& settings) {
    if (settings.columns < 1 || settings.rows < 1 || settings.columns > kMostGridSide ||
        settings.rows > kMostGridSide) {
        return invalid("a grid is 1 to " + std::to_string(kMostGridSide) + " cells each way");
    }
    if (!std::isfinite(settings.cellSize) || !(settings.cellSize > 0)) {
        return invalid("a grid's cell is above nought meters");
    }
    if (settings.costs.size() != static_cast<std::size_t>(settings.columns) * static_cast<std::size_t>(settings.rows)) {
        return invalid("a grid has a cost for each of its cells");
    }
    auto state = std::make_unique<State>();
    state->areas.reserve(settings.costs.size());
    // Each cost besides one is an area of its own, in the order first met,
    // so the same grid makes the same areas.
    std::vector<double> costed;
    for (const double kCost : settings.costs) {
        if (kCost == 0) {
            state->areas.push_back(mnav_areaNone);
            continue;
        }
        if (!(kCost >= kLeastGridCost && kCost <= kMostGridCost)) {
            return invalid("a grid's cell costs nought, to close it, or from a thousandth to a million a meter");
        }
        if (kCost == 1) {
            state->areas.push_back(mnav_areaWalkable);
            continue;
        }
        auto kFound = std::ranges::find(costed, kCost);
        if (kFound == costed.end()) {
            if (costed.size() == kMostGridCosts) {
                return invalid("a grid's cells have at most " + std::to_string(kMostGridCosts) + " costs besides one");
            }
            costed.push_back(kCost);
            kFound = costed.end() - 1;
            state->filter.costs[kFirstCostedArea + costed.size() - 1] = static_cast<float>(kCost);
        }
        state->areas.push_back(static_cast<mnavAreaType>(kFirstCostedArea + (kFound - costed.begin())));
    }
    state->grid = mnavGrid{.areas = state->areas.data(),
                           .width = settings.columns,
                           .height = settings.rows,
                           .cellSize = static_cast<float>(settings.cellSize),
                           .moves = mnav_gridMovesEight};
    // Bounded by the cells it visits, not by how long the way is.
    mnavQueryDef query = mnavDefaultQueryDef();
    query.limits.nodes = kMostGridSearch;
    query.limits.pathLength = static_cast<float>(kLongestPath);
    if (mnavCreateQuery(&query, &state->query) != mnav_success) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::ResourceExhausted,
                                                           kNavigationDomain,
                                                           code(NavigationError::Limit),
                                                           "a grid's search could not be made")
                                                  .error()};
    }
    return std::unique_ptr<Grid>{new Grid{std::move(state)}};
}

result::Result<GridPath> Grid::path(GridCell from, GridCell to, GridMoves moves) {
    State& state = *state_;
    const auto kInside = [&state](GridCell cell) {
        return cell.column >= 0 && cell.row >= 0 && cell.column < state.grid.width && cell.row < state.grid.height;
    };
    if (!kInside(from) || !kInside(to)) {
        return invalid("a grid path is between two of its cells");
    }
    state.grid.moves = moves == GridMoves::Four ? mnav_gridMovesFour : mnav_gridMovesEight;
    mnavGridPath found{};
    const mnavResult kFound = mnavQuery_FindGridPath(state.query,
                                                     &state.grid,
                                                     mnavCell{.x = from.column, .y = from.row},
                                                     mnavCell{.x = to.column, .y = to.row},
                                                     &state.filter,
                                                     &found);
    if (kFound != mnav_success) {
        return std::unexpected<result::Error>{
            invalid("a grid path was refused").error().withContext("outcome", std::to_string(kFound))};
    }
    // Maul Nav says a path from a closed cell and one that cannot reach the
    // end alike; the first goes nowhere, the second as near as it can.
    const bool kClosed = state.areas[(static_cast<std::size_t>(from.row) * static_cast<std::size_t>(state.grid.width)) +
                                     static_cast<std::size_t>(from.column)] == mnav_areaNone;
    GridPath made{.end = found.end == mnav_pathFound ? PathEnd::Reached
                         : kClosed                   ? PathEnd::OffMesh
                                                     : PathEnd::Partial,
                  .cells = {},
                  .cost = found.cost,
                  .length = found.length};
    made.cells.reserve(static_cast<std::size_t>(found.cellCount));
    for (std::int32_t at = 0; at < found.cellCount; ++at) {
        made.cells.push_back(GridCell{.column = found.cells[at].x, .row = found.cells[at].y});
    }
    return made;
}

std::int32_t Grid::columns() const noexcept {
    return state_->grid.width;
}

std::int32_t Grid::rows() const noexcept {
    return state_->grid.height;
}

} // namespace rawframe::navigation
