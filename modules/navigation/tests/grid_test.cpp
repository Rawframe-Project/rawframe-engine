// Grid paths: round a wall through its gap on eight neighbours or four,
// round the dear cells where that is cheaper, from a closed cell nowhere,
// toward an end walled off short of it, and what is not a grid refused.

#include "rawframe/navigation/errors.h"
#include "rawframe/navigation/grid.h"
#include "rawframe/test/test.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::navigation;

namespace {

/// A grid drawn as rows of characters: `.` costs one, `#` is closed, a
/// digit costs that much.
std::unique_ptr<Grid> grid(std::initializer_list<std::string_view> rows) {
    GridSettings settings{.columns = static_cast<std::int32_t>(rows.begin()->size()),
                          .rows = static_cast<std::int32_t>(rows.size()),
                          .cellSize = 1,
                          .costs = {}};
    for (const std::string_view kRow : rows) {
        for (const char kCell : kRow) {
            settings.costs.push_back(kCell == '#' ? 0.0 : kCell == '.' ? 1.0 : static_cast<double>(kCell - '0'));
        }
    }
    auto made = Grid::create(settings);
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? std::move(*made) : nullptr;
}

bool refused(const GridSettings& settings) {
    const auto kMade = Grid::create(settings);
    return !kMade.has_value() && kMade.error().code() == code(NavigationError::Invalid);
}

} // namespace

RAWFRAME_TEST(AGridPathGoesRoundAWallThroughItsGap) {
    const std::unique_ptr<Grid> kWalled = grid({
        "..#..",
        "..#..",
        "..#..",
        ".....",
    });
    const auto kEight = kWalled->path({0, 0}, {4, 0}, GridMoves::Eight);
    RAWFRAME_EXPECT(kEight.has_value() && kEight->end == PathEnd::Reached &&
                    kEight->cells.front() == (GridCell{0, 0}) && kEight->cells.back() == (GridCell{4, 0}));
    // Through the gap in the bottom row, never cutting the wall's foot.
    bool low = false;
    for (const GridCell& kTurn : kEight.has_value() ? kEight->cells : std::vector<GridCell>{}) {
        low = low || kTurn.row == 3;
    }
    RAWFRAME_EXPECT(low);
    // On four, every leg runs along a row or a column, and costs more.
    const auto kFour = kWalled->path({0, 0}, {4, 0}, GridMoves::Four);
    RAWFRAME_EXPECT(kFour.has_value() && kFour->end == PathEnd::Reached && kFour->cells.back() == (GridCell{4, 0}));
    bool square = kFour.has_value();
    for (std::size_t at = 1; kFour.has_value() && at < kFour->cells.size(); ++at) {
        square = square && (kFour->cells[at].row == kFour->cells[at - 1].row ||
                            kFour->cells[at].column == kFour->cells[at - 1].column);
    }
    RAWFRAME_EXPECT(square && kFour->cost == 10 && kEight->cost < kFour->cost);
    // The same grid and ends give the same path again.
    const auto kAgain = kWalled->path({0, 0}, {4, 0}, GridMoves::Eight);
    RAWFRAME_EXPECT(kAgain.has_value() && kAgain->cells == kEight->cells && kAgain->cost == kEight->cost);
}

RAWFRAME_TEST(AGridPathGoesRoundDearCellsWhereThatIsCheaper) {
    // Open ground: straight across, four meters at one a meter.
    const std::unique_ptr<Grid> kOpen = grid({
        ".....",
        ".....",
        ".....",
    });
    const auto kStraight = kOpen->path({0, 1}, {4, 1}, GridMoves::Four);
    RAWFRAME_EXPECT(kStraight.has_value() && kStraight->cells.size() == 2 && kStraight->cost == 4 &&
                    kStraight->length == 4);
    // Mud costing nine a meter across the middle row, 28 straight through:
    // round it above or below, six meters at one.
    const std::unique_ptr<Grid> kMud = grid({
        ".....",
        ".999.",
        ".....",
    });
    const auto kRound = kMud->path({0, 1}, {4, 1}, GridMoves::Four);
    RAWFRAME_EXPECT(kRound.has_value() && kRound->end == PathEnd::Reached && kRound->cost == 6 && kRound->length == 6);
}

