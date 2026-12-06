/**
 * @file viewer_main.cpp
 * @brief agora_viewer: live order book depth viewer (Tier 3), and its frame-rate benchmark (result 5).
 *
 * Live:
 *   agora_viewer [--host H] [--port P] [--rows R] [--columns C] [--view-rows V] [--no-vsync]
 *
 *   Connects to a running exchange as a read-only observer that asks for the
 *   book depth after every tick, and draws it: a heatmap of resting bids
 *   (blue) and asks (orange) over time with the mid price on top, and the
 *   current book as a ladder on the right. A network thread reads the socket
 *   and hands snapshots to the render thread, so drawing never waits on the
 *   network and a slow frame never stalls the exchange. The window title shows
 *   the tick, prices and frame rate. Close the window to quit.
 *
 * Benchmark:
 *   agora_viewer --bench [--levels 10,100,1000] [--seconds S] [--out <file.csv>]
 *                [--width W] [--height H]
 *
 *   No exchange needed. For each book size it feeds the renderer a new
 *   synthetic book every frame with exactly that many levels per side, with
 *   vsync off, and measures frame times. One CSV line per size.
 */
#include "agora/net/client_connection.hpp"
#include "agora/viewer/depth_history.hpp"
#include "agora/viewer/depth_renderer.hpp"

// GLEW must come before any other OpenGL header, including GLFW's.
#include <GL/glew.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

namespace
{

using Clock = std::chrono::steady_clock;
using agora::viewer::DepthHistory;
using agora::viewer::DepthRenderer;

struct Options
{
    bool bench = false;
    std::string host = "127.0.0.1";
    std::uint16_t port = 9000;
    std::size_t rows = 2048;     ///< Price rows kept (live): one tick each.
    std::size_t columns = 900;   ///< Snapshots kept (live).
    double viewRows = 240.0;     ///< Price rows visible at once (live).
    bool vsync = true;
    std::vector<std::size_t> levels{10, 30, 100, 300, 1000, 3000, 10000, 30000, 100000};
    double seconds = 5.0;
    std::string outPath;
    int width = 1280;
    int height = 720;
};

void printUsage()
{
    std::cerr << "usage: agora_viewer [--host H] [--port P] [--rows R] [--columns C] [--view-rows V] [--no-vsync]\n"
                 "       agora_viewer --bench [--levels 10,100,1000] [--seconds S] [--out <file.csv>]\n"
                 "                    [--width W] [--height H]\n";
}

std::vector<std::size_t> parseList(const std::string& text)
{
    std::vector<std::size_t> values;
    std::stringstream stream(text);
    std::string item;
    while (std::getline(stream, item, ','))
    {
        values.push_back(static_cast<std::size_t>(std::llround(std::stod(item))));
    }
    return values;
}

bool parse(int argc, char* argv[], Options& options)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--bench")
        {
            options.bench = true;
        }
        else if (arg == "--host" && hasValue)
        {
            options.host = argv[++i];
        }
        else if (arg == "--port" && hasValue)
        {
            options.port = static_cast<std::uint16_t>(std::stoul(argv[++i]));
        }
        else if (arg == "--rows" && hasValue)
        {
            options.rows = std::stoul(argv[++i]);
        }
        else if (arg == "--columns" && hasValue)
        {
            options.columns = std::stoul(argv[++i]);
        }
        else if (arg == "--view-rows" && hasValue)
        {
            options.viewRows = std::stod(argv[++i]);
        }
        else if (arg == "--no-vsync")
        {
            options.vsync = false;
        }
        else if (arg == "--levels" && hasValue)
        {
            options.levels = parseList(argv[++i]);
        }
        else if (arg == "--seconds" && hasValue)
        {
            options.seconds = std::stod(argv[++i]);
        }
        else if (arg == "--out" && hasValue)
        {
            options.outPath = argv[++i];
        }
        else if (arg == "--width" && hasValue)
        {
            options.width = std::stoi(argv[++i]);
        }
        else if (arg == "--height" && hasValue)
        {
            options.height = std::stoi(argv[++i]);
        }
        else
        {
            return false;
        }
    }
    return options.rows > 0 && options.columns > 0 && options.viewRows > 1.0 && options.seconds > 0.0 &&
           !options.levels.empty() && options.width > 0 && options.height > 0;
}

