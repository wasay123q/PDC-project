"""Stage 0, step 4: write compact binary files for the C++ programs.

All integers are little-endian.

graph.bin   b"FGR1", n:u32, m:u32, offsets:u32[n+1], targets:u32[m], weights_ds:u32[m]
            Road network in CSR form (all roads, flooded or not). Edge e goes from the
            node whose offset range contains e to targets[e]; weight in deciseconds.
flood_<date>.bin   b"FFL1", m:u32, closed:u8[m]   (1 = edge under flood water that date)
points.bin  b"FPT1", N:u32, D:u32, node:u32[N], pop:u32[N], district:u16[N]
            Depots are points 0..D-1. The remaining points follow in a fixed random
            order (seed 42), so the first K points of the file form a random sample.
edge_map.npz  CSR edge -> original segment index (for Python analysis of results).
"""
import os, sys
import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PREP = os.path.join(ROOT, "data_flood", "prepared")


def main():
    r = np.load(os.path.join(PREP, "roads_raw.npz"))
    u, v, w = r["u"].astype(np.int64), r["v"].astype(np.uint32), r["w_ds"].astype(np.uint32)
    n = len(r["lon"])
    order = np.argsort(u, kind="stable")                    # CSR edge e = original segment order[e]
    offsets = np.zeros(n + 1, dtype=np.uint32)
    np.cumsum(np.bincount(u, minlength=n), out=offsets[1:])
    with open(os.path.join(PREP, "graph.bin"), "wb") as f:
        f.write(b"FGR1"); np.array([n, len(u)], dtype="<u4").tofile(f)
        offsets.astype("<u4").tofile(f); v[order].astype("<u4").tofile(f); w[order].astype("<u4").tofile(f)
    np.savez(os.path.join(PREP, "edge_map.npz"), csr_to_segment=order)
    print(f"graph.bin: {n:,} nodes, {len(u):,} edges")

    fl_path = os.path.join(PREP, "flooded.npz")
    if os.path.exists(fl_path):
        fl = np.load(fl_path)
        for date in fl.files:
            closed = fl[date][order].astype(np.uint8)
            with open(os.path.join(PREP, f"flood_{date}.bin"), "wb") as f:
                f.write(b"FFL1"); np.array([len(closed)], dtype="<u4").tofile(f); closed.tofile(f)
            print(f"flood_{date}.bin: {int(closed.sum()):,} closed edges")

    p = np.load(os.path.join(PREP, "points.npz"))
    N, depots = len(p["pop"]), p["depots"]
    rest = np.setdiff1d(np.arange(N), depots)
    rest = rest[np.random.default_rng(42).permutation(len(rest))]
    perm = np.concatenate([depots, rest])                    # file order -> points.npz index
    with open(os.path.join(PREP, "points.bin"), "wb") as f:
        f.write(b"FPT1"); np.array([N, len(depots)], dtype="<u4").tofile(f)
        p["node"][perm].astype("<u4").tofile(f)
        np.rint(p["pop"][perm]).astype("<u4").tofile(f)
        p["district"][perm].astype("<u2").tofile(f)
    np.savez(os.path.join(PREP, "points_order.npz"), file_to_points=perm)
    print(f"points.bin: {N:,} points, {len(depots)} depots first")


if __name__ == "__main__":
    sys.exit(main())
