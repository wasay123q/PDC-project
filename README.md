# Distributed Flood-Relief Routing on Pakistan's Damaged Road Network

**Course:** Parallel and Distributed Computing (CS-426), BSCS-VII — Complex Computing Problem (CCP)
**Team:** Abdul Wasay Sial (233511) · Muhammad Ahsan Ali (233569) · Muhammad Faseeh Anjum (233583)

This README is the single source of truth for the project. It is written so that a teammate **or an AI coding agent** can read it once and understand what we are building, why, how, with which data, and what is left to do. Keep it up to date when decisions change.

---

## 1. One-paragraph summary

In the 2022 monsoon floods about one third of Pakistan was under water, and 13,000 km of roads and 410 bridges were damaged. Relief trucks struggled to reach villages because nobody knew which roads were still open or how best to route the trucks. We are building a **distributed system that plans relief-truck routes on the real Sindh road network with the 2022 flooded roads removed**, and that reports **which damaged roads or bridges would save the most delivery time if repaired first**. The problem is a multi-depot capacitated **vehicle routing problem (VRP)**. The key data structure, a travel-time table between ~60,000 delivery points, is **14.4 GB — too large for one 16 GB laptop**, so the computation must be spread across machines that pool their memory. Distribution is required to solve the problem at all, not only to make it faster.

---

## 2. Project status (update this section as work progresses)

| Item | Status |
|---|---|
| Original project (frequent itemset mining / Apriori on Instacart) | **Rejected** by the professor at the Part 1 review ("textbook exercise"). All files deleted. |
| New project chosen (this one) | **Approved by the professor** |
| Final deadline | **Sunday 20 Dec 2026, 11:59 pm** — everything complete. Evaluations Mon 21 – Wed 23 Dec |
| Deliverable | **One final report** (no separate Part 2 / Part 3 reports), code, live demo, individual viva |
| Revised Part 1 design report | **Done** — `Part1_Flood/CCP_Part1_Design_Report_Flood_Routing.pdf` (8 pages) |
| Data (OSM roads, UNOSAT flood extents, Kontur population, district boundaries) | **Done** (not in Git — see §6 and `SETUP_ON_NEW_PC.txt`) |
| Pipeline, sequential baseline, OpenMP (`table_seq`, `table_omp`, `route_seq`) | **Done, verified** (C++ rows = SciPy; contraction exact) |
| Distributed master/worker (table + route mode, heartbeats, recompute-on-failure, memory-aware) | **Done, verified on laptop + desktop**; full 60,333-village plan matches the sequential reference |
| OpenMP experiments (threads, scheduling, false sharing) | **Done** on both machines → `results/analysis/` (`scripts/analyse_experiments.py`) |
| Re-plan from rows kept in memory (`master --serve 1`) | **Done, verified**: every re-plan matches `route_seq --close ... --capacity ...`, also after a worker crash |
| Web dashboard (`dashboard/`, `run_dashboard.bat`) | **Done** (live workers, timeline, map, what-if buttons) |
| Final report, viva guide | Not written |

**Demo in short** (master laptop, project folder; details in `TEST_DISTRIBUTED_SETUP.txt` part 7):
```
build\master.exe --mode route --points 0 --workers 2 --serve 1 --expect 5d9a774b47770a6b
build\worker.exe --master 127.0.0.1 --name laptop          (on the master laptop)
run_worker.bat <MASTER_IP> desktop                         (on the other machine, in worker_pack)
.\run_dashboard.bat                                        (opens http://localhost:8000)
```
Then type `close 16`, `capacity 300`, `reset` in the master console or use the dashboard buttons.

