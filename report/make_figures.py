#!/usr/bin/env python3
"""Draws the figures for report.tex from the CSV files in ../results.

Each figure is sized for one column (or both columns) of the ACL two-column
layout and saved as a vector PDF in report/figures/. Run it from anywhere:

    python3 report/make_figures.py

Needs matplotlib. The same data drives scripts/plots.py; these versions are
simpler, one idea per panel, for reading on paper.
"""
import csv
import math
import os
import statistics
from collections import defaultdict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

HERE = os.path.dirname(os.path.abspath(__file__))
RESULTS = os.path.join(HERE, "..", "results")
OUT = os.path.join(HERE, "figures")

COLUMN = 3.15  # inches: one ACL column
WIDE = 6.3     # inches: both columns

BLUE = "#2a78d6"
ORANGE = "#eb6834"
GREEN = "#1baf7a"
INK = "#2b2b2a"
MUTED = "#8a8980"
GRID = "#e4e3dd"

plt.rcParams.update({
    "font.family": "serif",
    "font.size": 8,
    "axes.titlesize": 8,
    "axes.labelsize": 8,
    "legend.fontsize": 7,
    "xtick.labelsize": 7,
    "ytick.labelsize": 7,
    "axes.edgecolor": MUTED,
    "axes.labelcolor": INK,
    "xtick.color": INK,
    "ytick.color": INK,
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.02,
})


def rows(name):
    with open(os.path.join(RESULTS, name), newline="") as handle:
        return list(csv.DictReader(handle))


def tidy(axis):
    """Quiet frame and grid, so the data carries the figure."""
    axis.grid(True, color=GRID, linewidth=0.6)
    axis.set_axisbelow(True)
    axis.spines["top"].set_visible(False)
    axis.spines["right"].set_visible(False)


def save(figure, name):
    figure.savefig(os.path.join(OUT, name))
    plt.close(figure)
    print("wrote figures/" + name)


def throughput():
    """Orders per second against clients, both queues: the engine's ceiling."""
    grouped = defaultdict(lambda: defaultdict(list))
    for row in rows("latency.csv"):
        grouped[row["queue"].strip()][int(row["clients"])].append(float(row["orders_per_s"]))
    figure, axis = plt.subplots(figsize=(COLUMN, 2.0))
    for queue, colour, marker, label in (("spsc", BLUE, "o", "Lock-free ring"), ("mutex", ORANGE, "s", "Mutex queue")):
        xs = sorted(grouped[queue])
        ys = [statistics.median(grouped[queue][x]) / 1000.0 for x in xs]
        axis.plot(xs, ys, color=colour, marker=marker, markersize=4, linewidth=1.5,
                  linestyle="-" if queue == "spsc" else "--", label=label)
    axis.set_xscale("log", base=2)
    axis.set_xticks([1, 4, 16, 64])
    axis.set_xticklabels(["1", "4", "16", "64"])
    axis.set_ylim(0, 290)
    axis.axhline(250, color=MUTED, linewidth=0.8, linestyle=":")
    axis.text(1.05, 258, "one engine thread saturated", color=MUTED, fontsize=6.5)
    axis.set_xlabel("Connected clients")
    axis.set_ylabel("Thousand orders per second")
    axis.legend(frameon=False, loc="lower right")
    tidy(axis)
    save(figure, "throughput.pdf")


def stylized():
    """Fat tails (left) and volatility clustering (right), three markets."""
    styles = {
        "mixed": (BLUE, "o", "-", "Mixed agents"),
        "zero_intelligence": (ORANGE, "s", "--", "Random traders only"),
        "random_walk": (GREEN, "^", ":", "Random walk"),
    }
    hist = defaultdict(list)
    for row in rows("returns_hist.csv"):
        if float(row["density"]) > 0:
            hist[row["market"]].append((float(row["bin_centre"]), float(row["density"])))
    acf = defaultdict(list)
    for row in rows("acf_squared.csv"):
        if int(row["lag"]) <= 25:
            acf[row["market"]].append((int(row["lag"]), float(row["mean"])))

    figure, (left, right) = plt.subplots(1, 2, figsize=(WIDE, 2.1))
    zs = [i / 20.0 for i in range(-160, 161)]
    left.plot(zs, [math.exp(-z * z / 2) / math.sqrt(2 * math.pi) for z in zs], color=MUTED, linewidth=1.2,
              label="Normal distribution")
    for market, (colour, marker, _, label) in styles.items():
        points = hist[market]
        left.plot([p[0] for p in points], [p[1] for p in points], color=colour, marker=marker, linestyle="none",
                  markersize=3, label=label)
    left.set_yscale("log")
    left.set_ylim(1e-5, 1)
    left.set_xlim(-8.5, 8.5)
    left.set_xlabel("Return, in standard deviations")
    left.set_ylabel("Probability density (log scale)")
    left.set_title("(a) Fat tails", loc="left")
    tidy(left)

    right.axhline(0, color=MUTED, linewidth=0.8)
    for market, (colour, _, linestyle, label) in styles.items():
        points = acf[market]
        right.plot([p[0] for p in points], [p[1] for p in points], color=colour, linestyle=linestyle,
                   linewidth=1.5, label=label)
    right.set_xlabel("Lag (bars of 10 ticks)")
    right.set_ylabel("Autocorrelation of squared returns")
    right.set_title("(b) Volatility clustering", loc="left")
    tidy(right)
    handles = [plt.Line2D([], [], color=MUTED, linewidth=1.2)]
    labels = ["Normal distribution"]
    for colour, marker, linestyle, label in styles.values():
        handles.append(plt.Line2D([], [], color=colour, marker=marker, markersize=3, linestyle=linestyle,
                                  linewidth=1.2))
        labels.append(label)
    figure.tight_layout(w_pad=2.0)
    figure.legend(handles, labels, frameon=False, ncol=4, loc="upper center", bbox_to_anchor=(0.5, 1.08))
    save(figure, "stylized.pdf")