RAWFRAME_TEST(AGridPathFromAClosedCellIsNoneAndOneWalledOffFallsShort) {
    const std::unique_ptr<Grid> kPen = grid({
        "...#.",
        "...#.",
        "...#.",
    });
    const auto kFromWall = kPen->path({3, 0}, {0, 0}, GridMoves::Eight);
    RAWFRAME_EXPECT(kFromWall.has_value() && kFromWall->end == PathEnd::OffMesh);
    const auto kPenned = kPen->path({0, 1}, {4, 1}, GridMoves::Eight);
    // Short of the end, at the cell nearest it the way reaches.
    RAWFRAME_EXPECT(kPenned.has_value() && kPenned->end == PathEnd::Partial && !kPenned->cells.empty() &&
                    kPenned->cells.front() == (GridCell{0, 1}) && kPenned->cells.back() == (GridCell{2, 1}));
    // A cell outside the grid is refused.
    const auto kOutside = kPen->path({0, 0}, {5, 0}, GridMoves::Eight);
    RAWFRAME_EXPECT(!kOutside.has_value() && kOutside.error().code() == code(NavigationError::Invalid));
}

RAWFRAME_TEST(WhatIsNotAGridIsRefused) {
    RAWFRAME_EXPECT(refused({.columns = 0, .rows = 1, .cellSize = 1, .costs = {}}));
    RAWFRAME_EXPECT(refused({.columns = kMostGridSide + 1, .rows = 1, .cellSize = 1, .costs = {}}));
    RAWFRAME_EXPECT(refused({.columns = 1, .rows = 1, .cellSize = 0, .costs = {1}}));
    RAWFRAME_EXPECT(refused({.columns = 2, .rows = 1, .cellSize = 1, .costs = {1}}));
    RAWFRAME_EXPECT(refused({.columns = 1, .rows = 1, .cellSize = 1, .costs = {-1}}));
    RAWFRAME_EXPECT(refused({.columns = 1, .rows = 1, .cellSize = 1, .costs = {kMostGridCost * 2}}));
    // Sixty-two costs besides one are held; a sixty-third is not.
    GridSettings many{.columns = static_cast<std::int32_t>(kMostGridCosts) + 1, .rows = 1, .cellSize = 1, .costs = {}};
    for (std::size_t at = 0; at < kMostGridCosts; ++at) {
        many.costs.push_back(2.0 + static_cast<double>(at));
    }
    many.costs.push_back(1);
    RAWFRAME_EXPECT(Grid::create(many).has_value());
    many.costs.back() = 100;
    RAWFRAME_EXPECT(refused(many));
}