// ---------------------------------------------------------------------------
// Window: GLFW + GLEW set-up and tear-down in one RAII object
// ---------------------------------------------------------------------------

class Window
{
  public:
    Window(int width, int height, const char* title, bool vsync)
    {
        if (glfwInit() != GLFW_TRUE)
        {
            throw std::runtime_error("glfwInit failed (is a display available? under WSL2 this needs WSLg)");
        }
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE); // required on macOS, harmless elsewhere
        m_window = glfwCreateWindow(width, height, title, nullptr, nullptr);
        if (m_window == nullptr)
        {
            glfwTerminate();
            throw std::runtime_error("could not create an OpenGL 3.3 core window");
        }
        glfwMakeContextCurrent(m_window);
        glfwSwapInterval(vsync ? 1 : 0);

        glewExperimental = GL_TRUE; // core profiles need this with GLEW 2.x
        const GLenum status = glewInit();
        // GLEW 2.2 reports "no GLX display" under native Wayland even though the
        // functions loaded; anything else is a real failure.
#ifdef GLEW_ERROR_NO_GLX_DISPLAY
        const bool usable = status == GLEW_OK || status == GLEW_ERROR_NO_GLX_DISPLAY;
#else
        const bool usable = status == GLEW_OK;
#endif
        if (!usable)
        {
            glfwDestroyWindow(m_window);
            glfwTerminate();
            throw std::runtime_error(std::string("glewInit failed: ") +
                                     reinterpret_cast<const char*>(glewGetErrorString(status)));
        }
        glGetError(); // glewInit can leave a harmless GL_INVALID_ENUM behind
    }

    ~Window()
    {
        glfwDestroyWindow(m_window);
        glfwTerminate();
    }

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    GLFWwindow* get() const noexcept { return m_window; }

    /// "NVIDIA GeForce RTX 5060 ... / OpenGL 4.x ..." for logs and result files.
    static std::string rendererName()
    {
        const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        return renderer != nullptr ? renderer : "unknown";
    }
    static std::string glVersion()
    {
        const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        return version != nullptr ? version : "unknown";
    }

  private:
    GLFWwindow* m_window = nullptr;
};

// ---------------------------------------------------------------------------
// Live mode
// ---------------------------------------------------------------------------

/// What the network thread shares with the render thread. Guarded by `mutex`.
struct SharedState
{
    std::mutex mutex;
    std::deque<agora::net::Depth> depths; ///< Snapshots not yet drawn.
    agora::net::Tick lastTick;
    std::uint64_t trades = 0;
    bool ended = false;
    std::string error;
};

/// Network thread body: read until the session ends or the socket is closed.
void networkLoop(agora::net::ClientConnection& connection, SharedState& shared, std::size_t maxQueued)
{
    try
    {
        agora::net::ServerMessage message;
        while (connection.receive(message))
        {
            std::lock_guard<std::mutex> lock(shared.mutex);
            if (auto* depth = std::get_if<agora::net::Depth>(&message))
            {
                shared.depths.push_back(std::move(*depth));
                // If drawing falls far behind, drop the oldest snapshots rather than grow without bound.
                while (shared.depths.size() > maxQueued)
                {
                    shared.depths.pop_front();
                }
            }
            else if (const auto* tick = std::get_if<agora::net::Tick>(&message))
            {
                shared.lastTick = *tick;
            }
            else if (std::holds_alternative<agora::net::Trade>(message))
            {
                ++shared.trades;
            }
            else if (std::holds_alternative<agora::net::End>(message))
            {
                shared.ended = true;
                return;
            }
        }
    }
    catch (const std::exception& error)
    {
        std::lock_guard<std::mutex> lock(shared.mutex);
        shared.error = error.what();
    }
    std::lock_guard<std::mutex> lock(shared.mutex);
    shared.ended = true;
}

