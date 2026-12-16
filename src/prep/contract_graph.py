"""Stage 0, step 5: contract degree-2 chains of the road graph for one flood date.

Most OpenStreetMap nodes are shape points in the middle of a road: they have exactly
two neighbours and no delivery point. Replacing every such chain by one edge (with the
summed travel time) gives a much smaller graph with exactly the same shortest-path
times between the remaining junctions. Flooded segments are removed first.

A node is kept ("junction") if it has a delivery point, or is not a simple pass-through:
  two-way pass-through: in-neighbours == out-neighbours == {a, b}, a != b
  one-way pass-through: exactly one in-edge (from a) and one out-edge (to b), a != b
Kept junctions are renumbered in a spatial (Morton) order so nearby junctions are close
in memory, which makes Dijkstra more cache-friendly.

Usage: python src/prep/contract_graph.py DATE|none
Output: data_flood/prepared/graph_<DATE>.bin and points_<DATE>.bin (formats as in
export_binary.py; points are in the same file order as points.bin).
"""
import os, sys, time
import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PREP = os.path.join(ROOT, "data_flood", "prepared")


def morton(x, y, bits=16):
    xi = ((x - x.min()) / (np.ptp(x) + 1e-12) * (2 ** bits - 1)).astype(np.uint64)
    yi = ((y - y.min()) / (np.ptp(y) + 1e-12) * (2 ** bits - 1)).astype(np.uint64)
    z = np.zeros_like(xi)
    for b in range(bits):
        z |= ((xi >> np.uint64(b)) & np.uint64(1)) << np.uint64(2 * b)
        z |= ((yi >> np.uint64(b)) & np.uint64(1)) << np.uint64(2 * b + 1)
    return z


def main():
    date = sys.argv[1] if len(sys.argv) > 1 else "none"
    t0 = time.time()
    r = np.load(os.path.join(PREP, "roads_raw.npz"))
    u, v, w = r["u"].astype(np.int64), r["v"].astype(np.int64), r["w_ds"].astype(np.int64)
    n = len(r["lon"])
    if date != "none":
        open_ = ~np.load(os.path.join(PREP, "flooded.npz"))[date]
        u, v, w = u[open_], v[open_], w[open_]
    keep = u != v
    u, v, w = u[keep], v[keep], w[keep]

    # Delivery-point junctions must survive contraction
    p = np.load(os.path.join(PREP, "points.npz"))
    perm = np.load(os.path.join(PREP, "points_order.npz"))["file_to_points"]
    pnode = p["node"][perm].astype(np.int64)                     # in points.bin file order

    # CSR (out) and in-neighbour info
    order = np.argsort(u, kind="stable")
    U, V, W = u[order], v[order], w[order]
    off = np.zeros(n + 1, dtype=np.int64); np.cumsum(np.bincount(U, minlength=n), out=off[1:])
    outdeg = np.diff(off); indeg = np.bincount(v, minlength=n)

    # Pass-through test. For two-way: 2 in, 2 out, same two neighbours.
    o1 = np.where(outdeg >= 1, V[np.minimum(off[:-1], len(V) - 1)], -1)
    o2 = np.where(outdeg >= 2, V[np.minimum(off[:-1] + 1, len(V) - 1)], -2)
    io = np.argsort(v, kind="stable"); ioff = np.zeros(n + 1, dtype=np.int64)
    np.cumsum(indeg, out=ioff[1:]); IU = u[io]
    i1 = np.where(indeg >= 1, IU[np.minimum(ioff[:-1], len(IU) - 1)], -1)
    i2 = np.where(indeg >= 2, IU[np.minimum(ioff[:-1] + 1, len(IU) - 1)], -2)
    two_way = (outdeg == 2) & (indeg == 2) & (o1 != o2) & (
        ((i1 == o1) & (i2 == o2)) | ((i1 == o2) & (i2 == o1)))
    one_way = (outdeg == 1) & (indeg == 1) & (o1 != i1)
    passthrough = two_way | one_way
    passthrough[pnode] = False
    used = (outdeg + indeg) > 0
    junction = used & ~passthrough
    junction[pnode] = True              # keep points even if flooding left them with no road at all
    print(f"{date}: {n:,} nodes -> {int(junction.sum()):,} junctions "
          f"({int(passthrough.sum()):,} pass-through removed)", flush=True)

    # Walk every edge out of every junction through pass-through nodes.
    eu, ev, ew = [], [], []
    J = np.flatnonzero(junction)
    offl, Vl, Wl, o1l, o2l, pt = off.tolist(), V.tolist(), W.tolist(), o1.tolist(), o2.tolist(), passthrough.tolist()
    for a in J.tolist():
        for e in range(offl[a], offl[a + 1]):
            prev, x, total = a, Vl[e], Wl[e]
            steps = 0
            while pt[x] and steps < 1_000_000:
                nxt = o2l[x] if o1l[x] == prev else o1l[x]                  # the other neighbour
                k = offl[x] if Vl[offl[x]] == nxt else offl[x] + 1          # edge x -> nxt
                total += Wl[k]; prev, x = x, nxt; steps += 1
            if x != a:
                eu.append(a); ev.append(x); ew.append(total)
    eu, ev, ew = np.array(eu), np.array(ev), np.array(ew)

    # Keep the fastest of parallel edges, renumber junctions in Morton order.
    key = eu * n + ev
    srt = np.lexsort((ew, key)); first = np.ones(len(srt), dtype=bool)
    first[1:] = key[srt][1:] != key[srt][:-1]
    eu, ev, ew = eu[srt][first], ev[srt][first], ew[srt][first]
    zo = np.argsort(morton(r["lon"][J], r["lat"][J]), kind="stable")
    new_id = np.full(n, -1, dtype=np.int64); new_id[J[zo]] = np.arange(len(J))
    a, b = new_id[eu], new_id[ev]
    o = np.argsort(a, kind="stable"); a, b, c = a[o], b[o], ew[o]
    nn = len(J)
    coff = np.zeros(nn + 1, dtype=np.uint32); np.cumsum(np.bincount(a, minlength=nn), out=coff[1:])
    with open(os.path.join(PREP, f"graph_{date}.bin"), "wb") as f:
        f.write(b"FGR1"); np.array([nn, len(a)], dtype="<u4").tofile(f)
        coff.astype("<u4").tofile(f); b.astype("<u4").tofile(f); c.astype("<u4").tofile(f)
    with open(os.path.join(PREP, f"points_{date}.bin"), "wb") as f:
        f.write(b"FPT1"); np.array([len(pnode), len(p["depots"])], dtype="<u4").tofile(f)
        new_id[pnode].astype("<u4").tofile(f)
        np.rint(p["pop"][perm]).astype("<u4").tofile(f)
        p["district"][perm].astype("<u2").tofile(f)
    np.save(os.path.join(PREP, f"junction_ids_{date}.npy"), J[zo])  # new id -> raw node id
    print(f"{date}: contracted graph {nn:,} nodes, {len(a):,} edges ({time.time() - t0:.0f} s)")


if __name__ == "__main__":
    sys.exit(main())
