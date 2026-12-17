"""Analyse the single-machine OpenMP experiments (scripts/run_experiments.ps1).

Reads results/timings/experiments_*.csv (one file per machine), takes the median of the
repeats, and writes to results/analysis/:
  summary.csv            median / min / max per configuration
  speedup.csv            speedup, efficiency and Karp-Flatt serial fraction (E1)
  fig_speedup.png        speedup vs threads, both machines, with ideal line
  fig_efficiency.png     parallel efficiency vs threads
  fig_karpflatt.png      Karp-Flatt experimentally determined serial fraction
  fig_schedule.png       E2: static / dynamic / guided
  fig_falseshare.png     E3: packed vs padded per-thread counters
Usage: python scripts/analyse_experiments.py
"""
import glob
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import pandas as pd

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TIMINGS = os.path.join(ROOT, "results", "timings")
OUT = os.path.join(ROOT, "results", "analysis")
os.makedirs(OUT, exist_ok=True)

plt.rcParams.update({"font.family": "Times New Roman", "font.size": 11, "figure.dpi": 150})


def label(row):
    cpu = row["cpu"]
    if "Ryzen" in cpu:
        return f"Desktop (Ryzen 5 3600, {row['physical_cores']}C/{row['hw_threads']}T)"
    return f"Laptop (i7-7600U, {row['physical_cores']}C/{row['hw_threads']}T)"


frames = []
for f in sorted(glob.glob(os.path.join(TIMINGS, "experiments_*.csv"))):
    d = pd.read_csv(f)
    d["machine_label"] = d.apply(label, axis=1)
    frames.append(d)
df = pd.concat(frames, ignore_index=True)

# Every run must produce the same travel-time table.
sums = df["checksum"].unique()
print("checksums:", ", ".join(sums), "(all identical)" if len(sums) == 1 else "MISMATCH")

keys = ["machine_label", "experiment", "threads", "schedule", "chunk", "count", "pad"]
summary = (df.groupby(keys)["seconds"].agg(median="median", min="min", max="max", runs="count")
           .reset_index())
summary.to_csv(os.path.join(OUT, "summary.csv"), index=False)

# E1: speedup, efficiency, Karp-Flatt.
e1 = summary[summary.experiment == "E1-threads"].copy()
rows = []
for m, g in e1.groupby("machine_label"):
    t1 = g[g.threads == 1]["median"].iloc[0]
    for _, r in g.sort_values("threads").iterrows():
        p, s = r.threads, t1 / r["median"]
        kf = (1 / s - 1 / p) / (1 - 1 / p) if p > 1 else float("nan")
        rows.append({"machine": m, "threads": p, "median_s": round(r["median"], 2),
                     "speedup": round(s, 2), "efficiency": round(s / p, 3), "karp_flatt": round(kf, 4)})
sp = pd.DataFrame(rows)
sp.to_csv(os.path.join(OUT, "speedup.csv"), index=False)
print(sp.to_string(index=False))

colors = {m: c for m, c in zip(sorted(sp.machine.unique()), ["#1f5fa8", "#c4572a"])}
cores = {m: int(df[df.machine_label == m].physical_cores.iloc[0]) for m in colors}

# Speedup.
fig, ax = plt.subplots(figsize=(6.2, 4))
pmax = sp.threads.max()
ax.plot([1, pmax], [1, pmax], "--", color="grey", lw=1, label="Ideal (linear)")
for m, g in sp.groupby("machine"):
    ax.plot(g.threads, g.speedup, "o-", color=colors[m], label=m)
    below = m.startswith("Laptop")
    for _, r in g[g.threads > 1].iterrows():
        ax.annotate(f"{r.speedup:.2f}", (r.threads, r.speedup), textcoords="offset points",
                    xytext=(8, -12) if below else (-8, 6), ha="center", fontsize=8, color=colors[m])
    ax.axvline(cores[m], color=colors[m], ls=":", lw=1)
ax.set_xlabel("OpenMP threads")
ax.set_ylabel("Speedup  T(1) / T(p)")
ax.set_title("Travel-time table, 2,000 rows (27 Aug 2022 flood)")
ax.legend(fontsize=8)
ax.grid(alpha=0.3)
fig.tight_layout()
fig.savefig(os.path.join(OUT, "fig_speedup.png"))

# Efficiency.
fig, ax = plt.subplots(figsize=(6.2, 3.6))
for m, g in sp.groupby("machine"):
    ax.plot(g.threads, g.efficiency * 100, "o-", color=colors[m], label=m)
ax.axhline(100, color="grey", ls="--", lw=1)
ax.set_xlabel("OpenMP threads")
ax.set_ylabel("Efficiency  S(p) / p  (%)")
ax.set_ylim(0, 110)
ax.legend(fontsize=8)
ax.grid(alpha=0.3)
fig.tight_layout()
fig.savefig(os.path.join(OUT, "fig_efficiency.png"))

# Karp-Flatt.
fig, ax = plt.subplots(figsize=(6.2, 3.6))
for m, g in sp[sp.threads > 1].groupby("machine"):
    ax.plot(g.threads, g.karp_flatt, "o-", color=colors[m], label=m)
ax.set_xlabel("OpenMP threads")
ax.set_ylabel("Karp-Flatt serial fraction e")
ax.legend(fontsize=8)
ax.grid(alpha=0.3)
fig.tight_layout()
fig.savefig(os.path.join(OUT, "fig_karpflatt.png"))

# E2 schedules and E3 false sharing, side by side per machine.
for exp, fname, field, names, title in [
    ("E2-schedule", "fig_schedule.png", "schedule",
     {"static": "static", "dynamic": "dynamic,1", "guided": "guided,1"}, "Loop scheduling (all hardware threads)"),
    ("E3-falseshare", "fig_falseshare.png", "pad",
     {0: "packed counters\n(false sharing)", 1: "padded to 64 B"}, "False sharing (all hardware threads)"),
]:
    sub = summary[summary.experiment == exp]
    if exp == "E3-falseshare":
        sub = sub[sub["count"] == 1]
    machines = sorted(sub.machine_label.unique())
    fig, axes = plt.subplots(1, len(machines), figsize=(6.4, 3.4))
    for ax, m in zip(axes, machines):
        g = sub[sub.machine_label == m].set_index(field).loc[list(names)]
        bars = ax.bar([names[k] for k in g.index], g["median"], color=colors[m],
                      yerr=[g["median"] - g["min"], g["max"] - g["median"]], capsize=3)
        for b, v in zip(bars, g["median"]):
            ax.text(b.get_x() + b.get_width() / 2, v / 2, f"{v:.1f} s", ha="center", va="center",
                    fontsize=9, color="white")
        ax.set_title(m.split(" (")[0] + f" ({int(g.threads.iloc[0])} threads)", fontsize=10)
        ax.set_ylabel("Median time (s)")
        ax.tick_params(axis="x", labelsize=8)
        ax.grid(axis="y", alpha=0.3)
    fig.suptitle(title, fontsize=11)
    fig.tight_layout()
    fig.savefig(os.path.join(OUT, fname))

print("written to", OUT)
