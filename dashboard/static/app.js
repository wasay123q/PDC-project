// Flood-relief dashboard: polls the master's live status, draws the plan on a map, sends what-if commands.
"use strict";

const $ = (id) => document.getElementById(id);
const css = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
const fmt = (n) => (n == null || isNaN(n) ? "–" : Math.round(n).toLocaleString("en-US"));
const fmtM = (n) => (n >= 1e6 ? (n / 1e6).toFixed(2) + " M" : fmt(n));
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]));

const S = {
  pts: null, N: 0, D: 0, names: [],
  flood: null, floodSegs: null,
  status: null, planVersion: -1,
  region: null, baseRegion: null, fullTrips: null, firstArrival: null, cutReason: null,
  routes: {}, selected: null,
  workerColor: {}, proj: {},
};

// ---------- theme ----------
function applyTheme(t) {
  if (t) document.documentElement.setAttribute("data-theme", t);
  else document.documentElement.removeAttribute("data-theme");
  try { t ? localStorage.setItem("theme", t) : localStorage.removeItem("theme"); } catch (e) {}
  setTiles(); draw(); renderAll();
}
function isDark() {
  const t = document.documentElement.getAttribute("data-theme");
  if (t) return t === "dark";
  return window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches;
}
try { const t = localStorage.getItem("theme"); if (t) document.documentElement.setAttribute("data-theme", t); } catch (e) {}
$("theme").onclick = () => applyTheme(isDark() ? "light" : "dark");

// ---------- map ----------
let map = null, tiles = null, districtsLayer = null, canvas = null, ctx = null;
if (window.L) {
  map = L.map("map", { zoomSnap: 1, preferCanvas: true }).setView([25.9, 68.6], 7);
  canvas = document.createElement("canvas");
  canvas.style.cssText = "position:absolute;inset:0;z-index:450;pointer-events:none";
  $("map").appendChild(canvas);
  ctx = canvas.getContext("2d");
  map.on("move resize", draw);
  map.on("zoomstart", () => (canvas.style.opacity = 0));
  map.on("zoomend", () => { canvas.style.opacity = 1; draw(); });
  map.on("mousemove", onHover);
  map.on("mouseout", () => ($("tip").hidden = true));
  map.on("click", onClick);
} else {
  $("mapmsg").hidden = false;
  $("mapmsg").textContent = "Map library missing (dashboard/static/vendor/leaflet.js)";
}
function setTiles() {
  if (!map) return;
  if (tiles) map.removeLayer(tiles);
  tiles = L.tileLayer("https://tile.openstreetmap.org/{z}/{x}/{y}.png", {
    attribution: "&copy; OpenStreetMap contributors", maxZoom: 18, className: "basemap",
  }).addTo(map);
  if (districtsLayer) districtsLayer.setStyle({ color: css("--muted"), weight: 1, fill: false, opacity: 0.8 });
}
setTiles();

async function loadJSON(url) {
  const r = await fetch(url, { cache: "no-store" });
  if (!r.ok) throw new Error(url + " " + r.status);
  return r.json();
}

async function loadStatic() {
  try {
    S.pts = await loadJSON("/data/points.json");
  } catch (e) {
    $("mapmsg").hidden = false;
    $("mapmsg").textContent = "Map layers missing: run  python dashboard/build_layers.py";
    return;
  }
  S.N = S.pts.lon.length; S.D = S.pts.depots; S.names = S.pts.district_names;
  const sel = $("depotSel");
  sel.innerHTML = S.names.map((n, d) => `<option value="${d}">${d} · ${esc(n)}</option>`).join("");
  sel.onchange = () => selectRegion(+sel.value, true);
  if (map) {
    try {
      const g = await loadJSON("/data/districts.json");
      districtsLayer = L.geoJSON(g, { interactive: false, style: { color: css("--muted"), weight: 1, fill: false, opacity: 0.8 } }).addTo(map);
    } catch (e) {}
  }
  draw();
}

async function loadFlood(date) {
  S.flood = date; S.floodSegs = null;
  try { S.floodSegs = await loadJSON(`/data/flooded_${date}.json`); } catch (e) {}
  S.proj = {}; draw();
}

