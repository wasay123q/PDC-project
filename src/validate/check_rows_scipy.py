"""Independent check of the C++ travel-time table against SciPy's Dijkstra.

Runs table_seq on the CONTRACTED graph, dumps the first R rows, then recomputes the
same rows with SciPy on the ORIGINAL (uncontracted) graph with the same flood closures.
Every value must be identical (integer deciseconds; unreachable = INF).

Usage: python src/validate/check_rows_scipy.py [DATE|none] [POINTS] [ROWS]
"""
import os, subprocess, sys
import numpy as np
from scipy.sparse import csr_matrix
from scipy.sparse.csgraph import dijkstra

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PREP = os.path.join(ROOT, "data_flood", "prepared")
INF = 0xFFFFFFFF


def read_u32(f, n):
    return np.frombuffer(f.read(4 * n), dtype="<u4")


def main():
    date = sys.argv[1] if len(sys.argv) > 1 else "none"
    K = int(sys.argv[2]) if len(sys.argv) > 2 else 5000
    R = int(sys.argv[3]) if len(sys.argv) > 3 else 5
    dump = os.path.join(PREP, "check_rows.bin")
    exe = os.path.join(ROOT, "build", "table_seq.exe")
    subprocess.run([exe, "--flood", date, "--points", str(K), "--rows", str(R), "--contracted",
                    "--dump", dump, "--data", PREP], check=True)
    cpp = np.fromfile(dump, dtype="<u4").reshape(R, K)

    with open(os.path.join(PREP, "graph.bin"), "rb") as f:
        assert f.read(4) == b"FGR1"
        n, m = read_u32(f, 2)
        off, to, w = read_u32(f, n + 1), read_u32(f, m), read_u32(f, m).astype(np.float64)
    if date != "none":
        with open(os.path.join(PREP, f"flood_{date}.bin"), "rb") as f:
            assert f.read(4) == b"FFL1"; read_u32(f, 1)
            closed = np.frombuffer(f.read(m), dtype=np.uint8).astype(bool)
        w[closed] = np.inf
    src = np.repeat(np.arange(n), np.diff(off))
    ok = np.isfinite(w)
    G = csr_matrix((w[ok], (src[ok], to[ok])), shape=(n, n))
    with open(os.path.join(PREP, "points.bin"), "rb") as f:
        assert f.read(4) == b"FPT1"; N, D = read_u32(f, 2); node = read_u32(f, N)[:K]
    d = dijkstra(G, directed=True, indices=node[:R])[:, node]
    ref = np.where(np.isfinite(d), d, INF).astype(np.uint64)
    diff = int((ref != cpp.astype(np.uint64)).sum())
    print(f"compared {R} rows x {K} points: {diff} differences "
          f"({'IDENTICAL' if diff == 0 else 'MISMATCH'})")
    os.remove(dump)
    return 0 if diff == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