Decisions made after approval (16 Dec 2026):
1. **Two physical machines only.** The third member's laptop has too little RAM (4–6 GB) to be a useful node; we will explain this to the professor. The system is designed for **2 laptops × 2 worker processes = 4 workers**. Note: the brief asks for ≥ 3 nodes, so this may cost some marks.
2. **Development/testing cluster:** Abdul Wasay's laptop (master + 2 workers) + the desktop PC (2 workers) on the home Wi-Fi. On the demo day the desktop is replaced by a teammate's laptop; only the IP address in the config changes.
3. **Demo network:** the primary laptop joins university Wi-Fi and turns on its Windows Mobile Hotspot; the second laptop connects to that hotspot.
4. **Fault tolerance simplified:** no disk replicas. If a worker dies, its unfinished and finished row blocks are **recomputed** by surviving workers (rows are deterministic, so results are identical). Recorded as a design change from Part 1 to save time and disk.
5. **Presentation:** the engine runs from the console (logs show assignment, heartbeats, recovery). A small **web dashboard** (live worker status + map of flooded roads, depots and routes) is built **last**, after the backbone works.
6. **OpenMP is kept** (mandatory in the brief): parallel Dijkstra searches inside each worker.

---

## 3. The assignment (what the brief requires)

The brief is `CCP_Parallel_Distributed_Computing (1).docx` in this folder. Summary of the hard requirements:

- **Three parts:** Part 1 design report (30 marks), Part 2 sequential + shared-memory implementation (30), Part 3 distribution, fault tolerance and evaluation (40). Live demo (5–7 min) and **individual viva** in Part 3. *(Revised by the professor: everything is due Sunday 20 Dec 2026, 11:59 pm, as one final report plus code; the rubric content of Parts 2 and 3 still applies.)*
- **Dataset:** ≥ 1 GB or ≥ 10 million records, public or produced by a submitted generator script.
- **Sequential baseline** used to verify correctness and compute speedup.
- **Shared-memory parallelism** within a node (we use OpenMP).
- **Distributed execution on ≥ 3 nodes** (physical or virtual machines) using MPI, gRPC, sockets or Spark.
- **Fault tolerance:** if one worker is stopped mid-run, the job must still finish with correct results.
- **Parallel output must match the sequential baseline**, exactly or within a stated, justified tolerance.
- **Measurements:** 1, 2, 4, 8 threads; each run repeated ≥ 5 times, report the median; strong and weak scaling on 1, 2, 3+ nodes; speedup, efficiency, Karp–Flatt metric; compare with Part 1 predictions.
- Part 2 must also: compare ≥ 2 scheduling/partitioning strategies, remove race conditions, and show one performance problem (false sharing, lock contention or load imbalance) before and after fixing it.
- Reports are PDF, Times New Roman 12 pt. Reproducible from submitted scripts. **Copied or fabricated results are academic misconduct.**

### The professor's extra requirements (from the Part 1 review)
1. **Distribution must be necessary**, not just a speed-up: the problem should not be solvable on a single machine.
2. **The output must be meaningful and impactful**: it should give new insight or a new solution to a real problem, not just a faster version of a textbook algorithm. Pakistani context is welcome.

---

## 4. The problem in detail

**Question:** Given relief depots, flood-affected delivery points, a truck fleet with limited capacity, and the roads that are flooded on a given date, find delivery routes that reach every point as quickly as possible, and identify which road repairs would help most.

**Inputs**
- Sindh drivable road network (OpenStreetMap).
- 2022 flood extent for chosen dates; any road segment that intersects flood water is closed.
- Delivery points: populated 1 km cells of the WorldPop grid (OpenStreetMap lists only 7,299 settlements in Sindh, far fewer than really exist).
- Depots: district headquarters towns in Sindh.
- Truck capacity and fleet size (stated assumptions).

**Outputs**
1. Travel-time table between all delivery points on the flooded network.
2. Delivery plan: routes per truck, arrival time at every point, trucks needed per depot.
3. Insights: repair-priority list of damaged roads/bridges ranked by truck-hours saved; points unreachable by road; districts where an extra depot helps most.

**Assumptions (stated in the report)**
- Demand at a point is proportional to its population (real relief requests are not public).
- A road is closed if it intersects the flood extent.
- Travel speed depends on road class (e.g. motorway 100 km/h, primary 65, track 15).
- Only workers fail; the master does not.

