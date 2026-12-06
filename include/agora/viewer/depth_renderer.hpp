/**
 * @file depth_renderer.hpp
 * @brief DepthRenderer: draws a DepthHistory with OpenGL 3.3.
 *
 * No OpenGL types appear here (handles are plain unsigned ints), so the
 * header can be included before the GL loader. A current OpenGL 3.3 core
 * context is required for every call, including construction and destruction.
 */
#pragma once

#include "agora/viewer/depth_history.hpp"

#include <cstddef>
#include <vector>

namespace agora::viewer
{

/**
 * @brief Draws the depth heatmap, the mid-price line and the current depth ladder.
 *
 * Layout of the window: the left part is the heatmap, time running left to
 * right with the newest snapshot at the right edge, price running up; each
 * cell is blue where bids rest and orange where asks rest, brighter for more
 * quantity. The mid price is a light line over it. The right strip is the
 * current book as horizontal bars, one per level, length proportional to
 * quantity, at the same price scale as the heatmap.
 *
 * The heatmap lives on the GPU as a two-channel float texture, one texel
 * column per snapshot, used as a ring buffer: each new snapshot uploads one
 * column (rows x 2 floats), and the scroll is done by offsetting the texture
 * coordinate in the shader, so nothing old is ever re-sent.
 */
class DepthRenderer
{
  public:
    /// Creates the shaders, buffers and the texture for @p history. @throws std::runtime_error.
    explicit DepthRenderer(const DepthHistory& history);
    ~DepthRenderer();

    DepthRenderer(const DepthRenderer&) = delete;
    DepthRenderer& operator=(const DepthRenderer&) = delete;

    /// Sends the columns pushed since the last call to the GPU.
    void upload();

    /**
     * @brief Draws one frame.
     * @param width, height Framebuffer size in pixels.
     * @param rowLow, rowHigh Price rows shown at the bottom and top edge (fractional).
     */
    void draw(int width, int height, double rowLow, double rowHigh);

    /// Number of depth ladder bars in the last frame (both sides).
    std::size_t barsDrawn() const noexcept { return m_barsDrawn; }

  private:
    void drawLadder(double rowLow, double rowHigh);

    const DepthHistory& m_history;
    std::size_t m_uploaded = 0; ///< Snapshots already on the GPU.

    unsigned int m_heatProgram = 0;
    unsigned int m_lineProgram = 0;
    unsigned int m_barProgram = 0;
    unsigned int m_texture = 0;
    unsigned int m_quadArray = 0;
    unsigned int m_quadBuffer = 0;
    unsigned int m_lineArray = 0;
    unsigned int m_lineBuffer = 0;
    unsigned int m_barArray = 0;
    unsigned int m_barInstances = 0;

    std::vector<float> m_lineScratch;
    std::vector<float> m_barScratch;
    std::size_t m_barsDrawn = 0;
};

} // namespace agora::viewer
