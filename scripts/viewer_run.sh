#!/usr/bin/env bash
# Result 5 from start to finish, on a machine with a display (WSL2 with WSLg on
# Windows, or native Linux): build with the viewer, check which GPU OpenGL is
# using, run the frame-rate benchmark and draw the figure.
#
# One-time set-up on Ubuntu / WSL2:
#   sudo apt update && sudo apt install -y build-essential cmake libglfw3-dev libglew-dev mesa-utils
#
# Usage: ./scripts/viewer_run.sh [--seconds S] [--levels 10,100,...]
#
# Outputs (commit these): results/viewer_fps.csv, results/environment_viewer.txt
# and, if matplotlib is installed, results/viewer_fps.png.
set -euo pipefail

seconds=5
levels=10,30,100,300,1000,3000,10000,30000,100000
while [[ $# -gt 0 ]]; do
    case "$1" in
        --seconds) seconds="$2"; shift 2 ;;
        --levels)  levels="$2";  shift 2 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

cd "$(dirname "$0")/.."
mkdir -p results

# Under WSL2, recent Mesa tries a Vulkan route first and can fall back to
# software rendering; ask for the Direct3D 12 driver unless the caller chose.
# With two GPUs (integrated and discrete) pick one by name, e.g.
#   MESA_D3D12_DEFAULT_ADAPTER_NAME=NVIDIA ./scripts/viewer_run.sh
if [[ -e /dev/dxg && -z "${GALLIUM_DRIVER:-}" ]]; then
    export GALLIUM_DRIVER=d3d12
fi

# Which renderer will OpenGL use? Under WSL2 it should name your GPU, as
# "D3D12 (NVIDIA ...)". "llvmpipe" means software rendering on the CPU: the
# benchmark still runs but measures the CPU, so say so in the report or fix it
# (update WSL with `wsl --update` in Windows, and the GPU's Windows driver).
renderer="unknown (install mesa-utils for glxinfo)"
if command -v glxinfo > /dev/null; then
    renderer=$(glxinfo -B 2> /dev/null | sed -n 's/^ *OpenGL renderer string: *//p')
fi
echo "OpenGL renderer: $renderer"

{
    echo "date:     $(date -u '+%Y-%m-%d %H:%M UTC')"
    echo "host:     $(hostname)"
    echo "os:       $(grep -m1 PRETTY_NAME /etc/os-release | cut -d'"' -f2)$(grep -qi microsoft /proc/version && echo ' (WSL2)')"
    echo "kernel:   $(uname -r)"
    echo "renderer: $renderer"
    echo "cpu:      $(lscpu | sed -n 's/^Model name: *//p')"
    echo "compiler: $(c++ --version | head -n 1)"
    echo "cmake:    $(cmake --version | head -n 1)"
    echo "commit:   $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
} > results/environment_viewer.txt

echo "== build (with the viewer, without CUDA) =="
cmake -S . -B build-viewer -DAGORA_WITH_CUDA=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build-viewer -j "$(nproc)"
[[ -x build-viewer/agora_viewer ]] || { echo "the viewer was not built: see the CMake warning above" >&2; exit 1; }

echo "== viewer frame-rate benchmark (result 5); a window opens, leave it alone =="
./build-viewer/agora_viewer --bench --levels "$levels" --seconds "$seconds" --out results/viewer_fps.csv

if python3 -c "import matplotlib" 2> /dev/null; then
    python3 scripts/plots.py --results results
else
    echo "matplotlib not installed here; the CSV is complete (plots.py can draw it anywhere)."
fi
echo "done. Commit results/viewer_fps.csv and results/environment_viewer.txt."
