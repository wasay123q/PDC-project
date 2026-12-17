"""Builds the map layers the dashboard draws (run once after the data is prepared).

  python dashboard/build_layers.py            -> all flood dates
  python dashboard/build_layers.py 2022-08-27 -> one date

Writes dashboard/data/:
  points.json           per point (points.bin file order = the point ids the C++ programs use):
                        lon, lat, people, district; district names (depot d = district d's depot)
  districts.json        Sindh district outlines (geoBoundaries ADM2, simplified)
  flooded_<date>.json   flooded road segments as a flat list [lon1, lat1, lon2, lat2, ...]
"""
import json
import os
import sys

import numpy as np
import shapely

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREP = os.path.join(ROOT, "data_flood", "prepared")
OUT = os.path.join(ROOT, "dashboard", "data")


def main():
    os.makedirs(OUT, exist_ok=True)
    p = np.load(os.path.join(PREP, "points.npz"), allow_pickle=True)
    perm = np.load(os.path.join(PREP, "points_order.npz"))["file_to_points"]
    names = [str(n) for n in p["district_names"]]
    pts = {
        "lon": np.round(p["lon"][perm], 5).tolist(),
        "lat": np.round(p["lat"][perm], 5).tolist(),
        "pop": np.rint(p["pop"][perm]).astype(int).tolist(),
        "district": p["district"][perm].astype(int).tolist(),
        "district_names": names,
        "depots": len(p["depots"]),
    }
    with open(os.path.join(OUT, "points.json"), "w") as f:
        json.dump(pts, f, separators=(",", ":"))
    print(f"points.json: {len(perm):,} points")

    adm2 = json.load(open(os.path.join(ROOT, "data_flood", "boundaries", "PAK_ADM2.geojson"), encoding="utf-8"))
    feats = []
    for ft in adm2["features"]:
        name = ft["properties"].get("shapeName")
        if name not in names:
            continue
        geom = shapely.simplify(shapely.geometry.shape(ft["geometry"]), 0.004, preserve_topology=True)
        feats.append({"type": "Feature", "properties": {"name": name, "district": names.index(name)},
                      "geometry": shapely.geometry.mapping(geom)})
    with open(os.path.join(OUT, "districts.json"), "w") as f:
        json.dump({"type": "FeatureCollection", "features": feats}, f, separators=(",", ":"))
    print(f"districts.json: {len(feats)} districts")

    roads = np.load(os.path.join(PREP, "roads_raw.npz"))
    flooded = np.load(os.path.join(PREP, "flooded.npz"))
    dates = sys.argv[1:] or sorted(flooded.files)
    u, v, lon, lat = roads["u"], roads["v"], roads["lon"], roads["lat"]
    for date in dates:
        m = flooded[date]
        a, b = np.minimum(u[m], v[m]), np.maximum(u[m], v[m])
        key = np.unique(a.astype(np.int64) * len(lon) + b)          # one entry per undirected segment
        a, b = key // len(lon), key % len(lon)
        seg = np.round(np.stack([lon[a], lat[a], lon[b], lat[b]], axis=1), 4).ravel()
        with open(os.path.join(OUT, f"flooded_{date}.json"), "w") as f:
            json.dump(seg.tolist(), f, separators=(",", ":"))
        print(f"flooded_{date}.json: {len(key):,} road segments")


if __name__ == "__main__":
    main()