---

## 5. Why distribution is necessary

Route optimisation looks up travel times between pairs of points millions of times, so the full table must be in RAM:

| Access method | Cost per lookup |
|---|---|
| Table in RAM | ~100 ns |
| Random read from SSD | ~100 µs (~1,000× slower) |
| Compute on demand (one Dijkstra over Sindh) | **0.367 s (measured)** |

The table needs `4 × n²` bytes for `n` points (32-bit travel time per pair):

| Delivery points | Table size |
|---|---|
| 20,000 | 1.6 GB (fits one laptop — used for speedup experiments) |
| **60,000 (planned full instance)** | **14.4 GB — does not fit one laptop (~12 GB usable of 16 GB)** |
| 100,000 | 40 GB |

Split across nodes, the full instance needs 7.2 GB per laptop with 2 nodes or 4.8 GB per node with 3. The number of points is controlled by the population-grid cell size (1 km or 2 km); it is measured in Part 2.

---

## 6. Data sources

| Data | Used for | Source | Licence / access | Status |
|---|---|---|---|---|
| Road network | Graph of roads and junctions, road class → speed | OpenStreetMap Pakistan extract, Geofabrik: <https://download.geofabrik.de/asia/pakistan-latest.osm.pbf> (~159 MB) | ODbL, free | **Downloaded** to `data_flood/osm/` |
| 2022 flood extent | Which roads were under water | (a) Flooded roads of Pakistan, 25 Aug – 3 Sep 2022: <https://ikcest-drr.data.ac.cn/data/9be5f> (b) TU Wien Sentinel-1 flood maps, 10 Aug – 23 Sep 2022 (c) VIIRS flood extent 2022–2025: <https://zenodo.org/records/20100773> | Free; IKCEST may need registration | **Not downloaded** — first Part 2 task is to download and check format |
| Population | Delivery points and demand | WorldPop 1 km population grid for Pakistan: <https://www.worldpop.org/> | CC BY 4.0, free | **Not downloaded** |
| Depots | Truck start points | District headquarters towns in Sindh (from the OSM extract) | — | Available, not extracted |
| Fleet | Capacity, number of trucks | Assumed values documented in the report | — | To decide |

**Large data is not committed to Git** (GitHub rejects files over 100 MB). Each member downloads it locally:

```bash
mkdir -p data_flood/osm
curl -L -o data_flood/osm/pakistan-latest.osm.pbf https://download.geofabrik.de/asia/pakistan-latest.osm.pbf
```

### Measured profile of the road data (this laptop, i7-7600U)

From `data_flood/profile_roads.py` → `data_flood/profile_output.json`:

| Measure | Value |
|---|---|
| Drivable road ways in Pakistan | 1,122,732 (610,069 km) |
| Sindh graph junctions (nodes) | 2,881,679 |
| Sindh graph directed road segments | 6,019,958 |
| Largest connected part | 2,841,726 nodes (98.6%) |
| Sindh graph in CSR form | 83.8 MB |
| OSM settlements in Sindh | 7,299 (5,636 villages, 1,439 hamlets, 184 towns, 40 cities) |
| One Dijkstra over all of Sindh | 0.367 s (single thread, SciPy) |
| Parsing the PBF in Python | 202 s |

Sindh is approximated by the bounding box lon 66.4–71.2, lat 23.6–28.6 (to be replaced by the real provincial boundary in Part 2).

---

## 7. System design

### 7.1 Pipeline

| Stage | What it does | Where it runs |
|---|---|---|
| **0. Prepare** (offline) | Build road graph from OSM → remove flooded roads → contract degree-2 chains → create delivery points from WorldPop → snap points to nearest road node → write compact binary files | One machine, once |
| **1. Travel-time table** (hotspot 1) | One Dijkstra from every delivery point; each search fills one table row | **Distributed + OpenMP** |
| **2. Route optimisation** (hotspot 2) | Clarke–Wright savings for an initial plan, then Large Neighbourhood Search (remove 10–20% of points, reinsert cheaply, repeat) | **Distributed + OpenMP** |
| **3. Insights** | For each damaged road/bridge: reopen it, recompute depot rows only, measure truck-hours saved | Distributed tasks |

