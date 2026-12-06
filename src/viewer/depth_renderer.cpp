/**
 * @file depth_renderer.cpp
 * @brief OpenGL implementation of DepthRenderer.
 */
#include "agora/viewer/depth_renderer.hpp"

#include <GL/glew.h>

#include <algorithm>
#include <stdexcept>
#include <string>

namespace agora::viewer
{
namespace
{

// Colours from the project's chart palette, dark-mode steps (the viewer has a dark background).
constexpr float kBackground[3] = {0.102f, 0.102f, 0.098f}; // #1a1a19
constexpr float kBidColour[3] = {0.224f, 0.529f, 0.898f};  // #3987e5
constexpr float kAskColour[3] = {0.851f, 0.349f, 0.149f};  // #d95926
constexpr float kMidColour[3] = {0.941f, 0.937f, 0.925f};  // #f0efec

/// Share of the window width used by the heatmap; the depth ladder gets the rest.
constexpr float kHeatmapShare = 0.8f;

/// Gap between the heatmap and the ladder, in pixels.
constexpr int kGapPixels = 6;

// --- shaders -----------------------------------------------------------------

/// Full-window quad; the fragment shader does all the work.
constexpr const char* kQuadVertex = R"(#version 330 core
layout(location = 0) in vec2 position;
out vec2 uv;
void main()
{
    uv = position * 0.5 + 0.5;
    gl_Position = vec4(position, 0.0, 1.0);
}
)";

/// Samples the ring-buffer texture: x scrolls by `oldest`, y maps the visible rows.
constexpr const char* kHeatFragment = R"(#version 330 core
in vec2 uv;
out vec4 colour;
uniform sampler2D grid;
uniform float oldest;   // texture x of the oldest column
uniform float rowLow;
uniform float rowHigh;
uniform float rows;
uniform float scale;    // 1 / largest cell value
uniform vec3 background;
uniform vec3 bidColour;
uniform vec3 askColour;
void main()
{
    float row = mix(rowLow, rowHigh, uv.y);
    if (row < 0.0 || row >= rows)
    {
        colour = vec4(background, 1.0);
        return;
    }
    vec2 cell = texture(grid, vec2(fract(oldest + uv.x), row / rows)).rg * scale;
    // A gentle curve lifts thin levels so they stay visible next to thick ones.
    vec2 strength = pow(clamp(cell, 0.0, 1.0), vec2(0.7));
    vec3 c = mix(background, bidColour, strength.r);
    c = mix(c, askColour, strength.g);
    colour = vec4(c, 1.0);
}
)";

/// Mid-price line: x from the vertex index, y from the row stored per vertex.
constexpr const char* kLineVertex = R"(#version 330 core
layout(location = 0) in float midRow;
uniform float count;
uniform float rowLow;
uniform float rowHigh;
void main()
{
    float x = float(gl_VertexID) / max(count - 1.0, 1.0) * 2.0 - 1.0;
    float y = (midRow - rowLow) / (rowHigh - rowLow) * 2.0 - 1.0;
    gl_Position = vec4(x, y, 0.0, 1.0);
}
)";

constexpr const char* kSolidFragment = R"(#version 330 core
out vec4 colour;
uniform vec3 solid;
void main()
{
    colour = vec4(solid, 1.0);
}
)";

/// Ladder bar: one instance per level. instance = (y0, y1, length, side).
constexpr const char* kBarVertex = R"(#version 330 core
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 bar;
flat out float side;
void main()
{
    side = bar.w;
    float x = -1.0 + 2.0 * bar.z * corner.x;
    float y = mix(bar.x, bar.y, corner.y);
    gl_Position = vec4(x, y, 0.0, 1.0);
}
)";

constexpr const char* kBarFragment = R"(#version 330 core
flat in float side;
out vec4 colour;
uniform vec3 bidColour;
uniform vec3 askColour;
void main()
{
    colour = vec4(side < 0.5 ? bidColour : askColour, 1.0);
}
)";

// --- helpers -------------------------------------------------------------------

GLuint compile(GLenum type, const char* source)
{
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE)
    {
        char log[2048] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        glDeleteShader(shader);
        throw std::runtime_error(std::string("shader compile failed: ") + log);
    }
    return shader;
}

GLuint link(const char* vertexSource, const char* fragmentSource)
{
    const GLuint vertex = compile(GL_VERTEX_SHADER, vertexSource);
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragmentSource);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE)
    {
        char log[2048] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        glDeleteProgram(program);
        throw std::runtime_error(std::string("shader link failed: ") + log);
    }
    return program;
}

void setColour(GLuint program, const char* name, const float rgb[3])
{
    glUniform3f(glGetUniformLocation(program, name), rgb[0], rgb[1], rgb[2]);
}

} // namespace