// Projected pixel coordinates are cached per zoom level; the view offset is applied when drawing.
function projected() {
  const z = map.getZoom();
  if (S.proj.z === z && S.proj.n === S.N) return S.proj;
  const px = new Float32Array(S.N), py = new Float32Array(S.N);
  for (let j = 0; j < S.N; j++) {
    const p = map.project([S.pts.lat[j], S.pts.lon[j]], z);
    px[j] = p.x; py[j] = p.y;
  }
  let fx = null, fy = null;
  if (S.floodSegs) {
    const n = S.floodSegs.length / 2;
    fx = new Float32Array(n); fy = new Float32Array(n);
    for (let i = 0; i < n; i++) {
      const p = map.project([S.floodSegs[2 * i + 1], S.floodSegs[2 * i]], z);
      fx[i] = p.x; fy[i] = p.y;
    }
  }
  S.proj = { z, n: S.N, px, py, fx, fy };
  return S.proj;
}

function draw() {
  if (!map || !ctx || !S.pts) return;
  const size = map.getSize(), dpr = window.devicePixelRatio || 1;
  if (canvas.width !== size.x * dpr || canvas.height !== size.y * dpr) {
    canvas.width = size.x * dpr; canvas.height = size.y * dpr;
    canvas.style.width = size.x + "px"; canvas.style.height = size.y + "px";
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, size.x, size.y);
  const P = projected(), o = map.getPixelBounds().min, W = size.x, H = size.y, z = map.getZoom();
  const inView = (x, y) => x > -10 && y > -10 && x < W + 10 && y < H + 10;

  if ($("showFlood").checked && P.fx) {
    ctx.strokeStyle = css("--flood"); ctx.lineWidth = z >= 10 ? 2.5 : 1.6; ctx.globalAlpha = 0.9;
    ctx.beginPath();
    for (let i = 0; i < P.fx.length; i += 2) {
      const x1 = P.fx[i] - o.x, y1 = P.fy[i] - o.y, x2 = P.fx[i + 1] - o.x, y2 = P.fy[i + 1] - o.y;
      if (!inView(x1, y1) && !inView(x2, y2)) continue;
      ctx.moveTo(x1, y1); ctx.lineTo(x2, y2);
    }
    ctx.stroke(); ctx.globalAlpha = 1;
  }

  const sel = S.selected, R = S.region, B = S.baseRegion, NR = runPoints();
  if ($("showPts").checked) {
    const r = z >= 11 ? 2.6 : z >= 9 ? 1.8 : 1.2;
    const layers = [[css("--served"), r, (j) => true], [css("--moved"), r + 0.8, (j) => B && R[j] >= 0 && B[j] >= 0 && R[j] !== B[j]],
                    [css("--sel"), r + 0.6, (j) => sel != null && R && R[j] === sel]];
    for (const [color, rad, keep] of layers) {
      ctx.fillStyle = color;
      for (let j = S.D; j < NR; j++) {
        if (S.cutReason && S.cutReason.has(j)) continue;
        if (!keep(j)) continue;
        const x = P.px[j] - o.x, y = P.py[j] - o.y;
        if (inView(x, y)) ctx.fillRect(x - rad, y - rad, 2 * rad, 2 * rad);
      }
    }
  }

  if (sel != null && S.routes[sel]) {                 // routes of the selected depot: depot -> stops -> depot
    ctx.strokeStyle = css("--sel"); ctx.lineWidth = 1.4; ctx.globalAlpha = 0.85;
    const dx = P.px[sel] - o.x, dy = P.py[sel] - o.y;
    ctx.beginPath();
    for (const route of S.routes[sel]) {
      ctx.moveTo(dx, dy);
      for (const [j] of route) ctx.lineTo(P.px[j] - o.x, P.py[j] - o.y);
      ctx.lineTo(dx, dy);
    }
    ctx.stroke(); ctx.globalAlpha = 1;
  }

  if (S.cutReason && $("showPts").checked) {          // cut-off villages: hollow rings (shape, not only colour)
    ctx.strokeStyle = css("--critical"); ctx.lineWidth = 1.5;
    const rr = z >= 9 ? 3.5 : 2.6;
    ctx.beginPath();
    for (const j of S.cutReason.keys()) {
      const x = P.px[j] - o.x, y = P.py[j] - o.y;
      if (!inView(x, y)) continue;
      ctx.moveTo(x + rr, y); ctx.arc(x, y, rr, 0, 2 * Math.PI);
    }
    ctx.stroke();
  }

  const closed = new Set((S.status && S.status.scenario && S.status.scenario.closed) || []);
  for (let d = 0; d < S.D; d++) {                     // depots: diamonds, closed ones red with a cross
    const x = P.px[d] - o.x, y = P.py[d] - o.y, s = d === sel ? 8 : 6;
    ctx.save(); ctx.translate(x, y); ctx.rotate(Math.PI / 4);
    ctx.fillStyle = closed.has(d) ? css("--critical") : css("--ink");
    ctx.strokeStyle = css("--surface"); ctx.lineWidth = 2;
    ctx.fillRect(-s / 2 - 1, -s / 2 - 1, s + 2, s + 2); ctx.strokeRect(-s / 2 - 1, -s / 2 - 1, s + 2, s + 2);
    ctx.restore();
    if (closed.has(d)) {
      ctx.strokeStyle = css("--surface"); ctx.lineWidth = 1.6; ctx.beginPath();
      ctx.moveTo(x - 3, y - 3); ctx.lineTo(x + 3, y + 3); ctx.moveTo(x + 3, y - 3); ctx.lineTo(x - 3, y + 3); ctx.stroke();
    }
    if (z >= 8 || d === sel) {
      ctx.font = (d === sel ? "600 " : "") + "12px system-ui, Segoe UI, sans-serif";
      ctx.lineWidth = 3; ctx.strokeStyle = css("--surface"); ctx.fillStyle = css("--ink");
      const label = `${d} ${S.names[d]}`;
      ctx.strokeText(label, x + 9, y + 4); ctx.fillText(label, x + 9, y + 4);
    }
  }
}