int runLive(const Options& options)
{
    // Window first: if there is no display, fail before touching the exchange.
    Window window(options.width, options.height, "Agora viewer", options.vsync);
    DepthHistory history(options.columns, options.rows);
    DepthRenderer renderer(history);

    agora::net::ClientConnection connection(options.host, options.port);
    agora::net::Hello hello;
    hello.flags = agora::net::kFlagObserver | agora::net::kFlagMarketData | agora::net::kFlagDepth;
    connection.send(hello);
    connection.flush();
    agora::net::ServerMessage first;
    if (!connection.receive(first) || !std::holds_alternative<agora::net::Welcome>(first) ||
        std::get<agora::net::Welcome>(first).status != agora::net::WelcomeStatus::Ok)
    {
        throw std::runtime_error("exchange refused the connection");
    }
    // run_market.sh waits for this line before it starts the agents.
    std::cout << "agora_viewer: connected; " << Window::rendererName() << ", " << Window::glVersion() << std::endl;

    SharedState shared;
    std::thread network(networkLoop, std::ref(connection), std::ref(shared), options.columns);

    double centre = -1.0;       // smoothed mid row the view follows
    std::size_t frames = 0;
    double fps = 0.0;
    Clock::time_point fpsStart = Clock::now();
    std::vector<agora::net::Depth> batch;

    while (glfwWindowShouldClose(window.get()) == GLFW_FALSE)
    {
        glfwPollEvents();

        agora::net::Tick tick;
        std::uint64_t trades = 0;
        bool ended = false;
        std::string error;
        {
            std::lock_guard<std::mutex> lock(shared.mutex);
            batch.assign(std::make_move_iterator(shared.depths.begin()), std::make_move_iterator(shared.depths.end()));
            shared.depths.clear();
            tick = shared.lastTick;
            trades = shared.trades;
            ended = shared.ended;
            error = shared.error;
        }
        for (const agora::net::Depth& depth : batch)
        {
            history.push(depth.bids, depth.asks);
        }
        renderer.upload();

        // Follow the market: ease the view centre toward the latest mid price.
        if (history.pushed() > 0)
        {
            const float mid = history.midRow(history.newestColumn());
            if (mid >= 0.0f)
            {
                centre = centre < 0.0 ? mid : centre + 0.05 * (mid - centre);
            }
        }
        const double middle = centre < 0.0 ? static_cast<double>(options.rows) / 2.0 : centre;

        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window.get(), &width, &height);
        renderer.draw(width, height, middle - options.viewRows / 2.0, middle + options.viewRows / 2.0);
        glfwSwapBuffers(window.get());

        // Title bar as the status line, refreshed twice a second.
        ++frames;
        const double elapsed = std::chrono::duration<double>(Clock::now() - fpsStart).count();
        if (elapsed >= 0.5)
        {
            fps = static_cast<double>(frames) / elapsed;
            frames = 0;
            fpsStart = Clock::now();
            std::ostringstream title;
            title << std::fixed << std::setprecision(1) << "Agora viewer | tick " << tick.tick << " | bid "
                  << tick.bidPrice << " ask " << tick.askPrice << " | last " << tick.lastTradePrice << " | value "
                  << tick.fundamental << " | " << trades << " trades | " << renderer.barsDrawn() << " levels | "
                  << fps << " fps";
            if (ended)
            {
                title << (error.empty() ? " | session over" : " | error: " + error);
            }
            glfwSetWindowTitle(window.get(), title.str().c_str());
        }
    }

    connection.close(); // wakes the network thread if it is still reading
    network.join();
    return 0;
}

// ---------------------------------------------------------------------------
// Benchmark mode (result 5)
// ---------------------------------------------------------------------------

struct FrameStats
{
    std::size_t frames = 0;
    double seconds = 0.0;
    double meanMs = 0.0;
    double p50Ms = 0.0;
    double p99Ms = 0.0;
    double maxMs = 0.0;
};

