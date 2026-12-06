/**
 * @file depth_history.hpp
 * @brief DepthHistory: the order book over time, as the grid the depth heatmap draws.
 *
 * Plain C++ with no OpenGL, so it is unit tested and builds everywhere.
 */
#pragma once

#include "agora/core/types.hpp"
#include "agora/net/protocol.hpp"

#include <cstddef>
#include <vector>

namespace agora::viewer
{

/**
 * @brief A ring buffer of book snapshots, each binned into a column of price rows.
 *
 * The grid is `columns` wide (one column per snapshot, oldest overwritten
 * first) and `rows` tall. Row r covers prices
 * [basePrice + r * priceStep, basePrice + (r + 1) * priceStep). The base is
 * fixed by the first snapshot that has any level, which lands in the middle
 * row, so a row always means the same price and old columns never need
 * redrawing.
 *
 * Each cell holds two values, the resting bid and ask quantity in that price
 * range, stored as log(1 + quantity) so one very large order does not wash
 * out the rest of the picture. Cells are interleaved (bid, ask) per row, which
 * is exactly the layout of a two-channel texture column.
 */
class DepthHistory
{
  public:
    /// @param priceStep Price ticks per row (>= 1). @throws std::invalid_argument on a zero size.
    DepthHistory(std::size_t columns, std::size_t rows, Price priceStep = 1);

    /// Adds one snapshot as the newest column. Levels outside the grid's price range are dropped.
    void push(const std::vector<net::DepthLevel>& bids, const std::vector<net::DepthLevel>& asks);

    std::size_t columns() const noexcept { return m_columns; }
    std::size_t rows() const noexcept { return m_rows; }
    Price priceStep() const noexcept { return m_priceStep; }

    /// Snapshots pushed so far (can exceed columns()).
    std::size_t pushed() const noexcept { return m_pushed; }

    /// Ring index of the newest column. @pre pushed() > 0.
    std::size_t newestColumn() const noexcept { return (m_pushed - 1) % m_columns; }

    /// The 2 * rows() values (bid, ask, bid, ask, ...) of one column, bottom row first.
    const float* column(std::size_t index) const noexcept { return &m_cells[index * 2 * m_rows]; }

    /// Mid price of each column as a fractional row, or a negative value if one side was empty.
    float midRow(std::size_t index) const noexcept { return m_midRows[index]; }

    /// Largest cell value ever written; the renderer scales colours by it.
    float maxValue() const noexcept { return m_maxValue; }

    /// Row of a price (fractional; may lie outside [0, rows)). @pre pushed() > 0.
    double rowOf(Price price) const noexcept;

    /// Lowest price of row 0. @pre pushed() > 0.
    Price basePrice() const noexcept { return m_basePrice; }

    /// The levels of the most recent snapshot, for the depth ladder.
    const std::vector<net::DepthLevel>& lastBids() const noexcept { return m_lastBids; }
    const std::vector<net::DepthLevel>& lastAsks() const noexcept { return m_lastAsks; }

  private:
    std::size_t m_columns;
    std::size_t m_rows;
    Price m_priceStep;
    Price m_basePrice = 0;
    bool m_hasBase = false; ///< Set by the first snapshot that has any level.
    std::size_t m_pushed = 0;
    float m_maxValue = 0.0f;
    std::vector<float> m_cells;   ///< columns x rows x 2, column-major.
    std::vector<float> m_midRows; ///< One per column.
    std::vector<net::DepthLevel> m_lastBids;
    std::vector<net::DepthLevel> m_lastAsks;
};

/**
 * @brief Generates synthetic books for the frame-rate benchmark (result 5).
 *
 * The live book of an Agora market holds a few dozen levels per side, too few
 * to see how drawing cost grows with depth, so the benchmark feeds the
 * renderer books of an exact size instead: `levels` levels per side, one tick
 * apart, around a mid price that random-walks, with random quantities.
 * Deterministic for a given seed.
 */
class SyntheticBook
{
  public:
    SyntheticBook(std::size_t levels, std::uint64_t seed, Price mid = 10'000);

    /// Moves the mid by one random step and redraws every quantity.
    void step();

    const std::vector<net::DepthLevel>& bids() const noexcept { return m_bids; }
    const std::vector<net::DepthLevel>& asks() const noexcept { return m_asks; }

  private:
    std::uint64_t m_state;
    Price m_mid;
    std::vector<net::DepthLevel> m_bids;
    std::vector<net::DepthLevel> m_asks;
};

} // namespace agora::viewer