DepthRenderer::DepthRenderer(const DepthHistory& history) : m_history(history)
{
    GLint maxTexture = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexture);
    if (static_cast<std::size_t>(maxTexture) < std::max(history.rows(), history.columns()))
    {
        throw std::runtime_error("DepthHistory is larger than this GPU's maximum texture size (" +
                                 std::to_string(maxTexture) + ")");
    }

    m_heatProgram = link(kQuadVertex, kHeatFragment);
    m_lineProgram = link(kLineVertex, kSolidFragment);
    m_barProgram = link(kBarVertex, kBarFragment);

    // Heatmap texture: columns x rows, two float channels (bid, ask). REPEAT on x
    // makes the ring-buffer scroll a plain texture-coordinate offset.
    glGenTextures(1, &m_texture);
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32F, static_cast<GLsizei>(history.columns()),
                 static_cast<GLsizei>(history.rows()), 0, GL_RG, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Start empty, so columns not yet written draw as background.
    const std::vector<float> zeros(history.rows() * 2, 0.0f);
    for (std::size_t x = 0; x < history.columns(); ++x)
    {
        glTexSubImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(x), 0, 1, static_cast<GLsizei>(history.rows()), GL_RG,
                        GL_FLOAT, zeros.data());
    }

    // Unit quad (two triangles as a strip), shared by the heatmap and the bars.
    const float quad[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    glGenVertexArrays(1, &m_quadArray);
    glBindVertexArray(m_quadArray);
    glGenBuffers(1, &m_quadBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, m_quadBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);

    // Mid line: one float per column, rewritten every frame.
    glGenVertexArrays(1, &m_lineArray);
    glBindVertexArray(m_lineArray);
    glGenBuffers(1, &m_lineBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, m_lineBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(history.columns() * sizeof(float)), nullptr,
                 GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, nullptr);

    // Bars: a 0..1 unit square for the corners, plus one vec4 per instance.
    const float corners[] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    GLuint cornerBuffer = 0;
    glGenVertexArrays(1, &m_barArray);
    glBindVertexArray(m_barArray);
    glGenBuffers(1, &cornerBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, cornerBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glGenBuffers(1, &m_barInstances);
    glBindBuffer(GL_ARRAY_BUFFER, m_barInstances);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
    glVertexAttribDivisor(1, 1);
    glBindVertexArray(0);
    // The VAO keeps the corner buffer alive; drop our name for it.
    glDeleteBuffers(1, &cornerBuffer);
}

DepthRenderer::~DepthRenderer()
{
    glDeleteBuffers(1, &m_barInstances);
    glDeleteVertexArrays(1, &m_barArray);
    glDeleteBuffers(1, &m_lineBuffer);
    glDeleteVertexArrays(1, &m_lineArray);
    glDeleteBuffers(1, &m_quadBuffer);
    glDeleteVertexArrays(1, &m_quadArray);
    glDeleteTextures(1, &m_texture);
    glDeleteProgram(m_barProgram);
    glDeleteProgram(m_lineProgram);
    glDeleteProgram(m_heatProgram);
}

void DepthRenderer::upload()
{
    const std::size_t pushed = m_history.pushed();
    const std::size_t columns = m_history.columns();
    // Only the newest `columns` snapshots still exist; older ones were overwritten.
    const std::size_t first = pushed > m_uploaded + columns ? pushed - columns : m_uploaded;
    glBindTexture(GL_TEXTURE_2D, m_texture);
    for (std::size_t n = first; n < pushed; ++n)
    {
        const std::size_t index = n % columns;
        glTexSubImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(index), 0, 1, static_cast<GLsizei>(m_history.rows()),
                        GL_RG, GL_FLOAT, m_history.column(index));
    }
    m_uploaded = pushed;
}

