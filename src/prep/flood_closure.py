"""Stage 0, step 2: mark road segments closed by 2022 flood water.

Reads the UNOSAT flood geodatabase (data_flood/FL20220808PAK.gdb) and, for each
flood date (scenario), tests the midpoint of every road segment against the
FloodExtent polygons. Segments are short (about 49 m on average), so the
midpoint test is a close approximation of "this piece of road is under water".
Permanent water (rivers, lakes: the WaterExtent layers) is NOT treated as flood.

Output: data_flood/prepared/flooded.npz with one boolean array per scenario,
aligned with the directed segments in roads_raw.npz.
"""
import os, sys, time
import numpy as np
import pyogrio
from pyogrio.raw import read
import shapely

# GDAL otherwise re-sorts the ~160,000 parts of each flood polygon on read (about 4 minutes per date).
pyogrio.set_gdal_config_options({"OGR_ORGANIZE_POLYGONS": "SKIP"})

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DATA = os.path.join(ROOT, "data_flood")
GDB = os.path.join(DATA, "FL20220808PAK.gdb")
PREP = os.path.join(DATA, "prepared")

# scenario name -> FloodExtent layer in the UNOSAT geodatabase
SCENARIOS = {
    "2022-08-06": "S1_20220806_FloodExtent_Sindh",
    "2022-08-15": "S1_20220815_FloodExtent_SindhProvince",
    "2022-08-27": "S1_20220827_FloodExtent_Sindh_Balochistan",
    "2022-08-31": "S2_20220831_FloodExtent_Sindh",
}


def load_flood(layer):
    """Flood polygons in spatial indexes, without GDAL's slow polygon re-sorting.

    With OGR_ORGANIZE_POLYGONS=SKIP every ring comes back as its own polygon. Esri stores
    outer rings clockwise and holes (dry islands inside the water) counter-clockwise, so the
    ring direction tells them apart: a point is flooded if it is inside an outer ring and
    not inside a hole.
    """
    wkb = read(GDB, layer=layer, columns=[])[2]          # (meta, fids, geometry, fields)
    parts = shapely.get_parts(shapely.force_2d(shapely.from_wkb(wkb)))
    hole = shapely.is_ccw(shapely.get_exterior_ring(parts))
    return shapely.STRtree(parts[~hole]), shapely.STRtree(parts[hole]), int((~hole).sum()), int(hole.sum())


def flooded_points(outer, holes, x, y, chunk=500_000):
    """True where point (x, y) is inside flood water (inside an outer ring, not in a hole)."""
    mask = np.zeros(len(x), dtype=bool)
    for s in range(0, len(x), chunk):
        pts = shapely.points(x[s:s + chunk], y[s:s + chunk])
        inside = np.zeros(len(pts), dtype=bool)
        inside[outer.query(pts, predicate="within")[0]] = True
        inside[holes.query(pts, predicate="within")[0]] = False
        mask[s:s + chunk] = inside
        print(f"    {min(s + chunk, len(x)):,}/{len(x):,} points tested", flush=True)
    return mask


def main():
    r = np.load(os.path.join(PREP, "roads_raw.npz"))
    u, v, w = r["u"], r["v"], r["w_ds"]
    lon, lat = r["lon"], r["lat"]
    mx, my = (lon[u] + lon[v]) / 2, (lat[u] + lat[v]) / 2
    la1, la2, dlo = np.radians(lat[u]), np.radians(lat[v]), np.radians(lon[v] - lon[u])
    h = np.sin((la2 - la1) / 2) ** 2 + np.cos(la1) * np.cos(la2) * np.sin(dlo / 2) ** 2
    seg_km = 12742.0 * np.arcsin(np.sqrt(h))
    only = sys.argv[1:]                                   # optional: run only these dates
    path = os.path.join(PREP, "flooded.npz")
    out = dict(np.load(path)) if os.path.exists(path) else {}
    for name, layer in SCENARIOS.items():
        if only and name not in only:
            continue
        t0 = time.time()
        outer, holes, n_out, n_hole = load_flood(layer)
        print(f"{name}: loaded {n_out:,} flood polygons and {n_hole:,} dry holes in {time.time() - t0:.0f} s", flush=True)
        # Two-way roads appear twice (one per direction) with the same midpoint: test each once.
        key = np.minimum(u, v).astype(np.int64) * (len(lon) + 1) + np.maximum(u, v)
        _, first, back = np.unique(key, return_index=True, return_inverse=True)
        mask = flooded_points(outer, holes, mx[first], my[first])[back]
        out[name] = mask
        print(f"{name}: {int(mask.sum()):,} of {len(mask):,} directed segments flooded "
              f"({mask.mean():.1%}), about {seg_km[mask].sum() / 2:,.0f} road km, {time.time() - t0:.0f} s", flush=True)
        np.savez(path, **out)


if __name__ == "__main__":
    sys.exit(main())
