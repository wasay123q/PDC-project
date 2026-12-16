"""Stage 0, step 3: delivery points, districts and depots.

Delivery points: Kontur Population (June 2022, before the floods) 400 m H3
hexagons inside Sindh with at least MIN_POP people (default 75 -> about
60,000 points covering ~98.5% of Sindh's population).
District: geoBoundaries ADM2 polygon containing the point.
Depot: the most populous point of each district (stand-in for the district
headquarters town; a stated assumption).
Snapping: each point is attached to the nearest junction of the largest
connected part of the (unflooded) road network.

Output: data_flood/prepared/points.npz
"""
import json, os, sys, time
import numpy as np
import h3
import shapely
from shapely.geometry import shape
from pyogrio.raw import read
from scipy.sparse import csr_matrix
from scipy.sparse.csgraph import connected_components
from scipy.spatial import cKDTree

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DATA = os.path.join(ROOT, "data_flood")
PREP = os.path.join(DATA, "prepared")
MIN_POP = float(sys.argv[1]) if len(sys.argv) > 1 else 75.0


def km_xy(lon, lat, lat0=26.0):
    """Equirectangular projection to kilometres (accurate enough for nearest-node search)."""
    return np.column_stack([lon * 111.32 * np.cos(np.radians(lat0)), lat * 110.57])


def main():
    t0 = time.time()
    adm1 = json.load(open(os.path.join(DATA, "boundaries", "PAK_ADM1.geojson")))
    sindh = shape([f for f in adm1["features"] if f["properties"]["shapeName"] == "Sindh"][0]["geometry"])

    fields = read(os.path.join(DATA, "population", "kontur_population_PK_20220630.gpkg"), read_geometry=False)[-1]
    hexes, pop = fields[0], fields[1].astype(np.float64)
    ll = np.array([h3.cell_to_latlng(c) for c in hexes])
    lat, lon = ll[:, 0], ll[:, 1]
    ins = shapely.contains_xy(sindh, lon, lat) & (pop >= MIN_POP)
    hexes, pop, lat, lon = hexes[ins], pop[ins], lat[ins], lon[ins]
    print(f"points: {len(pop):,} hexagons with >= {MIN_POP:g} people, {pop.sum() / 1e6:.1f} M people", flush=True)

    # District of each point
    adm2 = json.load(open(os.path.join(DATA, "boundaries", "PAK_ADM2.geojson")))
    dists = [(f["properties"]["shapeName"], shape(f["geometry"])) for f in adm2["features"]
              if shape(f["geometry"]).representative_point().within(sindh)]
    district = np.full(len(pop), -1, dtype=np.int32)
    for i, (_, g) in enumerate(dists):
        district[shapely.contains_xy(g, lon, lat) & (district < 0)] = i
    if (district < 0).any():                       # points on a border gap: nearest district centre
        cen = np.array([[g.centroid.x, g.centroid.y] for _, g in dists])
        miss = np.flatnonzero(district < 0)
        district[miss] = cKDTree(cen).query(np.column_stack([lon[miss], lat[miss]]))[1]
    names = np.array([n for n, _ in dists])
    print(f"districts: {len(names)} in Sindh", flush=True)

    # Snap to the largest connected part of the road network
    r = np.load(os.path.join(PREP, "roads_raw.npz"))
    n = len(r["lon"])
    g = csr_matrix((np.ones(len(r["u"]), dtype=np.int8), (r["u"], r["v"])), shape=(n, n))
    _, comp = connected_components(g, directed=True, connection="weak")
    main_comp = np.flatnonzero(comp == np.bincount(comp).argmax())
    tree = cKDTree(km_xy(r["lon"][main_comp], r["lat"][main_comp]))
    snap_km, idx = tree.query(km_xy(lon, lat))
    node = main_comp[idx].astype(np.uint32)
    print(f"snapping: median {np.median(snap_km):.2f} km, 95th pct {np.percentile(snap_km, 95):.2f} km, "
          f"max {snap_km.max():.1f} km", flush=True)

    # Depot = most populous point per district
    depots = np.array([np.flatnonzero(district == d)[np.argmax(pop[district == d])]
                       for d in range(len(names)) if (district == d).any()], dtype=np.int32)

    np.savez(os.path.join(PREP, "points.npz"), h3=hexes, lon=lon, lat=lat, pop=pop, district=district,
             district_names=names, node=node, snap_km=snap_km, depots=depots, min_pop=MIN_POP)
    print(f"depots: {len(depots)}; saved points.npz ({time.time() - t0:.0f} s)")
    per = np.bincount(district, minlength=len(names))
    for d in np.argsort(-per)[:5]:
        print(f"   {names[d]:<22} {per[d]:6,} points")


if __name__ == "__main__":
    sys.exit(main())