RAWFRAME_TEST(AGridFlowFieldLeadsEveryCellToItsNearestGoal) {
    // A wall with its gap at the bottom, and dear cells beside it.
    const std::unique_ptr<Grid> kGrid = grid({
        ".....#....",
        ".....#....",
        ".....#....",
        "..99.#....",
        "..99......",
    });
    auto made = GridFlow::create(64);
    RAWFRAME_EXPECT(kGrid != nullptr && made.has_value());
    if (kGrid == nullptr || !made.has_value()) {
        return;
    }
    GridFlow& flow = **made;
    // Not built yet: refused.
    RAWFRAME_EXPECT(!kGrid->flowStep(flow, {.column = 0, .row = 0}).has_value());
    const std::array<GridCell, 1> kCorner = {GridCell{.column = 9, .row = 0}};
    RAWFRAME_EXPECT(kGrid->buildFlow(flow, kCorner, GridMoves::Eight).has_value());
    // From the far corner, cell by cell to the goal, at what the cheapest
    // path costs.
    for (const GridCell kStart : {GridCell{.column = 0, .row = 0}, GridCell{.column = 2, .row = 4}}) {
        const auto kPath = kGrid->path(kStart, kCorner[0], GridMoves::Eight);
        const auto kFirst = kGrid->flowStep(flow, kStart);
        RAWFRAME_EXPECT(kPath.has_value() && kFirst.has_value());
        if (!kPath.has_value() || !kFirst.has_value()) {
            continue;
        }
        RAWFRAME_EXPECT(kFirst->found && !kFirst->arrived && std::abs(kFirst->cost - kPath->cost) < 1e-9);
        GridCell at = kStart;
        bool arrived = false;
        for (int step = 0; step < 50 && !arrived; ++step) {
            const auto kStep = kGrid->flowStep(flow, at);
            if (!kStep.has_value() || !kStep->found) {
                break;
            }
            arrived = kStep->arrived;
            // Each step one cell, never into a closed one.
            RAWFRAME_EXPECT(std::abs(kStep->next.column - at.column) <= 1 && std::abs(kStep->next.row - at.row) <= 1);
            at = kStep->next;
        }
        RAWFRAME_EXPECT(arrived && at == kCorner[0]);
    }
    // From a closed cell, nothing.
    const auto kClosed = kGrid->flowStep(flow, {.column = 5, .row = 0});
    RAWFRAME_EXPECT(kClosed.has_value() && !kClosed->found);
    // Of two goals, the nearer.
    const std::array<GridCell, 2> kTwo = {GridCell{.column = 9, .row = 0}, GridCell{.column = 0, .row = 1}};
    RAWFRAME_EXPECT(kGrid->buildFlow(flow, kTwo, GridMoves::Four).has_value());
    const auto kNear = kGrid->flowStep(flow, {.column = 0, .row = 3});
    RAWFRAME_EXPECT(kNear.has_value() && kNear->found && kNear->cost == 2 &&
                    (kNear->next == GridCell{.column = 0, .row = 2}));
    // Refused: a goal off the grid, a step off it, a field another grid
    // built, one too small, and one of no room.
    const std::array<GridCell, 1> kOff = {GridCell{.column = 10, .row = 0}};
    RAWFRAME_EXPECT(!kGrid->buildFlow(flow, kOff, GridMoves::Eight).has_value());
    RAWFRAME_EXPECT(kGrid->buildFlow(flow, kCorner, GridMoves::Eight).has_value());
    RAWFRAME_EXPECT(!kGrid->flowStep(flow, {.column = -1, .row = 0}).has_value());
    const std::unique_ptr<Grid> kOther = grid({"..", ".."});
    RAWFRAME_EXPECT(kOther != nullptr && !kOther->flowStep(flow, {.column = 0, .row = 0}).has_value());
    auto small = GridFlow::create(8);
    RAWFRAME_EXPECT(small.has_value());
    if (small.has_value()) {
        const auto kCramped = kGrid->buildFlow(**small, kCorner, GridMoves::Eight);
        RAWFRAME_EXPECT(!kCramped.has_value() && kCramped.error().code() == code(NavigationError::Limit));
    }
    const auto kNoRoom = GridFlow::create(0);
    RAWFRAME_EXPECT(!kNoRoom.has_value() && kNoRoom.error().code() == code(NavigationError::Invalid));
}

RAWFRAME_TEST(AGridPathIsBoundedByItsCellsNotItsMeters) {
    // Thirty cells of a hundred meters in a row.
    auto made = Grid::create({.columns = 30, .rows = 1, .cellSize = 100, .costs = std::vector<double>(30, 1.0)});
    RAWFRAME_EXPECT(made.has_value());
    if (made.has_value()) {
        const auto kPath = (*made)->path({.column = 0, .row = 0}, {.column = 29, .row = 0}, GridMoves::Four);
        RAWFRAME_EXPECT(kPath.has_value() && kPath->end == PathEnd::Reached && kPath->length == 2900);
    }
}
