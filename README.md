# Agora

A small electronic market written from scratch in C++17: a TCP exchange with a limit order book and matching engine, sixteen trading agents running as separate processes, a Monte Carlo risk engine on the GPU, and a live OpenGL view of the order book.

Michael Incorvaia, ECE 6122 Fall 2026, custom individual final project (approved under the working title MarketLab).

**Video:** [youtu.be/CyPzea6MBto](https://youtu.be/CyPzea6MBto) · **Report:** [`report/report.pdf`](report/report.pdf)

| Special topic | Where |
|---|---|
| Sockets | Binary protocol over POSIX TCP between the exchange, agents, risk engine and viewer |
| `std::thread` | One reader thread per client; lock-free and mutex queues into a single engine thread |
| CUDA | Monte Carlo option pricing and VaR / expected shortfall (cuRAND) |
| OpenGL | Order book depth heatmap, mid-price line and depth ladder (OpenGL 3.3 core) |

## Machines

| | PACE-ICE CPU node | PACE-ICE GPU node | Desktop |
|---|---|---|---|
| Used for | Results 1, 2, 3 | Result 4 | Result 5, video |
| CPU | Xeon Platinum 8462Y+, 12 cores | Xeon Platinum 8462Y+ | Ryzen 9 9900X, 12 cores |
| GPU | | NVIDIA H100 80GB, CUDA 12.9 | NVIDIA RTX 5060 |
| OS | RHEL 9 | RHEL 9 | Ubuntu 26.04 under WSL2 |
| Compiler / CMake | GCC 12.3 / 3.31 | GCC 12.3 / 3.31 | GCC 15.2 / 4.2 |

The exact machine and commit behind each result are in `results/environment*.txt`.

## Build

```bash
# Headless: exchange, agents, risk engine on the CPU, tests. Needs only a C++17 compiler and CMake.
cmake -S . -B build -DAGORA_WITH_CUDA=OFF -DAGORA_WITH_GL=OFF
cmake --build build -j
./build/agora_tests

# With CUDA, on a PACE-ICE GPU node
module load cuda
cmake -S . -B build -DAGORA_WITH_GL=OFF
cmake --build build -j

# With the viewer, on Ubuntu or WSL2 (needs a display)
sudo apt install build-essential cmake libglfw3-dev libglew-dev mesa-utils
cmake -S . -B build -DAGORA_WITH_CUDA=OFF
cmake --build build -j
```

No module or conda environment is needed on PACE-ICE apart from `module load cuda` for the GPU. If CUDA or GLFW/GLEW are missing, CMake prints a warning and builds everything else.

Under WSL2, check `glxinfo -B | grep renderer` names your GPU; `llvmpipe` means software rendering. On a machine with two GPUs, choose one with `export GALLIUM_DRIVER=d3d12 MESA_D3D12_DEFAULT_ADAPTER_NAME=NVIDIA`.

Third-party code: [doctest](https://github.com/doctest/doctest) (tests, vendored in `third_party/`), [GLFW](https://www.glfw.org/) and [GLEW](https://glew.sourceforge.net/) (viewer only), [cuRAND](https://docs.nvidia.com/cuda/curand/) (part of the CUDA toolkit).

## Run

```bash
# A market: the exchange plus 16 agents (2 market makers, 6 random, 4 value, 4 trend) in lockstep mode
./scripts/run_market.sh --mix "mm:2,zi:6,value:4,trend:4" --ticks 5000 --seed 42 --out logs/a --port 9001

# Same seed, different queue: byte-identical trade log
./scripts/run_market.sh --mix "mm:2,zi:6,value:4,trend:4" --ticks 5000 --seed 42 --out logs/b --port 9002 --queue mutex
cmp logs/a/trades.csv logs/b/trades.csv && echo identical

# Live mode at 50 ticks per second, with the viewer and the risk engine attached
./scripts/run_market.sh --mix "mm:2,zi:6,value:4,trend:4" --live --tick-ms 20 --ticks 3000 --viewer --risk cpu
```

`run_market.sh` writes the trade, command and tick logs to `--out` (default `logs/`); `--risk cuda` runs the risk engine on the GPU. Any session replays exactly from its command log: `./build/agora_replay logs/a/commands.bin --trades replayed.csv --verify`. The viewer has no controls; close the window to quit.

To reproduce the results:

| Result | Command | Output in `results/` |
|---|---|---|
| 1, 2: throughput and latency, both queues | `./scripts/bench.sh` | `latency.csv` |
| 3: fat tails and volatility clustering | `./scripts/stylized_facts.sh` | `stylized_*.csv` |
| 4: Monte Carlo vs Black-Scholes, GPU speedup, live risk | `./scripts/risk_run.sh` | `convergence.csv`, `risk_*.csv` |
| 5: viewer frame rate | `./scripts/viewer_run.sh` | `viewer_fps.csv` |
| Figures for all of them | `python3 scripts/plots.py` | `*.png` |

On PACE-ICE, `./scripts/pace_run.sh` runs the build, the tests and results 1 to 3 on a CPU node, and `./scripts/pace_run.sh --gpu` does result 4 on a GPU node.

## Results

| # | Result | Measured |
|---|---|---|
| 1 | Throughput and round-trip latency vs clients | 11.2 µs median round trip with one client; levels off near 250,000 orders/s |
| 2 | Lock-free vs mutex queue | Lock-free 24% faster with 1 client, 4% with 4, level once the engine is saturated |
| 3 | Market realism vs a random walk | Excess kurtosis 5.9 and volatility clustering in the mixed market; neither in the baselines |
| 4 | Monte Carlo vs Black-Scholes; GPU speedup | All 160 estimates within error bars; H100 994× one CPU thread at 10⁸ paths |
| 5 | Viewer frame rate vs book depth | 870 fps at 10 levels per side, 304 fps at 100,000 (RTX 5060) |
| 6 | Correctness | Book never crosses, volume conserved, same seed gives byte-identical trade logs |

Discussion and figures are in the report; `report/results.pdf` has just the tables and figures.

## Layout

```
include/agora/  core/    Order, OrderBook, MatchingEngine (no I/O, no threads)
                io/      command log (replay) and trade log
                net/     protocol, Socket, Gateway, Session, queues, ExchangeServer
                queue/   SpscRingBuffer, MutexQueue
                agents/  Agent base class and the four strategies
                risk/    Black-Scholes, CPU and CUDA path generators, pricer, VaR/ES
                viewer/  DepthHistory, DepthRenderer
src/            implementations, same layout (src/risk/cuda_path_generator.cu is the CUDA code)
apps/           agora_exchange, agora_agent, agora_risk, agora_viewer, agora_bench_latency,
                agora_replay, agora_engine_bench
tests/          doctest unit tests
scripts/        run, benchmark, statistics, plotting and packaging scripts
results/        CSVs, figures and the environment each result was measured in
report/         report and results PDFs with their LaTeX source
```

`./scripts/package.sh` builds `Final_Project.zip` from the committed tree.

MIT License, see [LICENSE](LICENSE).