// The run may use only the first K villages (a random sample): draw just those.
function runPoints() {
  const k = S.status && S.status.points;
  return k && k <= S.N ? k : S.N;
}

function nearest(cx, cy) {
  if (!S.pts || !map) return null;
  const P = projected(), o = map.getPixelBounds().min;
  let best = null, bd = 100;                          // depots win within 10 px
  for (let d = 0; d < S.D; d++) {
    const dx = P.px[d] - o.x - cx, dy = P.py[d] - o.y - cy, q = dx * dx + dy * dy;
    if (q < bd) { bd = q; best = { kind: "depot", id: d }; }
  }
  if (best) return best;
  bd = 49;
  if (!$("showPts").checked) return null;
  for (let j = S.D, NR = runPoints(); j < NR; j++) {
    const dx = P.px[j] - o.x - cx, dy = P.py[j] - o.y - cy, q = dx * dx + dy * dy;
    if (q < bd) { bd = q; best = { kind: "point", id: j }; }
  }
  return best;
}

function regionInfo(d) {
  return S.status && S.status.regions ? S.status.regions[d] : null;
}

function tipHTML(h) {
  if (h.kind === "depot") {
    const d = h.id, r = regionInfo(d), closed = (S.status?.scenario?.closed || []).includes(d);
    let s = `<b>Depot ${d} · ${esc(S.names[d])}</b>`;
    if (closed) s += `<div style="color:var(--critical)">&#10005; CLOSED in this scenario</div>`;
    if (r) s += `<div class="m">${fmt(r.served || r.points)} villages · ${fmt(r.routes)} routes · ${r.hours ? r.hours.toFixed(0) : "–"} truck-h</div>` +
                `<div class="m">computed by ${esc(r.owner || "–")}${r.plan ? " · plan: " + esc(r.plan) : ""}</div>`;
    return s + `<div class="m">click to select</div>`;
  }
  const j = h.id, pop = S.pts.pop[j], dist = S.names[S.pts.district[j]];
  let s = `<b>${fmt(pop)} people</b> <span class="m">· ${esc(dist)} district</span>`;
  if (S.cutReason && S.cutReason.has(j)) return s + `<div style="color:var(--critical)">&#9888; CUT OFF: ${esc(S.cutReason.get(j))}</div>`;
  if (S.region && S.region[j] >= 0) {
    const d = S.region[j];
    s += `<div class="m">served from depot ${d} (${esc(S.names[d])})</div>`;
    if (S.baseRegion && S.baseRegion[j] >= 0 && S.baseRegion[j] !== d) s += `<div class="m">moved from depot ${S.baseRegion[j]} (${esc(S.names[S.baseRegion[j]])})</div>`;
    if (S.fullTrips[j]) s += `<div class="m">${S.fullTrips[j]} full-truck trip(s)</div>`;
    if (S.firstArrival[j] >= 0) s += `<div class="m">route truck arrives ${(S.firstArrival[j] / 36000).toFixed(1)} h after leaving the depot</div>`;
  }
  return s;
}

