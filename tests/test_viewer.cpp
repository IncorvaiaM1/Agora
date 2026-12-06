// Viewer core: how book snapshots become heatmap columns. No OpenGL needed.
#include "agora/viewer/depth_history.hpp"

#include "doctest/doctest.h"

#include <cmath>
#include <stdexcept>
#include <vector>

using agora::net::DepthLevel;
using agora::viewer::DepthHistory;
using agora::viewer::SyntheticBook;

namespace
{

/// Bid (channel 0) or ask (channel 1) value of one cell.
float cell(const DepthHistory& history, std::size_t column, std::size_t row, std::size_t channel)
{
    return history.column(column)[2 * row + channel];
}

} // namespace

TEST_CASE("depth history: the first snapshot centres the grid and fills the right cells")
{
    DepthHistory history(4, 100);
    CHECK_THROWS_AS(DepthHistory(0, 10), std::invalid_argument);
    CHECK_THROWS_AS(DepthHistory(10, 10, 0), std::invalid_argument);

    const std::vector<DepthLevel> bids{{999, 5}, {997, 2}};
    const std::vector<DepthLevel> asks{{1001, 3}};
    history.push(bids, asks);

    // Mid 1000 lands in the middle row, 50.
    CHECK(history.basePrice() == 950);
    CHECK(history.rowOf(1000) == doctest::Approx(50.0));
    CHECK(history.pushed() == 1);
    CHECK(history.newestColumn() == 0);
    CHECK(history.midRow(0) == doctest::Approx(50.0));

    // Quantities are stored as log(1 + q), bids in channel 0, asks in channel 1.
    CHECK(cell(history, 0, 49, 0) == doctest::Approx(std::log1p(5.0f)));
    CHECK(cell(history, 0, 47, 0) == doctest::Approx(std::log1p(2.0f)));
    CHECK(cell(history, 0, 51, 1) == doctest::Approx(std::log1p(3.0f)));
    CHECK(cell(history, 0, 49, 1) == 0.0f);
    CHECK(cell(history, 0, 50, 0) == 0.0f);
    CHECK(history.maxValue() == doctest::Approx(std::log1p(5.0f)));
    CHECK(history.lastBids().size() == 2);
}

TEST_CASE("depth history: ring buffer, fixed price base, out-of-range levels and one-sided books")
{
    DepthHistory history(3, 20);
    history.push({{100, 1}}, {{102, 1}}); // base = 101 - 10 = 91
    REQUIRE(history.basePrice() == 91);

    // The base never moves, so a later price keeps its row.
    history.push({{95, 4}, {50, 9}}, {{130, 9}}); // 50 and 130 are off the grid
    CHECK(cell(history, 1, 4, 0) == doctest::Approx(std::log1p(4.0f)));
    float total = 0.0f;
    for (std::size_t i = 0; i < 40; ++i)
    {
        total += history.column(1)[i];
    }
    CHECK(total == doctest::Approx(std::log1p(4.0f))); // nothing else was written

    // One side empty: no mid for that column.
    history.push({{99, 1}}, {});
    CHECK(history.midRow(2) < 0.0f);

    // A fourth snapshot overwrites the oldest column, cleanly.
    history.push({{93, 7}}, {{110, 7}});
    CHECK(history.pushed() == 4);
    CHECK(history.newestColumn() == 0);
    CHECK(cell(history, 0, 9, 0) == 0.0f); // the first snapshot's bid at 100 is gone
    CHECK(cell(history, 0, 2, 0) == doctest::Approx(std::log1p(7.0f)));
    CHECK(history.midRow(0) == doctest::Approx(history.rowOf(101) + 0.5));
}

TEST_CASE("depth history: empty snapshots before the first order do not fix the grid")
{
    // A live session starts with an empty book; the grid must centre on the first real price.
    DepthHistory history(5, 100);
    history.push({}, {});
    history.push({}, {});
    history.push({{9999, 4}}, {{10001, 2}});
    CHECK(history.basePrice() == 10000 - 50);
    CHECK(history.midRow(2) == doctest::Approx(50.0));
    CHECK(cell(history, 2, 49, 0) == doctest::Approx(std::log1p(4.0f)));
    CHECK(history.midRow(0) < 0.0f); // the empty columns stay empty
}

TEST_CASE("depth history: several prices per row are summed before the logarithm")
{
    DepthHistory history(2, 10, 5); // 5 ticks per row
    history.push({{1000, 2}, {999, 3}, {996, 4}}, {{1005, 1}});
    // Base = mid 1002 - 5 rows * 5 ticks = 977. Row 3 covers 992..996, row 4 covers 997..1001.
    CHECK(history.basePrice() == 977);
    CHECK(cell(history, 0, 4, 0) == doctest::Approx(std::log1p(2.0f + 3.0f))); // 1000 and 999 share a row
    CHECK(cell(history, 0, 3, 0) == doctest::Approx(std::log1p(4.0f)));        // 996
}

TEST_CASE("synthetic book: exact size, ordered, never crossed, deterministic")
{
    SyntheticBook first(250, 7);
    SyntheticBook second(250, 7);
    for (int i = 0; i < 20; ++i)
    {
        first.step();
        second.step();
    }
    REQUIRE(first.bids().size() == 250);
    REQUIRE(first.asks().size() == 250);
    CHECK(first.bids().front().price < first.asks().front().price);
    for (std::size_t i = 1; i < 250; ++i)
    {
        CHECK(first.bids()[i].price == first.bids()[i - 1].price - 1); // best first, one tick apart
        CHECK(first.asks()[i].price == first.asks()[i - 1].price + 1);
        CHECK(first.bids()[i].quantity > 0);
    }
    CHECK(first.bids().front().price == second.bids().front().price);
    CHECK(first.asks().back().quantity == second.asks().back().quantity);
}
