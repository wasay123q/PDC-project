"""Predicts the full-size run on the demo-day laptops from times measured on real runs.

Uses the master's real rules (src/dist/master.cpp):
  * regions largest first (LPT), each worker gets one region at a time (prefetch 1);
  * a worker only gets a region whose rows fit in its memory limit (rows held + new rows <= limit);
  * a free worker takes the first region in that order that fits.
Region times on a laptop (i7-7600U, 4 threads) are taken from the full-size run logs; regions never
computed on a laptop are estimated from their desktop time x the measured laptop/desktop ratio.

  python scripts/simulate_schedule.py                       -> standard scenarios
  python scripts/simulate_schedule.py --third-gb 2.0 --third-speed 0.8
Writes results/simulation/schedule_prediction.txt
"""
import argparse
import glob
import os
import re
import statistics

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOGS = ["2026-12-17_211139", "2026-12-18_100339", "2026-12-18_102403", "2026-12-18_104126",  # full size, round-trip rule
        "2026-12-18_125149", "2026-12-18_130628", "2026-12-18_131645"]  # one-laptop simulation runs A, B1, B2
ROW_MB = 60333 * 4 / 1e6
DONE = re.compile(r"region\s+(\d+) done by (\S+)\s+rows\s+([\d.]+) s \+ routing\s+([\d.]+) s:\s+(\d+) served")


def measured():
    t = {}                                   # (region, machine) -> [seconds]
    size = {}
    for stamp in LOGS:
        for path in glob.glob(os.path.join(ROOT, "results", "runs", stamp + "_route.log")):
            for line in open(path, encoding="utf-8", errors="replace"):
                m = DONE.search(line)
                if m:
                    r, who, rows, rout, served = int(m[1]), m[2], float(m[3]), float(m[4]), int(m[5])
                    t.setdefault((r, who), []).append(rows + rout)
                    size[r] = served
    return t, size


def region_times(t, size):
    lt = {}
    for (r, w), v in t.items():
        if w.startswith("laptop"): lt.setdefault(r, []).extend(v)
    lap = {r: statistics.median(v) for r, v in lt.items()}
    desk = {r: statistics.median(v) for (r, w), v in t.items() if w == "desktop"}
    both = [r for r in lap if r in desk and desk[r] > 1]
    ratio = statistics.median(lap[r] / desk[r] for r in both)
    est = {r: (lap[r], "measured") if r in lap else (desk[r] * ratio, "estimated") for r in size}
    return est, ratio, both


def simulate(est, size, nodes):
    """nodes: list of (name, mem_limit_gb, speed) with speed 1.0 = this laptop. Returns per-node results."""
    order = sorted(size, key=lambda r: -size[r])
    pending = list(order)
    free_at = {n: 0.0 for n, _, _ in nodes}
    held = {n: 0.0 for n, _, _ in nodes}
    got = {n: [] for n, _, _ in nodes}
    lim = {n: g * 1000 for n, g, _ in nodes}
    spd = {n: s for n, _, s in nodes}
    stuck = []
    while pending:
        # the worker that becomes free first asks for work
        progressed = False
        for n in sorted(free_at, key=lambda k: free_at[k]):
            pick = next((r for r in pending if held[n] + size[r] * ROW_MB <= lim[n]), None)
            if pick is None:
                continue
            pending.remove(pick)
            held[n] += size[pick] * ROW_MB
            free_at[n] += est[pick][0] / spd[n]
            got[n].append(pick)
            progressed = True
            break
        if not progressed:
            stuck = pending[:]
            break
    return {n: (free_at[n], held[n] / 1000, got[n]) for n in free_at}, stuck


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--l1-gb", type=float, default=5.9, help="laptop 1 limit (runs master + dashboard); 5.9 measured 18 Dec")
    ap.add_argument("--l2-gb", type=float, default=9.5, help="laptop 2 limit (nothing else open)")
    ap.add_argument("--third-gb", type=float, default=1.5, help="third laptop limit (4-6 GB RAM)")
    ap.add_argument("--third-speed", type=float, default=0.8, help="third laptop speed vs i7-7600U")
    a = ap.parse_args()

    t, size = measured()
    est, ratio, both = region_times(t, size)
    lines = []
    out = lambda s="": (print(s), lines.append(s))
    total_work = sum(v[0] for v in est.values())
    out("Prediction of the full-size first plan (60,333 villages, 22 regions, flood 27 Aug 2022)")
    out(f"measured laptop/desktop time ratio: {ratio:.2f} (from regions {sorted(both)})")
    out(f"regions measured on the laptop: {sorted(r for r in est if est[r][1] == 'measured')}; others estimated")
    out(f"total work on ONE laptop: {total_work:.0f} s = {total_work / 60:.1f} min; full table {sum(size.values()) * ROW_MB / 1000:.2f} GB")
    out()
    out(f"{'region':>6} {'villages':>8} {'GB':>5} {'laptop s':>9}  source")
    for r in sorted(size, key=lambda r: -size[r]):
        out(f"{r:>6} {size[r]:>8,} {size[r] * ROW_MB / 1000:>5.2f} {est[r][0]:>9.1f}  {est[r][1]}")

    scenarios = [
        ("2 laptops, limits as expected", [("laptop1", a.l1_gb, 1.0), ("laptop2", a.l2_gb, 1.0)]),
        ("2 laptops, laptop 2 only 8 GB", [("laptop1", a.l1_gb, 1.0), ("laptop2", 8.0, 1.0)]),
        ("2 laptops + third (small) laptop", [("laptop1", a.l1_gb, 1.0), ("laptop2", a.l2_gb, 1.0),
                                              ("laptop3", a.third_gb, a.third_speed)]),
        ("2 laptops + third, laptop 2 only 8 GB", [("laptop1", a.l1_gb, 1.0), ("laptop2", 8.0, 1.0),
                                                   ("laptop3", a.third_gb, a.third_speed)]),
        ("no memory limits (time only, 2 laptops)", [("laptop1", 99, 1.0), ("laptop2", 99, 1.0)]),
    ]
    for title, nodes in scenarios:
        res, stuck = simulate(est, size, nodes)
        out()
        out(f"== {title}: " + ", ".join(f"{n} {g:g} GB x{s:g}" for n, g, s in nodes))
        for n, (fin, gb, regs) in res.items():
            out(f"   {n:8} busy until {fin / 60:5.1f} min, holds {gb:5.2f} GB, regions {regs}")
        if stuck:
            out(f"   DOES NOT FIT: regions {stuck} ({sum(size[r] for r in stuck) * ROW_MB / 1000:.2f} GB) fit in no worker -> master stalls")
        else:
            out(f"   predicted first plan: {max(v[0] for v in res.values()) / 60:.1f} min (+ setup and network)")

    os.makedirs(os.path.join(ROOT, "results", "simulation"), exist_ok=True)
    with open(os.path.join(ROOT, "results", "simulation", "schedule_prediction.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