def price_path():
    """Price against fundamental value, mixed market vs random traders."""
    grouped = defaultdict(list)
    for row in rows("price_path.csv"):
        grouped[row["market"]].append((int(row["tick"]), float(row["price"]), int(row["fundamental"])))
    figure, axes = plt.subplots(2, 1, figsize=(COLUMN, 2.7), sharex=True, sharey=True)
    for axis, market, colour, title in ((axes[0], "mixed", BLUE, "Mixed agents"),
                                        (axes[1], "zero_intelligence", ORANGE, "Random traders only")):
        points = grouped[market]
        ticks = [p[0] / 1000.0 for p in points]
        axis.plot(ticks, [p[2] for p in points], color=MUTED, linewidth=1.0, label="Fundamental value")
        axis.plot(ticks, [p[1] for p in points], color=colour, linewidth=0.9, label="Market price")
        axis.set_title(title, loc="left")
        axis.set_ylabel("Price (ticks)")
        tidy(axis)
    axes[1].set_xlabel("Simulation tick (thousands)")
    handles = [plt.Line2D([], [], color=MUTED, linewidth=1.0), plt.Line2D([], [], color=BLUE, linewidth=0.9),
               plt.Line2D([], [], color=ORANGE, linewidth=0.9)]
    figure.legend(handles, ["Fundamental value", "Price, mixed", "Price, random"], frameon=False, ncol=3,
                  loc="upper center", bbox_to_anchor=(0.5, 1.06), fontsize=6.5)
    figure.tight_layout(h_pad=0.6)
    save(figure, "price_path.pdf")


def monte_carlo():
    """(a) estimates closing in on the exact price; (b) CPU vs GPU time per estimate."""
    data = rows("convergence.csv")
    figure, (left, right) = plt.subplots(1, 2, figsize=(WIDE, 2.2))

    exact = float(next(r["exact"] for r in data if r["option"] == "call"))
    for backend, colour, marker, shift, label in (("cpu", ORANGE, "s", 0.88, "One CPU thread"),
                                                  ("cuda", BLUE, "o", 1.12, "H100 GPU")):
        points = [r for r in data if r["backend"] == backend and r["option"] == "call"]
        left.errorbar([int(r["paths"]) * shift for r in points], [float(r["price"]) for r in points],
                      yerr=[2 * float(r["std_error"]) for r in points], color=colour, marker=marker,
                      markersize=2.5, linestyle="none", elinewidth=0.6, capsize=0, alpha=0.85, label=label)
    left.axhline(exact, color=INK, linewidth=1.0)
    left.text(2.5e6, exact + 0.06, "Black-Scholes %.4f" % exact, fontsize=6.5, color=INK, ha="center")
    left.set_xscale("log")
    left.set_ylim(exact - 0.42, exact + 0.42)
    left.set_xlabel("Simulated paths N")
    left.set_ylabel("Call price (bars: 2 standard errors)")
    left.set_title("(a) Estimates close in on the exact price", loc="left")
    left.legend(frameon=False, loc="lower right")
    tidy(left)

    times = defaultdict(list)
    for r in data:
        times[(r["backend"], int(r["paths"]))].append(float(r["seconds"]))
    sizes = sorted({int(r["paths"]) for r in data})
    positions = list(range(len(sizes)))
    width = 0.38
    cpu = [statistics.median(times[("cpu", n)]) * 1000.0 for n in sizes]
    gpu = [statistics.median(times[("cuda", n)]) * 1000.0 for n in sizes]
    right.bar([p - width / 2 for p in positions], cpu, width, color=ORANGE, label="One CPU thread")
    right.bar([p + width / 2 for p in positions], gpu, width, color=BLUE, label="H100 GPU")
    for p, c, g in zip(positions, cpu, gpu):
        ratio = c / g
        right.text(p, max(c, g) * 1.35, ("%.0f" if ratio >= 10 else "%.1f") % ratio + "$\\times$",
                   ha="center", fontsize=6.5, color=INK)
    right.set_yscale("log")
    right.set_ylim(0.1, 20000)
    right.set_xticks(positions)
    right.set_xticklabels(["$10^{%d}$" % round(math.log10(n)) for n in sizes])
    right.set_xlabel("Simulated paths N (speedup above each pair)")
    right.set_ylabel("Time per estimate (ms, log scale)")
    right.set_title("(b) Time per estimate", loc="left")
    right.legend(frameon=False, loc="upper left")
    tidy(right)
    figure.tight_layout(w_pad=2.0)
    save(figure, "monte_carlo.pdf")


def viewer():
    """Frame rate against book depth."""
    data = rows("viewer_fps.csv")
    levels = [int(r["levels_per_side"]) for r in data]
    fps = [float(r["fps"]) for r in data]
    figure, axis = plt.subplots(figsize=(COLUMN, 1.9))
    axis.plot(levels, fps, color=BLUE, marker="o", markersize=4, linewidth=1.5)
    axis.axhline(60, color=MUTED, linewidth=0.8, linestyle=":")
    axis.text(12, 68, "60 fps display", color=MUTED, fontsize=6.5)
    axis.set_xscale("log")
    axis.set_ylim(0, 950)
    axis.set_xlabel("Book levels per side drawn")
    axis.set_ylabel("Frames per second")
    tidy(axis)
    save(figure, "viewer_fps.pdf")


def main():
    os.makedirs(OUT, exist_ok=True)
    throughput()
    stylized()
    price_path()
    monte_carlo()
    viewer()


if __name__ == "__main__":
    main()