function onHover(e) {
  const h = nearest(e.containerPoint.x, e.containerPoint.y), tip = $("tip");
  if (!h) { tip.hidden = true; return; }
  tip.innerHTML = tipHTML(h); tip.hidden = false;
  const W = map.getSize().x;
  tip.style.left = Math.min(e.containerPoint.x + 14, W - 290) + "px";
  tip.style.top = e.containerPoint.y + 14 + "px";
}

function onClick(e) {
  const h = nearest(e.containerPoint.x, e.containerPoint.y);
  if (!h) { selectRegion(null); return; }
  const d = h.kind === "depot" ? h.id : S.region && S.region[h.id] >= 0 ? S.region[h.id] : null;
  selectRegion(d);
  if (h.kind === "depot") {
    const closed = (S.status?.scenario?.closed || []).includes(d);
    L.popup().setLatLng([S.pts.lat[d], S.pts.lon[d]])
      .setContent(`<b>Depot ${d} · ${esc(S.names[d])}</b><br><button onclick="sendCmd('${closed ? "open" : "close"} ${d}')">${closed ? "Reopen depot" : "Close this depot"}</button>`)
      .openOn(map);
  }
}

function selectRegion(d, pan) {
  S.selected = d;
  if (d != null) $("depotSel").value = d;
  if (pan && map && d != null) {                     // zoom to the depot's service region
    const ll = [[S.pts.lat[d], S.pts.lon[d]]];
    if (S.region) for (let j = S.D; j < S.N; j++) if (S.region[j] === d) ll.push([S.pts.lat[j], S.pts.lon[j]]);
    if (ll.length > 1) map.fitBounds(ll, { padding: [30, 30], maxZoom: 11 });
    else map.setView(ll[0], Math.max(map.getZoom(), 9));
  }
  draw(); renderRegions();
}

$("showFlood").onchange = draw;
$("showPts").onchange = draw;

// ---------- plan ----------
async function loadPlan() {
  let p;
  try { p = await loadJSON("/api/plan"); } catch (e) { return; }
  if (!p.ready || !S.pts) return;
  const N = S.N;
  S.region = new Int16Array(N).fill(-1);
  S.fullTrips = new Uint16Array(N);
  S.baseRegion = new Int16Array(N).fill(-1);
  S.firstArrival = new Float64Array(N).fill(-1);
  for (let i = 0; i < p.assign.point.length; i++) {
    S.region[p.assign.point[i]] = p.assign.region[i];
    S.fullTrips[p.assign.point[i]] = p.assign.full_trips[i];
    S.baseRegion[p.assign.point[i]] = p.assign.base_region ? p.assign.base_region[i] : -1;
  }
  S.routes = {};
  for (const [reg, routes] of Object.entries(p.routes)) {
    S.routes[+reg] = routes;
    for (const route of routes) for (const [j, t] of route) S.firstArrival[j] = t;
  }
  S.cutReason = new Map();
  for (let i = 0; i < p.cut.point.length; i++) S.cutReason.set(p.cut.point[i], p.cut.reason[i]);
  if (S.hashSel != null) { const d = S.hashSel; S.hashSel = null; selectRegion(d, true); }
  draw();
}

// ---------- commands ----------
async function sendCmd(cmd) {
  if (map) map.closePopup();
  try {
    const r = await fetch("/api/command", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ cmd }) });
    const j = await r.json();
    if (!j.ok) alert(j.error || "command failed");
  } catch (e) { alert("dashboard server not reachable"); }
  poll();
}
window.sendCmd = sendCmd;
$("btnClose").onclick = () => sendCmd("close " + $("depotSel").value);
$("btnOpen").onclick = () => sendCmd("open " + $("depotSel").value);
$("btnCap").onclick = () => sendCmd("capacity " + Math.max(10, parseInt($("capIn").value || "500", 10)));
$("btnReset").onclick = () => sendCmd("reset");

