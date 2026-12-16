"""Stage 0, step 1: OpenStreetMap -> raw Sindh road segments.

Reads data_flood/osm/pakistan-latest.osm.pbf and keeps every drivable road
segment whose endpoints lie inside Sindh (polygon from geoBoundaries ADM1,
buffered by ~10 km so roads that briefly leave the province stay connected).

Output: data_flood/prepared/roads_raw.npz with one row per directed segment:
    u, v        node indices (0..n-1)
    w_ds        travel time in deciseconds (integer, so shortest paths are exact)
    hw          road class index (see HW_CLASSES)
    way_id      OpenStreetMap way id (used to group flooded segments into roads)
    bridge      1 if the way is tagged as a bridge
and node arrays lon, lat, osm_id.
"""
import json, math, os, sys, time
from array import array
import numpy as np
import osmium
import shapely
from shapely.geometry import shape

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DATA = os.path.join(ROOT, "data_flood")
PBF = os.path.join(DATA, "osm", "pakistan-latest.osm.pbf")
OUT = os.path.join(DATA, "prepared")

# Road classes and assumed free-flow speeds (km/h). Links run at 80% of their road.
SPEED = {"motorway": 100, "trunk": 80, "primary": 65, "secondary": 50, "tertiary": 40,
         "unclassified": 30, "residential": 25, "track": 15}
HW_CLASSES = list(SPEED) + [k + "_link" for k in SPEED]
HW_INDEX = {k: i for i, k in enumerate(HW_CLASSES)}
SPEED_ALL = {**SPEED, **{k + "_link": v * 0.8 for k, v in SPEED.items()}}


def hav_km(x1, y1, x2, y2):
    lon1, lat1, lon2, lat2 = map(math.radians, (x1, y1, x2, y2))
    h = math.sin((lat2 - lat1) / 2) ** 2 + math.cos(lat1) * math.cos(lat2) * math.sin((lon2 - lon1) / 2) ** 2
    return 12742.0 * math.asin(math.sqrt(h))


class Collector(osmium.SimpleHandler):
    """Collects segments inside a bounding box; exact polygon test happens later, vectorised."""

    def __init__(self, bbox):
        super().__init__()
        self.bbox = bbox
        self.r1, self.r2 = array("q"), array("q")
        self.x1, self.y1, self.x2, self.y2 = array("d"), array("d"), array("d"), array("d")
        self.km, self.hw, self.wayid, self.ow, self.br = array("d"), array("B"), array("q"), array("B"), array("B")

    def way(self, w):
        hw = w.tags.get("highway")
        if hw not in SPEED_ALL:
            return
        try:
            pts = [(nd.ref, nd.lon, nd.lat) for nd in w.nodes]
        except osmium.InvalidLocationError:
            return
        x0, y0, x9, y9 = self.bbox
        ow = w.tags.get("oneway") in ("yes", "1", "true")
        br = 1 if w.tags.get("bridge") not in (None, "no") else 0
        h = HW_INDEX[hw]
        for (a, xa, ya), (b, xb, yb) in zip(pts, pts[1:]):
            if not (x0 <= xa <= x9 and y0 <= ya <= y9 and x0 <= xb <= x9 and y0 <= yb <= y9):
                continue
            self.r1.append(a); self.r2.append(b)
            self.x1.append(xa); self.y1.append(ya); self.x2.append(xb); self.y2.append(yb)
            self.km.append(hav_km(xa, ya, xb, yb)); self.hw.append(h)
            self.wayid.append(w.id); self.ow.append(ow); self.br.append(br)


def main():
    os.makedirs(OUT, exist_ok=True)
    adm1 = json.load(open(os.path.join(DATA, "boundaries", "PAK_ADM1.geojson")))
    sindh = shape([f for f in adm1["features"] if f["properties"]["shapeName"] == "Sindh"][0]["geometry"])
    area = sindh.buffer(0.1)                       # ~10 km margin
    t0 = time.time()
    c = Collector(area.bounds)
    c.apply_file(PBF, locations=True)
    print(f"parsed OSM in {time.time() - t0:.0f} s, {len(c.r1):,} segments in bounding box", flush=True)

    x1, y1, x2, y2 = (np.frombuffer(a, dtype=np.float64) for a in (c.x1, c.y1, c.x2, c.y2))
    keep = shapely.contains_xy(area, x1, y1) & shapely.contains_xy(area, x2, y2)
    r1 = np.frombuffer(c.r1, dtype=np.int64)[keep]; r2 = np.frombuffer(c.r2, dtype=np.int64)[keep]
    km = np.frombuffer(c.km, dtype=np.float64)[keep]
    hw = np.frombuffer(c.hw, dtype=np.uint8)[keep]; way = np.frombuffer(c.wayid, dtype=np.int64)[keep]
    ow = np.frombuffer(c.ow, dtype=np.uint8)[keep].astype(bool); br = np.frombuffer(c.br, dtype=np.uint8)[keep]
    x1, y1, x2, y2 = x1[keep], y1[keep], x2[keep], y2[keep]

    # Renumber OSM node ids to 0..n-1
    osm_ids, inv = np.unique(np.concatenate([r1, r2]), return_inverse=True)
    u, v = inv[: len(r1)].astype(np.uint32), inv[len(r1):].astype(np.uint32)
    lon = np.empty(len(osm_ids)); lat = np.empty(len(osm_ids))
    lon[u], lat[u] = x1, y1
    lon[v], lat[v] = x2, y2

    speed = np.array([SPEED_ALL[HW_CLASSES[i]] for i in range(len(HW_CLASSES))])[hw]
    w_ds = np.maximum(1, np.rint(km / speed * 36000)).astype(np.uint32)   # deciseconds, at least 1

    # Directed segments: both directions unless one-way
    both = ~ow
    U = np.concatenate([u, v[both]]); V = np.concatenate([v, u[both]])
    W = np.concatenate([w_ds, w_ds[both]]); H = np.concatenate([hw, hw[both]])
    WAY = np.concatenate([way, way[both]]); BR = np.concatenate([br, br[both]])
    np.savez(os.path.join(OUT, "roads_raw.npz"), u=U, v=V, w_ds=W, hw=H, way_id=WAY, bridge=BR,
             lon=lon, lat=lat, osm_id=osm_ids, hw_classes=np.array(HW_CLASSES))
    print(f"nodes {len(osm_ids):,}  directed segments {len(U):,}  "
          f"road km {km.sum():,.0f}  bridges {int(br.sum()):,} segments  ({time.time() - t0:.0f} s total)")


if __name__ == "__main__":
    sys.exit(main())