/// Renders synthetic books of @p levels levels per side for @p seconds and times every frame.
FrameStats benchmarkOne(GLFWwindow* window, std::size_t levels, double seconds, std::uint64_t seed)
{
    // Rows: one per tick when the whole book fits in 2048 rows, otherwise several
    // ticks per row so it always does. The view shows the whole book.
    const std::size_t neededTicks = 2 * levels + 64;
    const std::size_t rows = std::min<std::size_t>(2048, neededTicks);
    const auto step = static_cast<agora::Price>((neededTicks + rows - 1) / rows);
    DepthHistory history(900, rows, step);
    DepthRenderer renderer(history);
    agora::viewer::SyntheticBook book(levels, seed);

    const auto frame = [&]()
    {
        glfwPollEvents();
        book.step();
        history.push(book.bids(), book.asks());
        renderer.upload();
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window, &width, &height);
        const double middle = history.rowOf((book.bids().front().price + book.asks().front().price) / 2);
        const double half = static_cast<double>(neededTicks) / static_cast<double>(step) / 2.0;
        renderer.draw(width, height, middle - half, middle + half);
        glfwSwapBuffers(window);
    };

    // Warm up (driver compiles shaders lazily, buffers grow), then measure.
    const Clock::time_point warmEnd = Clock::now() + std::chrono::milliseconds(500);
    while (Clock::now() < warmEnd && glfwWindowShouldClose(window) == GLFW_FALSE)
    {
        frame();
    }

    std::vector<double> times;
    const Clock::time_point start = Clock::now();
    Clock::time_point previous = start;
    const auto budget = std::chrono::duration<double>(seconds);
    while (Clock::now() - start < budget && glfwWindowShouldClose(window) == GLFW_FALSE)
    {
        frame();
        const Clock::time_point now = Clock::now();
        times.push_back(std::chrono::duration<double, std::milli>(now - previous).count());
        previous = now;
    }

    FrameStats stats;
    stats.frames = times.size();
    stats.seconds = std::chrono::duration<double>(previous - start).count();
    if (!times.empty())
    {
        double sum = 0.0;
        for (const double t : times)
        {
            sum += t;
        }
        stats.meanMs = sum / static_cast<double>(times.size());
        std::sort(times.begin(), times.end());
        stats.p50Ms = times[times.size() / 2];
        stats.p99Ms = times[std::min(times.size() - 1, times.size() * 99 / 100)];
        stats.maxMs = times.back();
    }
    return stats;
}

int runBenchmark(const Options& options)
{
    // Vsync off: otherwise every result would read as the monitor's refresh rate.
    Window window(options.width, options.height, "Agora viewer benchmark", false);
    const std::string renderer = Window::rendererName();
    std::cout << "renderer: " << renderer << "\nOpenGL:   " << Window::glVersion() << "\nwindow:   " << options.width
              << " x " << options.height << ", vsync off, " << options.seconds << " s per book size\n"
              << std::fixed;

    std::ofstream file;
    if (!options.outPath.empty())
    {
        file.open(options.outPath, std::ios::binary);
        if (!file)
        {
            throw std::runtime_error("cannot write " + options.outPath);
        }
        file << "renderer,width,height,levels_per_side,frames,seconds,fps,mean_ms,p50_ms,p99_ms,max_ms\n"
             << std::fixed;
    }

    // Quote the renderer name for the CSV (it can contain commas).
    std::string quoted = "\"";
    for (const char c : renderer)
    {
        quoted += c == '"' ? std::string("\"\"") : std::string(1, c);
    }
    quoted += "\"";

    std::uint64_t seed = 1;
    for (const std::size_t levels : options.levels)
    {
        if (glfwWindowShouldClose(window.get()) == GLFW_TRUE)
        {
            break;
        }
        const FrameStats stats = benchmarkOne(window.get(), levels, options.seconds, seed++);
        const double fps = stats.seconds > 0.0 ? static_cast<double>(stats.frames) / stats.seconds : 0.0;
        std::cout << "  levels/side " << std::setw(7) << levels << "  frames " << std::setw(7) << stats.frames
                  << "  fps " << std::setw(8) << std::setprecision(1) << fps << "  frame ms: mean "
                  << std::setprecision(3) << stats.meanMs << "  p50 " << stats.p50Ms << "  p99 " << stats.p99Ms
                  << "  max " << stats.maxMs << '\n';
        if (file.is_open())
        {
            file << quoted << ',' << options.width << ',' << options.height << ',' << levels << ',' << stats.frames
                 << ',' << std::setprecision(4) << stats.seconds << ',' << std::setprecision(2) << fps << ','
                 << std::setprecision(4) << stats.meanMs << ',' << stats.p50Ms << ',' << stats.p99Ms << ','
                 << stats.maxMs << '\n';
        }
    }
    if (file.is_open())
    {
        std::cout << "wrote " << options.outPath << '\n';
    }
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    Options options;
    try
    {
        if (!parse(argc, argv, options))
        {
            printUsage();
            return 2;
        }
    }
    catch (const std::exception&)
    {
        printUsage(); // A number failed to parse.
        return 2;
    }

    try
    {
        return options.bench ? runBenchmark(options) : runLive(options);
    }
    catch (const std::exception& error)
    {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