// ---------- panels ----------
const PHASES = {
  offline: ["", "○", "master offline"], waiting: ["warning", "⏸", "waiting for workers"],
  building: ["warning", "⟳", "building the plan"], ready: ["good", "✓", "plan ready"],
  replanning: ["serious", "⟳", "re-planning"], rebuilding: ["serious", "⚠", "rebuilding lost rows"],
};

function workerColor(name) {
  if (!(name in S.workerColor)) S.workerColor[name] = Object.keys(S.workerColor).length;
  const i = S.workerColor[name];
  return i < 3 ? css(`--w${i + 1}`) : css("--muted");
}

function renderHeader(st) {
  const [cls, ico, lbl] = PHASES[st.phase] || PHASES.offline;
  const ph = $("phase");
  ph.className = "pill " + cls;
  ph.querySelector(".ico").textContent = ico;
  ph.querySelector(".lbl").textContent = lbl + (st.phase === "building" ? ` · ${st.tasks_done}/${st.tasks_total} regions` : "");
  if (st.flood) $("sub").textContent = `flood of ${st.flood} · ${fmt(st.points)} villages · ${st.depots} depots · ${st.mode} mode` +
    (st.elapsed ? ` · running ${fmtDur(st.elapsed)}` : "");
}
function fmtDur(s) { return s < 90 ? s.toFixed(1) + " s" : Math.floor(s / 60) + " min " + Math.round(s % 60) + " s"; }

function delta(now, base, goodWhenUp, unit = "") {
  if (base == null || now === base) return "";
  const d = now - base, up = d > 0, good = up === goodWhenUp;
  return ` <span class="${good ? "up" : "down"}">${up ? "▲" : "▼"} ${fmt(Math.abs(d))}${unit}</span> vs original`;
}

function renderKPIs(st) {
  const t = st.totals;
  if (!t || !st.plan_version) {
    for (const k of ["served", "cut", "hours", "packs"]) { $("k-" + k).textContent = "–"; $("k-" + k + "-sub").textContent = ""; }
    return;
  }
  const b = st.base_totals || {};
  $("k-served").textContent = fmtM(t.served_pop);
  $("k-served-sub").innerHTML = `${fmt(t.served)} villages` + delta(t.served_pop, b.served_pop, true);
  $("k-cut").textContent = fmtM(t.cut_pop);
  $("k-cut-sub").innerHTML = `${fmt(t.cut)} villages` + delta(t.cut_pop, b.cut_pop, false);
  $("k-hours").textContent = fmt(t.truck_hours);
  $("k-hours-sub").innerHTML = `${fmt(t.routes)} routes + ${fmt(t.full_trips)} full trips` + delta(t.truck_hours, b.truck_hours, false);
  $("k-packs").textContent = fmtM(t.packs);
  $("k-packs-sub").textContent = "one pack per 7 people";
}

function renderScenario(st) {
  const sc = st.scenario, rq = st.requested;
  if (!sc) { $("scenario").textContent = st.serve === false ? "Start the master with --serve 1 to enable re-planning." : ""; return; }
  const chips = sc.closed.length ? sc.closed.map((d) => `<span class="chip">&#10005; ${d} ${esc(S.names[d] || "")}</span>`).join("") : "none";
  let s = `Closed depots: ${chips} &nbsp; Capacity: <b>${sc.capacity}</b> packs`;
  const pending = rq && (rq.capacity !== sc.capacity || rq.iters !== sc.iters || rq.closed.join() !== sc.closed.join());
  if (pending || st.phase === "replanning") s += ` <span class="chip">⟳ applying…</span>`;
  $("scenario").innerHTML = s;
  if (document.activeElement !== $("capIn")) $("capIn").value = (rq || sc).capacity;
  const enabled = st.serve && (st.phase === "ready" || st.phase === "replanning");
  for (const b of ["btnClose", "btnOpen", "btnCap", "btnReset"]) $(b).disabled = !enabled;

  const r = st.last_replan;
  if (!r) { $("replan").innerHTML = ""; return; }
  const speed = st.wall > 0 && r.seconds > 0 ? `${Math.round(st.wall / r.seconds)}× faster than the first plan (${fmtDur(st.wall)})` : "";
  $("replan").innerHTML =
    `<div><span class="big">${r.seconds.toFixed(2)} s</span> &nbsp;re-plan ${r.id} · ${speed}</div>` +
    `<div>${r.solved} regions re-solved, ${r.reused} reused · no shortest-path search repeated</div>` +
    `<div>${r.mb_moved.toFixed(1)} MB of rows moved between machines (${r.remote_blocks} blocks); ${r.local_blocks} used in place</div>` +
    `<div>fingerprint <code>${esc(r.fingerprint)}</code></div>` +
    `<div class="mono" style="margin-top:4px">check: <code>${esc(r.check)}</code></div>`;
}