### 7.2 Shared memory (inside one node, OpenMP)
- 4 threads per laptop run independent Dijkstra searches over the shared, read-only road graph.
- Each thread has private working memory (distance array + priority queue, ~35 MB) → no locks.
- `schedule(dynamic)`: searches from isolated or flood-cut points finish much faster than from well-connected ones.
- Per-thread counters padded to 64-byte cache lines (false-sharing experiment).

### 7.3 Distributed (across nodes)
- **Master–worker over TCP sockets** with length-prefixed binary messages. **MPI is not used** because a standard MPI job aborts when one process dies, which conflicts with the fault-tolerance requirement.
- **Owner-computes rule (Stage 1):** rows are cut into row blocks; the worker that computes a block keeps it in its own RAM. Rows never cross the network, only small task/completion messages.
- Rows are grouped **by district**, so each worker owns whole districts — this makes Stage 2 local.
- **Pull-based load balancing:** idle workers ask for the next block, so a faster machine (the desktop) automatically takes more.
- Every node keeps a full copy of the road graph (only ~84 MB).

### 7.4 The two candidate designs (Stage 2)

| | **Design A: region decomposition (selected)** | Design B: global cooperative search |
|---|---|---|
| Work split | Each node routes its own districts using local rows | All nodes search the whole problem |
| Remote lookups | Only for border points, cached after first use | Thousands per iteration |
| Estimated traffic per run | ~0.15 GB | ~2 GB |
| Transfer time, 1 GbE / Wi-Fi | ~1.4 s / ~15 s | ~18 s / ~200 s |
| Route quality | Small loss at district borders | Best LNS can give |
| Failure impact | Only that node's districts redone | Everyone slows while rows are restored |

**Decision rule:** in Part 2 run both on a 20,000-point instance. If Design A is > 5% worse than B, add more border-exchange rounds; if the gap remains, switch to B and document why. (Traffic numbers are planning estimates.)

### 7.5 Fault tolerance
- **Failure model:** crash-stop of one worker process, VM or node. Master failure, corrupted data and malicious nodes are out of scope.
- **Detection:** heartbeat every 1 s; dead after 3 missed beats or immediately on socket close.
- **Recovery (revised 16 Dec):** no disk replicas. A dead worker's row blocks (in progress **and** finished) return to PENDING and are **recomputed** by surviving workers; its districts are reassigned in Stage 2. *(Part 1 planned peer-disk replication; dropped to save time and ~14 GB of disk per laptop.)*
- **Two-laptop layout:** each laptop runs **2 worker processes** (4 workers, each holding ¼ of the table, 2 OpenMP threads each). Killing one worker process frees its memory, so the other worker on the same laptop can absorb its rows — the full instance survives a **process** failure live.
- **Capacity rule:** losing a **whole laptop** is survivable only when the table fits on the remaining machine (5,000- and 20,000-point instances). For the 60,000-point instance that is physically impossible with 2 machines — this is our fault-tolerance vs problem-size trade-off.
- **Consistency:** a block/region result is accepted only once; late duplicates are dropped. Rows are deterministic, so recomputed rows equal lost ones.

### 7.6 Correctness strategy
- Hand-made 10-node road network with answers worked out by hand.
- On a 5,000-point instance the whole distributed table must equal a single-machine table; on the full instance, 200 random rows are recomputed on one machine and must be identical.
- Design A uses fixed random seeds per district, so the distributed plan must equal the sequential plan exactly.
- Independent plan validator: every point served exactly once, no truck over capacity, no flooded road used, total travel time recomputed.

---

## 8. Hardware and cluster setup

