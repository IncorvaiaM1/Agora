/**
 * @file depth_history.cpp
 * @brief Implementation of DepthHistory and SyntheticBook.
 */
#include "agora/viewer/depth_history.hpp"

#include "agora/core/rng.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace agora::viewer
{

DepthHistory::DepthHistory(std::size_t columns, std::size_t rows, Price priceStep)
    : m_columns(columns), m_rows(rows), m_priceStep(priceStep)
{
    if (columns == 0 || rows == 0 || priceStep <= 0)
    {
        throw std::invalid_argument("DepthHistory: sizes must be positive");
    }
    m_cells.assign(columns * rows * 2, 0.0f);
    m_midRows.assign(columns, -1.0f);
}

double DepthHistory::rowOf(Price price) const noexcept
{
    return static_cast<double>(price - m_basePrice) / static_cast<double>(m_priceStep);
}

void DepthHistory::push(const std::vector<net::DepthLevel>& bids, const std::vector<net::DepthLevel>& asks)
{
    if (!m_hasBase && (!bids.empty() || !asks.empty()))
    {
        // Centre the grid on the first price seen, so the market starts mid-screen.
        // Snapshots of an empty book (the first ticks of a session) carry no price,
        // so the grid waits for one that does.
        Price centre = 0;
        if (!bids.empty() && !asks.empty())
        {
            centre = (bids.front().price + asks.front().price) / 2;
        }
        else if (!bids.empty())
        {
            centre = bids.front().price;
        }
        else if (!asks.empty())
        {
            centre = asks.front().price;
        }
        m_basePrice = centre - static_cast<Price>(m_rows / 2) * m_priceStep;
        m_hasBase = true;
    }

    const std::size_t index = m_pushed % m_columns;
    float* cells = &m_cells[index * 2 * m_rows];
    std::fill(cells, cells + 2 * m_rows, 0.0f);

    // Sum quantities per row first (several prices share a row when priceStep > 1),
    // then take the logarithm of the total.
    const auto accumulate = [&](const std::vector<net::DepthLevel>& levels, std::size_t channel)
    {
        for (const net::DepthLevel& level : levels)
        {
            const Price offset = level.price - m_basePrice;
            if (offset < 0 || level.quantity <= 0)
            {
                continue;
            }
            const auto row = static_cast<std::size_t>(offset / m_priceStep);
            if (row < m_rows)
            {
                cells[2 * row + channel] += static_cast<float>(level.quantity);
            }
        }
    };
    accumulate(bids, 0);
    accumulate(asks, 1);
    for (std::size_t i = 0; i < 2 * m_rows; ++i)
    {
        if (cells[i] > 0.0f)
        {
            cells[i] = std::log1p(cells[i]);
            m_maxValue = std::max(m_maxValue, cells[i]);
        }
    }

    m_midRows[index] = -1.0f;
    if (!bids.empty() && !asks.empty())
    {
        const double mid = 0.5 * static_cast<double>(bids.front().price + asks.front().price);
        m_midRows[index] = static_cast<float>((mid - static_cast<double>(m_basePrice)) / static_cast<double>(m_priceStep));
    }
    m_lastBids = bids;
    m_lastAsks = asks;
    ++m_pushed;
}

SyntheticBook::SyntheticBook(std::size_t levels, std::uint64_t seed, Price mid)
    : m_state(seed), m_mid(mid), m_bids(levels), m_asks(levels)
{
    step();
}

void SyntheticBook::step()
{
    Rng rng(m_state++);
    m_mid += rng.between(-1, 1);
    for (std::size_t i = 0; i < m_bids.size(); ++i)
    {
        const auto distance = static_cast<Price>(i);
        // Best price first; one tick apart; thinner far from the mid, like a real book.
        m_bids[i] = net::DepthLevel{m_mid - 1 - distance, rng.between(1, 50) + 200 / (distance + 4)};
        m_asks[i] = net::DepthLevel{m_mid + 1 + distance, rng.between(1, 50) + 200 / (distance + 4)};
    }
}

} // namespace agora::viewer