function renderWorkers(st) {
  const ws = st.workers || [];
  $("workersHint").textContent = ws.length ? `${ws.filter((w) => w.alive).length} alive · ${ws.reduce((a, w) => a + (w.alive ? w.threads : 0), 0)} threads` : "";
  if (!ws.length) { $("workers").innerHTML = `<div class="hint">no worker connected yet (need ${st.want_workers || "?"})</div>`; return; }
  $("workers").innerHTML = ws.map((w) => {
    const pct = w.mem_mb ? Math.min(100, (100 * w.held_mb) / w.mem_mb) : 0, col = workerColor(w.name);
    const doing = w.in_flight.length ? `computing region ${w.in_flight.join(", ")}` : w.busy ? "re-planning" : "idle";
    return `<div class="wk${w.alive ? "" : " dead"}">
      <div class="wk-head"><span class="wk-sw" style="background:${col}"></span><span class="wk-name">${esc(w.name)}</span>
        <span class="wk-meta">${w.threads} threads · ${w.alive ? (w.last_seen < 2 ? "heartbeat ok" : `silent ${w.last_seen.toFixed(1)} s`) : "<b style='color:var(--critical)'>DEAD</b>"}</span></div>
      <div class="bar" title="travel-time rows held in RAM"><i style="width:${pct}%;background:${col}"></i></div>
      <div class="wk-sub"><span>${(w.held_mb / 1000).toFixed(2)} GB of rows held / ${(w.mem_mb / 1000).toFixed(1)} GB limit</span>
        <span>${w.done.length} regions · ${w.alive ? doing : "its regions were reassigned"}</span></div>
    </div>`;
  }).join("");
}

function renderGantt(st) {
  const el = $("gantt"), regs = st.regions || [];
  const bars = regs.filter((r) => r.owner && r.t_assign >= 0);
  if (!bars.length) { el.innerHTML = `<div class="empty">appears when the workers start</div>`; return; }
  const names = [];
  for (const w of st.workers || []) if (!names.includes(w.name)) names.push(w.name);
  for (const r of bars) if (!names.includes(r.owner)) names.push(r.owner);
  const W = el.clientWidth || 420, L0 = 84, rowH = 24, top = 4, H = top + names.length * rowH + 22;
  const tEnd = Math.max(...bars.map((r) => (r.t_done >= 0 ? r.t_done : st.elapsed || 0)), 1);
  const x = (t) => L0 + (t / tEnd) * (W - L0 - 6);
  const step = [1, 2, 5, 10, 20, 30, 60, 120, 300, 600].find((s) => tEnd / s <= 6) || 1200;
  let svg = `<svg viewBox="0 0 ${W} ${H}" height="${H}" role="img" aria-label="Regions computed by each worker over time">`;
  for (let t = 0; t <= tEnd + 1e-9; t += step) {
    svg += `<line x1="${x(t)}" x2="${x(t)}" y1="${top}" y2="${H - 18}" stroke="${css("--grid")}" stroke-width="1"/>` +
           `<text class="tick" x="${x(t)}" y="${H - 5}" text-anchor="middle">${t} s</text>`;
  }
  names.forEach((n, i) => {
    svg += `<text x="0" y="${top + i * rowH + 16}">${esc(n.length > 11 ? n.slice(0, 10) + "…" : n)}</text>`;
  });
  for (const r of bars) {
    const i = names.indexOf(r.owner), t1 = r.t_done >= 0 ? r.t_done : st.elapsed || r.t_assign;
    const x0 = x(r.t_assign), w = Math.max(2, x(t1) - x0 - 2), y = top + i * rowH + 4;
    const tipText = `Region ${r.id} (${S.names[r.id] || ""}): ${r.points} villages\n${r.owner}, ${r.t_assign.toFixed(1)}–${t1.toFixed(1)} s` +
                    (r.t_done < 0 ? " (running)" : ` (${(t1 - r.t_assign).toFixed(1)} s)`) + (r.rebuild ? "\nrebuilding rows lost with a dead worker" : "");
    svg += `<g><title>${esc(tipText)}</title><rect x="${x0}" y="${y}" width="${w}" height="16" rx="3" fill="${workerColor(r.owner)}"` +
           ` opacity="${r.t_done < 0 ? 0.55 : 1}"${r.rebuild ? ` stroke="${css("--ink")}" stroke-dasharray="3 2"` : ""}/>` +
           (w > 22 ? `<text x="${x0 + w / 2}" y="${y + 12}" text-anchor="middle" style="fill:${css("--surface")}">${r.id}</text>` : "") +
           `</g>`;
  }
  el.innerHTML = svg + "</svg>";
}