void DepthRenderer::draw(int width, int height, double rowLow, double rowHigh)
{
    const int heatWidth = static_cast<int>(static_cast<float>(width) * kHeatmapShare);
    glDisable(GL_DEPTH_TEST);
    glViewport(0, 0, width, height);
    glClearColor(kBackground[0], kBackground[1], kBackground[2], 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    const std::size_t columns = m_history.columns();
    const std::size_t pushed = m_history.pushed();
    if (pushed == 0)
    {
        m_barsDrawn = 0;
        return;
    }
    const std::size_t oldest = pushed >= columns ? pushed % columns : 0;
    const auto low = static_cast<float>(rowLow);
    const auto high = static_cast<float>(rowHigh);

    // Heatmap.
    glViewport(0, 0, heatWidth, height);
    glUseProgram(m_heatProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glUniform1i(glGetUniformLocation(m_heatProgram, "grid"), 0);
    glUniform1f(glGetUniformLocation(m_heatProgram, "oldest"),
                static_cast<float>(oldest) / static_cast<float>(columns));
    glUniform1f(glGetUniformLocation(m_heatProgram, "rowLow"), low);
    glUniform1f(glGetUniformLocation(m_heatProgram, "rowHigh"), high);
    glUniform1f(glGetUniformLocation(m_heatProgram, "rows"), static_cast<float>(m_history.rows()));
    glUniform1f(glGetUniformLocation(m_heatProgram, "scale"),
                m_history.maxValue() > 0.0f ? 1.0f / m_history.maxValue() : 0.0f);
    setColour(m_heatProgram, "background", kBackground);
    setColour(m_heatProgram, "bidColour", kBidColour);
    setColour(m_heatProgram, "askColour", kAskColour);
    glBindVertexArray(m_quadArray);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    // Mid-price line over the heatmap, oldest column first. Columns with no mid
    // (one side empty) repeat the previous value so the line has no gaps.
    m_lineScratch.resize(columns);
    float last = -1.0f;
    for (std::size_t i = 0; i < columns; ++i)
    {
        const float mid = m_history.midRow((oldest + i) % columns);
        if (mid >= 0.0f)
        {
            last = mid;
        }
        m_lineScratch[i] = last;
    }
    // Until the ring has filled, only columns 0..pushed-1 exist (filled left to
    // right); after that every column does. Skip leading columns with no mid yet.
    const std::size_t lineEnd = std::min(pushed, columns);
    std::size_t firstValid = 0;
    while (firstValid < lineEnd && m_lineScratch[firstValid] < 0.0f)
    {
        ++firstValid;
    }
    if (lineEnd > firstValid + 1)
    {
        glUseProgram(m_lineProgram);
        glUniform1f(glGetUniformLocation(m_lineProgram, "count"), static_cast<float>(columns));
        glUniform1f(glGetUniformLocation(m_lineProgram, "rowLow"), low);
        glUniform1f(glGetUniformLocation(m_lineProgram, "rowHigh"), high);
        setColour(m_lineProgram, "solid", kMidColour);
        glBindVertexArray(m_lineArray);
        glBindBuffer(GL_ARRAY_BUFFER, m_lineBuffer);
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(columns * sizeof(float)), m_lineScratch.data());
        glDrawArrays(GL_LINE_STRIP, static_cast<GLint>(firstValid), static_cast<GLsizei>(lineEnd - firstValid));
    }

    // Depth ladder in the right-hand strip.
    glViewport(heatWidth + kGapPixels, 0, std::max(width - heatWidth - kGapPixels, 1), height);
    drawLadder(rowLow, rowHigh);
    glBindVertexArray(0);
}

void DepthRenderer::drawLadder(double rowLow, double rowHigh)
{
    const std::vector<net::DepthLevel>& bids = m_history.lastBids();
    const std::vector<net::DepthLevel>& asks = m_history.lastAsks();
    Quantity largest = 1;
    for (const auto* side : {&bids, &asks})
    {
        for (const net::DepthLevel& level : *side)
        {
            largest = std::max(largest, level.quantity);
        }
    }

    // One bar per level, as tall as one price tick, at the heatmap's price scale.
    const double tickRows = 1.0 / static_cast<double>(m_history.priceStep());
    const double span = rowHigh - rowLow;
    m_barScratch.clear();
    m_barScratch.reserve(4 * (bids.size() + asks.size()));
    const auto addBars = [&](const std::vector<net::DepthLevel>& levels, float side)
    {
        for (const net::DepthLevel& level : levels)
        {
            const double row = m_history.rowOf(level.price);
            const double y0 = (row - rowLow) / span * 2.0 - 1.0;
            const double y1 = (row + tickRows - rowLow) / span * 2.0 - 1.0;
            m_barScratch.push_back(static_cast<float>(y0));
            m_barScratch.push_back(static_cast<float>(y1));
            m_barScratch.push_back(static_cast<float>(level.quantity) / static_cast<float>(largest));
            m_barScratch.push_back(side);
        }
    };
    addBars(bids, 0.0f);
    addBars(asks, 1.0f);
    m_barsDrawn = bids.size() + asks.size();
    if (m_barsDrawn == 0)
    {
        return;
    }

    glUseProgram(m_barProgram);
    setColour(m_barProgram, "bidColour", kBidColour);
    setColour(m_barProgram, "askColour", kAskColour);
    glBindVertexArray(m_barArray);
    glBindBuffer(GL_ARRAY_BUFFER, m_barInstances);
    // Re-specify the whole buffer each frame ("orphaning"), so the driver never
    // has to wait for the previous frame's draw to finish with the old contents.
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_barScratch.size() * sizeof(float)), m_barScratch.data(),
                 GL_STREAM_DRAW);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(m_barsDrawn));
}

} // namespace agora::viewer
