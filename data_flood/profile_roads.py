"""Workload profiling for the flood-relief routing project.

Reads the OpenStreetMap extract for Pakistan, builds the drivable road graph for
Sindh, counts settlements, and times single-source shortest-path searches.
Output: profile_output.json (used in the Part 1 design report).
"""
import json, math, os, random, time
import numpy as np
import osmium
from scipy.sparse import csr_matrix
from scipy.sparse.csgraph import dijkstra, connected_components

HERE = os.path.dirname(os.path.abspath(__file__))
PBF = os.path.join(HERE, "osm", "pakistan-latest.osm.pbf")
SINDH = (66.4, 23.6, 71.2, 28.6)          # lon_min, lat_min, lon_max, lat_max (approx. bounding box)
SPEED_KMH = {"motorway": 100, "trunk": 80, "primary": 65, "secondary": 50, "tertiary": 40,
             "unclassified": 30, "residential": 25, "track": 15}
for k in list(SPEED_KMH):
    SPEED_KMH[k + "_link"] = SPEED_KMH[k] * 0.8


def inside(lon, lat, box):
    return box[0] <= lon <= box[2] and box[1] <= lat <= box[3]


def hav_km(a, b):
    lon1, lat1, lon2, lat2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((lat2 - lat1) / 2) ** 2 + math.cos(lat1) * math.cos(lat2) * math.sin((lon2 - lon1) / 2) ** 2
    return 12742 * math.asin(math.sqrt(h))


class H(osmium.SimpleHandler):
    def __init__(self):
        super().__init__()
        self.pk_ways = 0; self.pk_km = 0.0
        self.places_pk = {}; self.places_sindh = {}
        self.idx = {}; self.coords = []
        self.src = []; self.dst = []; self.w = []

    def node(self, n):
        p = n.tags.get("place")
        if p in ("city", "town", "village", "hamlet"):
            self.places_pk[p] = self.places_pk.get(p, 0) + 1
            if inside(n.location.lon, n.location.lat, SINDH):
                self.places_sindh[p] = self.places_sindh.get(p, 0) + 1

    def way(self, w):
        hw = w.tags.get("highway")
        if hw not in SPEED_KMH:
            return
        try:
            pts = [(nd.ref, nd.lon, nd.lat) for nd in w.nodes]
        except osmium.InvalidLocationError:
            return
        self.pk_ways += 1
        oneway = w.tags.get("oneway") == "yes"
        v = SPEED_KMH[hw]
        for (r1, x1, y1), (r2, x2, y2) in zip(pts, pts[1:]):
            km = hav_km((x1, y1), (x2, y2))
            self.pk_km += km
            if not (inside(x1, y1, SINDH) and inside(x2, y2, SINDH)):
                continue
            a = self.idx.setdefault(r1, len(self.coords))
            if a == len(self.coords): self.coords.append((x1, y1))
            b = self.idx.setdefault(r2, len(self.coords))
            if b == len(self.coords): self.coords.append((x2, y2))
            sec = km / v * 3600
            self.src.append(a); self.dst.append(b); self.w.append(sec)
            if not oneway:
                self.src.append(b); self.dst.append(a); self.w.append(sec)


t0 = time.time()
h = H()
h.apply_file(PBF, locations=True)
t_parse = time.time() - t0

n = len(h.coords)
G = csr_matrix((np.array(h.w, dtype=np.float64), (np.array(h.src), np.array(h.dst))), shape=(n, n))
ncomp, labels = connected_components(G, directed=True, connection="weak")
big = np.argmax(np.bincount(labels))
in_big = np.flatnonzero(labels == big)

random.seed(42)
sources = random.sample(list(in_big), 20)
t1 = time.time()
for s in sources:
    d = dijkstra(G, directed=True, indices=s)
t_dij = (time.time() - t1) / len(sources)

graph_mb = (G.data.nbytes + G.indices.nbytes + G.indptr.nbytes) / 1e6
res = {
    "pbf_mb": round(os.path.getsize(PBF) / 1e6, 1),
    "parse_seconds": round(t_parse, 1),
    "pakistan_drivable_ways": h.pk_ways,
    "pakistan_drivable_km": round(h.pk_km),
    "places_pakistan": h.places_pk,
    "places_sindh": h.places_sindh,
    "sindh_graph_nodes": n,
    "sindh_graph_directed_edges": len(h.w),
    "sindh_largest_component_nodes": int(in_big.size),
    "sindh_graph_csr_mb": round(graph_mb, 1),
    "dijkstra_seconds_per_source_scipy_1thread": round(t_dij, 3),
}
json.dump(res, open(os.path.join(HERE, "profile_output.json"), "w"), indent=1)
print(json.dumps(res, indent=1))