function renderRegions() {
  const st = S.status, tb = $("regions").querySelector("tbody");
  if (!st || !st.regions) { tb.innerHTML = ""; return; }
  const closed = new Set(st.scenario ? st.scenario.closed : []);
  tb.innerHTML = st.regions.map((r) => {
    const plan = closed.has(r.id) ? `<span class="tag closed">closed</span>` :
      r.plan === "re-planned" || r.plan === "re-planning" ? `<span class="tag re">${r.plan}</span>` :
      r.plan ? `<span class="tag">${esc(r.plan)}</span>` : `<span class="tag">${r.state}</span>`;
    return `<tr data-d="${r.id}" class="${S.selected === r.id ? "sel" : ""}"><td>${r.id}</td><td>${esc(S.names[r.id] || "")}</td>` +
      `<td class="n">${fmt(r.served || r.points)}</td><td>${esc(r.owner || "–")}</td><td>${plan}</td>` +
      `<td class="n">${r.routes ? fmt(r.routes) : "–"}</td><td class="n">${r.hours ? fmt(r.hours) : "–"}</td></tr>`;
  }).join("");
  for (const tr of tb.querySelectorAll("tr")) tr.onclick = () => selectRegion(+tr.dataset.d, true);
}

function renderLog(st) {
  const el = $("log"), atBottom = el.scrollHeight - el.scrollTop - el.clientHeight < 30;
  el.textContent = (st.events || []).join("\n");
  if (atBottom) el.scrollTop = el.scrollHeight;
}

function renderAll() {
  const st = S.status || { phase: "offline" };
  renderHeader(st); renderKPIs(st); renderScenario(st); renderWorkers(st); renderGantt(st); renderRegions(); renderLog(st);
}

// ---------- polling ----------
let polling = false;
async function poll() {
  if (polling) return;
  polling = true;
  try {
    const st = await loadJSON("/api/status");
    const prev = S.status;
    S.status = st;
    if (st.flood && st.flood !== S.flood && S.pts) loadFlood(st.flood);
    if (st.plan_version && st.plan_version !== S.planVersion) { S.planVersion = st.plan_version; await loadPlan(); }
    if (!st.plan_version && S.planVersion > 0) {        // a new run started: forget the old plan
      S.planVersion = -1; S.region = null; S.cutReason = null; S.routes = {}; S.baseRegion = null; draw();
    }
    renderAll();
    if (!prev || JSON.stringify(prev.scenario) !== JSON.stringify(st.scenario)) draw();
  } catch (e) {
    S.status = { phase: "offline" }; renderAll();
  } finally { polling = false; }
}

// e.g. http://localhost:8000/#region=18 opens with depot 18 selected (once the plan has loaded)
{ const m = location.hash.match(/region=(\d+)/); S.hashSel = m ? +m[1] : null; }
loadStatic().then(poll);
setInterval(poll, 1000);
window.addEventListener("resize", () => { renderGantt(S.status || {}); draw(); });
