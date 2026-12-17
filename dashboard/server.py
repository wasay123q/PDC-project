"""Dashboard web server (Python standard library only).

  python dashboard/server.py            -> open http://localhost:8000

It never computes anything itself: it shows what the master writes to results/live/
(status.json, plan.csv, cutoff.csv, assign.csv) and passes the operator's commands to the
master by appending a line to results/live/commands.txt. The C++ master/worker programs
are the engine and keep working (and logging) without it.
"""
import csv
import json
import os
import re
import sys
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIVE = os.path.join(ROOT, "results", "live")
STATIC = os.path.join(ROOT, "dashboard", "static")
DATA = os.path.join(ROOT, "dashboard", "data")
COMMAND = re.compile(r"^(close|open) \d+(,\d+)*$|^(capacity|iters) \d+$|^reset$")

_plan_cache = {"key": None, "body": None}


def read_plan():
    """Current plan as JSON: routes per region (point ids + arrival times), assignment, cut-off points."""
    paths = [os.path.join(LIVE, n) for n in ("plan.csv", "assign.csv", "cutoff.csv")]
    if not all(os.path.exists(p) for p in paths):
        return json.dumps({"ready": False}).encode()
    key = tuple(os.path.getmtime(p) for p in paths)
    if key == _plan_cache["key"]:
        return _plan_cache["body"]
    routes = {}
    with open(paths[0], newline="") as f:
        for r in csv.DictReader(f):
            reg = routes.setdefault(r["region"], {})
            stops = reg.setdefault(r["route"], [])
            stops.append([int(r["point"]), int(r["arrival_ds"])])
    assign = {"point": [], "region": [], "full_trips": [], "base_region": []}
    with open(paths[1], newline="") as f:
        for r in csv.DictReader(f):
            assign["point"].append(int(r["point"]))
            assign["region"].append(int(r["region"]))
            assign["full_trips"].append(int(r["full_trips"]))
            assign["base_region"].append(int(r["base_region"]))
    cut = {"point": [], "reason": []}
    with open(paths[2], newline="") as f:
        for r in csv.DictReader(f):
            cut["point"].append(int(r["point"]))
            cut["reason"].append(r["reason"])
    body = json.dumps({"ready": True,
                       "routes": {k: [v[i] for i in sorted(v, key=int)] for k, v in routes.items()},
                       "assign": assign, "cut": cut}, separators=(",", ":")).encode()
    _plan_cache.update(key=key, body=body)
    return body


class Handler(SimpleHTTPRequestHandler):
    def __init__(self, *a, **k):
        super().__init__(*a, directory=STATIC, **k)

    def log_message(self, fmt, *args):          # keep the console quiet (polling every second)
        if "/api/" not in str(args[0] if args else ""):
            super().log_message(fmt, *args)

    def send_body(self, body, ctype="application/json", status=200):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/api/status":
            p = os.path.join(LIVE, "status.json")
            try:
                with open(p, "rb") as f:
                    body = f.read()
                json.loads(body)
            except (OSError, ValueError):
                body = json.dumps({"phase": "offline"}).encode()
            return self.send_body(body)
        if path == "/api/plan":
            return self.send_body(read_plan())
        if path.startswith("/data/"):
            name = os.path.basename(path)
            p = os.path.join(DATA, name)
            if not re.fullmatch(r"[\w\-.]+\.json", name) or not os.path.exists(p):
                return self.send_body(b'{"error":"not found - run python dashboard/build_layers.py"}', status=404)
            with open(p, "rb") as f:
                return self.send_body(f.read())
        return super().do_GET()

    def do_POST(self):
        if self.path != "/api/command":
            return self.send_body(b'{"error":"not found"}', status=404)
        n = int(self.headers.get("Content-Length", 0))
        try:
            cmd = json.loads(self.rfile.read(n) or b"{}").get("cmd", "").strip()
        except ValueError:
            cmd = ""
        if not COMMAND.match(cmd):
            return self.send_body(json.dumps({"ok": False, "error": f"not a valid command: {cmd!r}"}).encode(), status=400)
        os.makedirs(LIVE, exist_ok=True)
        with open(os.path.join(LIVE, "commands.txt"), "a") as f:
            f.write(cmd + "\n")
        return self.send_body(json.dumps({"ok": True, "cmd": cmd}).encode())


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
    if not os.path.exists(os.path.join(DATA, "points.json")):
        print("map layers missing: run  python dashboard/build_layers.py  first")
    srv = ThreadingHTTPServer(("0.0.0.0", port), Handler)
    print(f"dashboard on http://localhost:{port}  (Ctrl+C to stop)")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