| Machine | CPU | RAM | Role |
|---|---|---|---|
| Laptop 1 (Abdul Wasay) | Intel Core i7 7th gen (2 cores / 4 threads) | 16 GB | Master + 2 workers; development; **hotspot host on demo day** |
| Desktop (home) | AMD Ryzen 5 3600 (6 cores / 12 threads) + RTX 3060 12 GB | 16 GB | 2nd node during development and experiments (home Wi-Fi) |
| Laptop 2 (teammate) | Intel Core i7 7th gen (2 cores / 4 threads) | 16 GB | 2nd node **on the demo day only** (connects to Laptop 1's hotspot) |

Constraints:
- About **1–2 GB free disk** per machine is enough (no table replicas).
- During full 60,000-point runs each laptop uses ~11–12 GB of RAM: close browsers and other heavy programs.
- Workers are built as **standalone static `.exe` files**, so the teammate's laptop needs no compiler, only the copied files and data.
- Open one fixed TCP port in Windows Firewall on both machines and test connectivity before the demo. **Rehearse on the teammate's laptop before Monday.**

### Development environment (Windows, native)
- **Do not use WSL on Abdul Wasay's laptop** — it is reserved for another purpose. Build natively on Windows.
- C++: MSYS2 UCRT64 GCC (tested 16.2) with OpenMP. Add `C:\msys64\ucrt64\bin` to PATH **before** any old `C:\MinGW\bin`. If linking fails with `cannot find -lgomp`, install it: `pacman -S mingw-w64-ucrt-x86_64-libgomp`.
  Compile test: `g++ -O3 -std=c++17 -fopenmp test.cpp -o test.exe`
- Python 3.11 with: `osmium`, `numpy`, `scipy`, `matplotlib`, `python-docx`, `pymupdf`.
- Microsoft Word is used to export report DOCX files to PDF (`to_pdf.ps1`).

---

## 9. Performance targets and predictions (from the Part 1 report)

| Metric | Target |
|---|---|
| Full 60,000-point instance | Completes in memory on the cluster; shown not to fit on one laptop |
| Stage 1 speedup, 1 laptop, 2 / 4 threads | ≥ 1.8× / ≥ 2.1× (20,000-point instance) |
| Stage 1 speedup, 2 laptops | ≥ 3.8× vs sequential |
| Stage 1 with desktop as third node | ≥ 70% of capacity-weighted ideal |
| Design A route quality | Within 5% of Design B |
| Communication time | ≤ 10% of total |
| Recovery from one killed worker | Correct output; detection ≤ 3 s; overhead ≤ 30% |

Predictions use Amdahl `S = 1/[f + (1−f)/p]`, Gustafson `S = p − f(p−1)`, Karp–Flatt `e = (1/S − 1/p)/(1 − 1/p)`, and a communication model `T = α + βn` (α ≈ 0.5 ms; β ≈ 9 ns/byte on 1 GbE, ≈ 100 ns/byte on Wi-Fi). Hyper-threading counted as 1.2 cores per physical core pair.

### ⚠️ Estimates that MUST be replaced by measurements in Part 2
| Estimate in the report | Value used | How to measure |
|---|---|---|
| Serial fraction, Stage 1 / Stage 2 | f = 0.02 / 0.10 | Time the C++ baseline per phase (gprof or timers) |
| Dijkstra time after graph contraction | ~0.12 s per search | Time the C++ Dijkstra on the contracted graph |
| Number of delivery points | ~60,000 | Count populated WorldPop cells in Sindh |
| Hyper-threading gain | 1.2× | Compare 2 vs 4 threads |
| Stage 2 traffic (A: 0.15 GB, B: 2 GB) | estimates | Log bytes sent per run |

Never present an estimate as a measurement.

---

## 10. Repository layout

Current:
```
PDC project/
├── README.md                          ← this file
├── SETUP_ON_NEW_PC.txt                ← step-by-step setup: what is/isn't in Git, installs, data download
├── TEST_DISTRIBUTED_SETUP.txt         ← running master + workers on 2 machines (home Wi-Fi / demo hotspot)
├── .gitignore
├── CCP_Parallel_Distributed_Computing (1).docx   ← assignment brief
├── Part1_Flood/                       ← revised Part 1 design report
│   ├── CCP_Part1_Design_Report_Flood_Routing.pdf / .docx
│   ├── make_figures.py, make_report.py, to_pdf.ps1
│   ├── figures/                       ← fig1_memory, fig2_pipeline, fig3_architecture, fig4_designs
│   └── profiling/                     ← profile_roads.py + profile_output.json
└── data_flood/
    ├── profile_roads.py, profile_output.json
    └── osm/pakistan-latest.osm.pbf    ← NOT in Git (download, §6)
```

Planned for Parts 2 and 3 (suggested, adjust as needed):
```
src/
  common/      binary graph/points formats, message codec, timers
  prep/        Stage 0: OSM → graph, flood overlay, WorldPop points (Python)
  seq/         sequential baseline: Dijkstra table + Clarke–Wright + LNS
  omp/         OpenMP Stage 1 engine + experiment variants
  dist/        master.cpp, worker.cpp, heartbeat, row-block store, replication
  validate/    plan validator, table cross-checks
tests/         tiny known-answer network, diff scripts
scripts/       deploy, run_scaling, kill_worker
results/       raw timing CSVs (run_id, nodes, threads, points, stage, t_compute, t_comm, t_total)
analysis/      plots, Karp–Flatt
Part2/, Part3/ reports
```

---

## 11. Team roles

Final roles (Abdul Wasay and Muhammad Faseeh swapped relative to the Part 1 report; see `MAKE_REPORT.md`):

| Member | Owns (code) | Experiments | Demo |
|---|---|---|---|
| **Abdul Wasay Sial (233511)** | Distributed system (`net.hpp`, `master.cpp`, `worker.cpp`), fault tolerance, memory-aware scheduling, re-planning | Strong/weak scaling on 1-3 nodes, crash and recovery overhead, full-size runs | Master laptop, crash demo |
| **Muhammad Ahsan Ali (233569)** | Data pipeline (`src/prep/*`), sequential baseline (`table_seq`, `route_seq`, `vrp.hpp`), validation | Correctness evidence, relief results, flood-date comparison | Problem, map and results |
| **Muhammad Faseeh Anjum (233583)** | OpenMP engine (`dijkstra.hpp`, `table_omp.cpp`, OpenMP in `region.hpp`), dashboard | Threads, scheduling, false sharing, Karp-Flatt | Dashboard and OpenMP results |

All members write the report and **must be able to explain the whole system** (the viva is individual).
The final report is written from **`MAKE_REPORT.md`** (structure, formatting, data sources, remaining experiments).

---

## 12. Roadmap / task checklist

**Day plan to the Sunday 20 Dec deadline**

| Day | Work |
|---|---|
| Wed 16 | Download + check flood and WorldPop data; Stage 0 pipeline (binary graph, flood closures, points, depots) |
| Thu 17 | C++ sequential Dijkstra table → OpenMP version; verify rows against SciPy; master/worker on localhost |
| Fri 18 | Distributed table (row blocks, owner-computes), heartbeats, recovery; localhost then laptop + desktop; **long experiment runs overnight** |
| Sat 19 | Routing (savings + LNS per district, border swaps), validator, repair-priority insights; then web dashboard |
| Sun 20 | Experiments and plots, final report, README, **rehearsal on teammate's laptop** |

Order of work: **backbone first, tested through terminal logs; dashboard last.**

**Part 2 — sequential and shared memory**
- [ ] Download and inspect flood-extent data (pick the source that matches roads best)
- [ ] Download WorldPop for Pakistan; count populated 1 km cells in Sindh
- [ ] Stage 0 pipeline: OSM → binary CSR graph; flood overlay; degree-2 contraction; points + snapping; depots
- [ ] C++ sequential Dijkstra table; check rows against SciPy on samples
- [ ] Sequential Clarke–Wright + LNS routing; plan validator
- [ ] OpenMP Stage 1: 1/2/4/8 threads × 5 runs; static vs dynamic; false-sharing before/after
- [ ] Measure the estimates listed in §9; progress report (≤ 4 pages) with raw CSVs

**Part 3 — distributed and fault tolerance**
- [ ] Master/worker over TCP; row-block assignment; owner-computes storage
- [ ] Heartbeat; reassignment and recomputation of a dead worker's blocks (2 workers per laptop)
- [ ] Stage 2 Design A with border exchange; Design B for comparison
- [ ] Strong scaling (1/2/3 nodes, 20k points), weak scaling (20k points per node), memory-limit experiment (60k on 1 laptop vs cluster)
- [ ] Recovery experiment: kill a worker in Stage 1 and in Stage 2; measure overhead
- [ ] Stage 3 insights: repair priority, unreachable points, depot gaps
- [ ] Web dashboard (live worker status + map of flooded roads, depots, routes) — after the backbone works
- [ ] One final report (≤ 12 pages), Git history, demo rehearsal on teammate's laptop, viva guide

---

## 13. Notes for AI agents working in this repo

- Read this README and the brief before making changes. The Part 1 report defines the design; Parts 2 and 3 must follow it, and **any change must be recorded with reasons and evidence**.
- **Do not fabricate measurements.** Every number in a report must come from a script in this repo or be explicitly labelled as an estimate.
- Keep raw timing data in `results/*.csv`; report the median of ≥ 5 runs.
- Do not commit large data (`.pbf`, rasters, table files); add download instructions instead.
- Do not use or modify WSL on the main development laptop. Build natively with MSYS2 GCC.
- Reports use Times New Roman 12 pt, A4, 1-inch margins; the generator scripts in `Part1_Flood/` show the established style (python-docx → Word → PDF).
- Before deleting or overwriting files, check with a team member.

---

## 14. Glossary

- **VRP (Vehicle Routing Problem):** plan routes for a fleet of vehicles to serve customers at minimum cost; NP-hard.
- **Dijkstra:** shortest-path algorithm from one source to all nodes in a graph with non-negative weights.
- **Travel-time table / distance matrix:** time between every pair of delivery points; `n²` entries.
- **Clarke–Wright savings:** classic VRP construction heuristic that merges routes where it saves the most travel.
- **LNS (Large Neighbourhood Search):** improve a solution by repeatedly destroying part of it and repairing it.
- **CSR (Compressed Sparse Row):** compact graph format with an offsets array and an edge array.
- **Degree-2 contraction:** replace chains of road nodes with exactly two neighbours by a single edge, shrinking the graph without changing shortest paths.
- **Owner-computes:** the node that computes a piece of data keeps it, so the data never moves.
- **BSP / barrier:** all nodes finish a step before any starts the next.
- **Karp–Flatt metric:** serial fraction estimated from measured speedup; if it rises with more nodes, overhead (e.g. communication) is the limit.
- **Heartbeat:** small periodic "I'm alive" message used to detect failed nodes.

---

## 15. References

- G. Clarke and J. W. Wright, "Scheduling of vehicles from a central depot to a number of delivery points," *Operations Research*, 12(4), 1964.
- P. Shaw, "Using constraint programming and local search methods to solve vehicle routing problems," CP 1998.
- S. Ropke and D. Pisinger, "An adaptive large neighborhood search heuristic for the pickup and delivery problem with time windows," *Transportation Science*, 40(4), 2006.
- E. W. Dijkstra, "A note on two problems in connexion with graphs," *Numerische Mathematik*, 1, 1959.
- A. H. Karp and H. P. Flatt, "Measuring parallel processor performance," *Communications of the ACM*, 33(5), 1990.
- United Nations, Pakistan 2022 Floods Response Plan: <https://pakistan.un.org/en/download/115254/197499>
- Geofabrik OpenStreetMap extracts: <https://download.geofabrik.de/asia/pakistan.html>
- WorldPop: <https://www.worldpop.org/>
- P. Pacheco and M. Malensek, *An Introduction to Parallel Programming*, 2nd ed., Morgan Kaufmann, 2021.
