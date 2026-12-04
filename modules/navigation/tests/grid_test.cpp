// Grid paths: round a wall through its gap on eight neighbours or four,
// round the dear cells where that is cheaper, from a closed cell nowhere,
// toward an end walled off short of it, and what is not a grid refused.

#include "rawframe/navigation/errors.h"
#include "rawframe/navigation/grid.h"
#include "rawframe/test/test.h"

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
