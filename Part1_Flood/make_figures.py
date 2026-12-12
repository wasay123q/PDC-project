"""Generates the figures for the Part 1 design report (flood-relief routing)."""
import os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch, FancyArrowPatch

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "figures")
plt.rcParams.update({"font.family": "Times New Roman", "font.size": 10,
                     "axes.spines.top": False, "axes.spines.right": False})
BLUE, INK, GREY, RED = "#2a6fdb", "#1f1f1f", "#8a8a8a", "#c0392b"
SAVE = dict(dpi=220, bbox_inches="tight", pad_inches=0.05)

# ---------- Figure 1: travel-time table size against laptop memory ----------
n = list(range(5_000, 100_001, 1_000))
gb = [k * k * 4 / 1e9 for k in n]
fig, a = plt.subplots(figsize=(6.2, 2.7))
a.plot([k / 1000 for k in n], gb, color=BLUE, lw=2)
for y, lab in ((12, "usable RAM of one laptop (about 12 GB)"), (24, "two laptops combined (about 24 GB)")):
    a.axhline(y, color=GREY, lw=1, ls="--")
    a.text(5.5, y + 0.8, lab, fontsize=9, color=INK)
a.plot([60], [14.4], "o", color=BLUE, ms=7)
a.annotate("planned instance: 60,000 points = 14.4 GB", xy=(60, 14.4), xytext=(63, 6),
           fontsize=9, arrowprops=dict(arrowstyle="-", color=GREY, lw=0.8))
a.set_xlabel("Delivery points in the instance (thousands)")
a.set_ylabel("Travel-time table (GB)")
a.set_ylim(0, 42); a.set_xlim(0, 100)
a.grid(axis="y", color="#e5e5e5", lw=0.6); a.set_axisbelow(True)
fig.tight_layout(); fig.savefig(os.path.join(OUT, "fig1_memory.png"), **SAVE); plt.close(fig)


def box(a, x, y, w, h, title, lines=(), fc="white", ec=INK, ls="-", fs=10, lfs=8.5):
    a.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0.01,rounding_size=0.08",
                               fc=fc, ec=ec, lw=1.1, ls=ls))
    a.text(x + w / 2, y + h - 0.2, title, ha="center", va="top", fontweight="bold", fontsize=fs, color=INK)
    for i, ln in enumerate(lines):
        a.text(x + w / 2, y + h - 0.52 - 0.27 * i, ln, ha="center", va="top", fontsize=lfs, color=INK)


def arrow(a, p, q, color=GREY):
    a.add_patch(FancyArrowPatch(p, q, arrowstyle="-|>", mutation_scale=10, color=color, lw=1.1))


# ---------- Figure 2: processing pipeline ----------
fig, a = plt.subplots(figsize=(6.5, 2.5)); a.set_xlim(0, 10); a.set_ylim(0, 3.2); a.axis("off")
stages = [("Stage 0: prepare", ["OSM roads + 2022", "flood map + WorldPop", "-> graph, points"], "white", INK),
          ("Stage 1: table", ["travel time between", "all point pairs,", "rows split by node"], "#eaf1fc", BLUE),
          ("Stage 2: routes", ["truck routes from", "depots (LNS),", "region per node"], "#eaf1fc", BLUE),
          ("Stage 3: insights", ["repair priority,", "unreachable areas,", "depot gaps"], "white", INK)]
for i, (t, ls_, fc, ec) in enumerate(stages):
    x = 0.1 + i * 2.5
    box(a, x, 0.9, 2.2, 1.6, t, ls_, fc=fc, ec=ec)
    if i: arrow(a, (x - 0.3, 1.7), (x, 1.7))
a.text(5.0, 0.45, "Stages 1 and 2 run distributed: the table does not fit in one laptop's memory",
       ha="center", fontsize=9, color=BLUE)
fig.tight_layout(); fig.savefig(os.path.join(OUT, "fig2_pipeline.png"), **SAVE); plt.close(fig)

# ---------- Figure 3: cluster architecture ----------
fig, a = plt.subplots(figsize=(6.5, 3.3)); a.set_xlim(0, 10); a.set_ylim(0, 5.2); a.axis("off")
box(a, 1.2, 3.55, 7.6, 1.5, "Master (coordinator process)",
    ["Task table: row blocks and regions, each PENDING / ASSIGNED(w) / DONE",
     "Heartbeat monitor (1 s beats, dead after 3 missed); row-block ownership map",
     "Merges region routes, runs border exchange, writes the plan and insights"], fc="#eaf1fc", ec=BLUE)
for i, cx in enumerate([1.75, 5.0, 8.25]):
    dead = i == 2
    box(a, cx - 1.45, 0.25, 2.9, 1.75, f"Worker {i+1}",
        ["OpenMP: 4 Dijkstra threads", "holds 1/3 of table rows", "replica of a peer on disk"],
        ec=RED if dead else INK, ls="--" if dead else "-")
    arrow(a, (cx - 0.35, 3.55), (cx - 0.35, 2.0))
    arrow(a, (cx + 0.35, 2.0), (cx + 0.35, 3.55))
a.text(4.6, 2.78, "row blocks, regions", ha="right", fontsize=8.5, color=GREY)
a.text(5.4, 2.78, "done, routes, heartbeats", ha="left", fontsize=8.5, color=GREY)
a.text(8.25, 0.03, "killed: its rows reload on survivors", ha="center", fontsize=8, color=RED)
fig.tight_layout(); fig.savefig(os.path.join(OUT, "fig3_architecture.png"), **SAVE); plt.close(fig)

# ---------- Figure 4: the two candidate designs for Stage 2 ----------
fig, ax = plt.subplots(1, 2, figsize=(6.5, 3.0))
for a in ax:
    a.set_xlim(0, 5); a.set_ylim(0, 6.2); a.axis("off")
flows = [("Design A: region decomposition (selected)",
          [("Each node routes its own districts", "using only its local table rows"),
           ("Border points swapped between regions", "row slices sent once, then cached"),
           ("Re-optimise affected routes", "repeat for a fixed number of rounds"),
           ("Master merges region plans", "low traffic, small loss at borders")]),
         ("Design B: global cooperative search",
          [("All nodes search the whole problem", "large neighbourhood search"),
           ("Distance not held locally?", "request it from its owner node"),
           ("Batched + cached remote lookups", "thousands per iteration"),
           ("Best plan shared every round", "best quality, heavy traffic")])]
for a, (title, steps) in zip(ax, flows):
    a.set_title(title, fontsize=10, fontweight="bold")
    for i, (l1, l2) in enumerate(steps):
        y = 4.9 - 1.45 * i
        box(a, 0.2, y, 4.6, 1.05, l1, [l2], fc="#eaf1fc" if i % 2 else "white",
            ec=BLUE if i % 2 else INK, fs=9.5)
        if i: arrow(a, (2.5, y + 1.45), (2.5, y + 1.05))
fig.tight_layout(); fig.savefig(os.path.join(OUT, "fig4_designs.png"), **SAVE); plt.close(fig)
print("figures written")
