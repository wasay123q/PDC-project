# MAKE_REPORT.md — How to write the final report (CCP Part 3)

**For:** the team member who writes the final report from this repository.
**Due:** **Sunday 20 Dec 2026, 11:59 pm** (one ZIP, see §9). Demo and individual viva: Mon 21 – Wed 23 Dec.
**Read first:** `README.md` (project overview), `COMMANDS.txt` (how the system is run), this file.

Rules in one line: **every number in the report comes from a file in this repo (§5) or from the experiments in §6 — never estimate, round up or invent a result.** The brief calls fabricated results academic misconduct.

---

## 1. What the brief requires (Part 3 deliverable)

From `CCP_Parallel_Distributed_Computing (1).docx`:

- **Final report, maximum 12 pages**, PDF, **Times New Roman 12 pt**, **title page listing all members**.
- In the ZIP: complete source code **and Git history**, deployment and run scripts, **raw timing data**, the final report, a **contribution statement**. Live demo 5–7 min and individual viva.
- Part 3 content: ≥ 3 nodes combining distributed + shared memory; data distribution, load balancing, result aggregation; **computation and communication time measured separately**; fault tolerance (stop a worker, show recovery, verify output, **measure the recovery overhead**); **strong and weak scaling on 1, 2 and 3 nodes**; speedup, efficiency, **Karp–Flatt**; **compare with the Part 1 predictions and explain the differences**; limitations and improvements.
- General rules: state each member's contribution; **changes from the Part 1 design must be recorded with reasons and evidence**; **acknowledge all libraries, datasets and AI tools**; results must be reproducible from the submitted scripts.

### Marking rubric the report must hit (Parts 2 + 3 = 70 marks)

| Criterion | Marks | What earns full marks | Report section |
|---|---|---|---|
| Sequential baseline and correctness | 6 | Correct, tested, parallel output verified | §4 |
| Multi-threaded implementation | 12 | Efficient, clean, follows the design | §3.3 |
| Synchronisation and load balancing | 6 | No races; strategies compared; bottleneck fixed | §5 |
| Node-level performance analysis | 6 | Repeated runs, correct metrics, causes explained | §5 |
| Distributed implementation | 14 | Correct on 3+ nodes; balanced; communication-efficient | §3.4, §6 |
| Fault tolerance | 8 | Recovers live with correct output; **overhead measured** | §7 |
| Scalability evaluation | 10 | **Strong and weak scaling**, correct metrics, **compared with predictions** | §6 |
| Report, demo, viva | 8 | Clear report; confident individual explanation | whole report |

---

## 2. Formatting (same style as the Part 1 report)

Open `Part1_Flood/CCP_Part1_Design_Report_Flood_Routing.pdf` and copy its look.

| Item | Setting |
|---|---|
| Paper / margins | A4, 1 inch (2.54 cm) on all sides |
| Body text | Times New Roman 12 pt, black, single line spacing, 6 pt after each paragraph, justified or left |
| Heading 1 | TNR 14 pt bold, numbered `1.`, `2.` … |
| Heading 2 | TNR 12 pt bold, numbered `3.1`, `3.2` … |
| Tables | Table Grid, TNR 10 pt, bold header row (light grey fill), caption **above**: *Table 3: …* |
| Figures | Centred, width ≤ 6.3 in, caption **below** in TNR 10 pt italic: *Figure 4: …* |
| Equations | Centred, e.g. `S(p) = T₁ / Tₚ` |
| Numbers | Thousands separator (60,333), units always (s, min, GB, MB), same decimals within a table |
| References | IEEE style, numbered [1], [2] … in order of first use |
| Page numbers | Bottom centre; the title page counts toward the 12 pages |

Two ways to build it:
1. **Word by hand** (simplest): set the styles above in a new document, write, then *File → Save As → PDF*.
2. **Script, like Part 1:** copy `Part1_Flood/make_report.py` and `to_pdf.ps1` to a new folder `Final_Report/`, keep its style helpers (`set_font`, `table`, `figure`, `caption`, `equation`), replace the content, run it, then `to_pdf.ps1` (needs MS Word) to make the PDF.

Title page: project title **"Distributed Flood-Relief Routing on Pakistan's Damaged Road Network"**, subtitle *CCP Part 3 — Final Report*, course *Parallel and Distributed Computing (CS-426), BSCS-VII*, the three members with roll numbers, instructor, date 20 Dec 2026, and the Git repository URL `https://github.com/wasay123q/PDC-project`.

---

## 3. Report structure and page budget (12 pages including the title page)

| # | Section | Pages | Main owner* |
|---|---|---|---|
| – | Title page | 1 | — |
| 1 | Introduction: problem, why distribution is **necessary**, outputs | 0.75 | Ahsan |
| 2 | Data and changes since Part 1 | 0.75 | Ahsan + Abdul |
| 3 | Design and implementation (pipeline, OpenMP, distributed, re-plan, dashboard) | 2 | all |
| 4 | Correctness | 0.75 | Ahsan |
| 5 | Shared-memory performance (Part 2) | 1.75 | Faseeh |
| 6 | Distributed performance and scalability (Part 3) | 2 | Abdul |
| 7 | Fault tolerance | 1 | Abdul |
| 8 | Results for relief planning (the insight) | 0.75 | Ahsan |
| 9 | Comparison with Part 1 targets, limitations, improvements | 0.5 | Abdul |
| 10 | Contributions, acknowledgements (incl. AI), references | 0.75 | all |

\*The owner drafts the section; the report writer merges everything into one consistent voice ("we").

### Section 1 — Introduction (what to say)
- Context: the **2022 Pakistan floods**; Sindh worst hit; relief trucks must reach villages on a **partly flooded road network**.
- Problem: from the flood map of a given day, compute for every village the travel time on open roads and plan relief-truck routes from 22 district depots (one per district of Sindh). Output: routes per depot, arrival times, and the list of **villages no truck can reach and return from** (cut off).
- Why it is a PDC problem and **why distribution is necessary** (the professor's requirement): the full travel-time table is **13.4 GB** (55,534 served villages × 60,333 villages × 4 bytes) — it does not fit in one 16 GB laptop next to Windows; split over 2–3 laptops it does. Keeping it in memory is what makes **re-planning in seconds** possible (§8).
- Contributions list (4–5 bullets): exact contracted road graph; OpenMP engine; fault-tolerant master/worker system over TCP; memory-aware scheduling; re-planning from distributed memory; live dashboard.

### Section 2 — Data and changes since Part 1
Data table (source, licence, size):

| Data | Source | Size / records |
|---|---|---|
| Roads | OpenStreetMap Pakistan extract, Geofabrik (ODbL) | 152 MB `.pbf`; Sindh graph **2,623,453 nodes, 5,478,392 directed segments, 148,465 km** |
| Flood extent | UNOSAT satellite flood maps 2022 (FL20220808PAK), dates 6, 15, 27, 31 Aug | 487 MB geodatabase; 27 Aug closes **54,104 directed road segments** |
| Population | Kontur Population 400 m hexagons, June 2022 (CC BY 4.0) | 97 MB; **60,333 villages** (hexagons ≥ 75 people), **47.5 M people** |
| Districts | geoBoundaries ADM1/ADM2 (CC BY 4.0) | 22 Sindh districts → 22 depots |

Raw input ≈ 1 GB; the computed travel-time table is 13.4 GB (3.35 billion entries).
Mention the graph **contraction** (degree-2 chains removed, 2.62 M → ~532 k junctions, shortest paths identical) and integer travel times in deciseconds (exact, deterministic).

**Changes from the Part 1 design (required by the brief — list each with its reason):**

| Part 1 plan | What we built | Reason / evidence |
|---|---|---|
| WorldPop population | Kontur Population (H3 hexagons) | WorldPop server unreachable during the project week |
| Disk replication of row blocks | **Recompute-on-failure** (lost rows rebuilt by survivors) | Rows are deterministic; no disk/replica cost; verified by matching checksums (§7) |
| Row blocks + border exchange for routing (Stage 2) | **Whole service regions** as tasks: each worker computes a region's rows and plans its routes; only routes return | No border traffic; route results tiny; plan identical to sequential |
| Region = depot reached fastest | Region = depot with shortest **round trip** (depot → village → depot) | On 27 Aug the Dadu depot (6) could send trucks out but not get them back; outward-only rule created false cut-offs |
| Equal task assignment | **Memory-aware** pull scheduling (worker limit = free RAM − 2 GB, ≤ 70 % of RAM) | A 16 GB desktop crashed when its limit ignored other programs (18 Dec) |
| Heartbeat timeout 3 s | **10 s** (crash still detected instantly via closed connection) | A living worker was declared dead after 3 s of Wi-Fi silence (log 18 Dec) |
| 3 equal laptops | 2 laptops (i7-7600U, 16 GB) **+ third laptop (i7-7820HQ, 8.5 GB) as a small-memory worker**; desktop (Ryzen 5 3600) used for development and experiments | Third member's original laptop has 4–6 GB RAM |
| — | **Added:** re-planning from rows kept in memory; web dashboard | Answers "why hold 13.4 GB": new scenarios in seconds |
| Roles in Part 1 | Abdul Wasay ↔ Muhammad Faseeh roles swapped (see §10) | Team decision during implementation |

### Section 3 — Design and implementation (2 pages)
Reuse `Part1_Flood/figures/fig2_pipeline.png` and `fig3_architecture.png` **only if they still match**; otherwise redraw (Draw.io / PowerPoint) with the final design: master (on laptop 1) ↔ workers over TCP; per worker OpenMP threads; rows kept in worker RAM; dashboard reading the master's live files.
- **3.1 Pipeline** — `src/prep/*.py`: OSM → road graph → flood closure → villages + depots → contraction → binary files.
- **3.2 Sequential baseline** — `src/seq/table_seq.cpp`, `src/seq/route_seq.cpp`; Dijkstra with early stop (`src/common/dijkstra.hpp`); routing = full-truck trips + Clarke–Wright savings + large neighbourhood search, seeded per region so it is deterministic (`src/common/vrp.hpp`). Demand = ceil(people/7) family packs; truck = 500 packs.
- **3.3 Shared memory (OpenMP)** — `src/omp/table_omp.cpp`, `rows_from()` in `src/common/region.hpp`: one Dijkstra per thread with private state, `schedule(dynamic,1)`, `reduction(+)` for checksums; no shared writes → no races.
- **3.4 Distributed** — `src/common/net.hpp`, `src/dist/master.cpp`, `src/dist/worker.cpp`: Winsock TCP, length-prefixed messages (HELLO, CONFIG, ASSIGN_REGION, REGION_DONE, HEARTBEAT, EXTRACT, ROWS, SOLVE, SOLVE_DONE, SHUTDOWN); **pull scheduling, largest region first (LPT), one region at a time**; **owner computes** (rows stay where computed); **memory-aware** assignment; exactly-once completion (PENDING / ASSIGNED / DONE).
- **3.5 Re-planning** — `master --serve 1`: close/open a depot or change truck capacity; only affected regions are re-solved from rows already in RAM; rows of moved villages are relayed between workers (or used in place if on the same worker); **zero shortest-path searches**.
- **3.6 Dashboard** — `dashboard/`: Python stdlib server + Leaflet map; live worker status, timeline, map, what-if buttons. One figure: `results/simulation/dashboard_rehearsal_close16.png`.
Keep code out of the text except tiny snippets (≤ 10 lines) if they explain something (e.g. the OpenMP loop).

### Section 4 — Correctness (0.75 page)
Table of checks (all in the repo):

| Check | Result | Evidence |
|---|---|---|
| C++ Dijkstra rows vs SciPy on the original (uncontracted) graph | identical | `src/validate/check_rows_scipy.py`, README |
| Contracted vs original graph | identical table checksums: `76c0e3f53a7928c6` (no flood), `568fceac94df8075` (flooded) | README / progress notes |
| OpenMP vs sequential (any threads, any schedule) | identical checksum `6abe528eb259621a` in all 100 runs | `results/timings/experiments_*.csv` |
| Distributed vs sequential, full plan | fingerprint `5d9a774b47770a6b` on both | `results/reference/route_seq_full_2022-08-27_desktop.txt`, `results/runs/2026-12-17_211139_route.log` |
| Re-plan vs from-scratch sequential | close 16 `7c3627f3387fac39`, capacity 300 `16673fae8ad73ea6` — equal | `results/reference/replan_references_2022-08-27.txt`, `results/runs/2026-12-18_104126_route.log` |
| After a worker crash | same fingerprints | §7 logs |

Explain the **fingerprint**: an order-independent hash of every route of every region (sum of per-region hashes), so equal fingerprints = identical plans regardless of which machine computed what.

### Section 5 — Shared-memory performance (Part 2) (1.75 pages)
Data: `results/timings/experiments_WASAYPC.csv` (laptop) and `experiments_WASAYPC Gaming.csv` (desktop), summarised in `results/analysis/summary.csv` and `speedup.csv`; figures `results/analysis/fig_speedup.png`, `fig_efficiency.png`, `fig_karpflatt.png`, `fig_schedule.png`, `fig_falseshare.png` (regenerate: `python scripts/analyse_experiments.py`).
Workload: 2,000 Dijkstra rows over 5,000 villages, flood 27 Aug; **5 repeats, median**; state physical cores.

| Machine | 1 thread | best | Speedup | Efficiency | Karp–Flatt |
|---|---|---|---|---|---|
| Desktop Ryzen 5 3600 (6C/12T) | 97.65 s | 10.28 s (12 T) | **9.50** | 79 % | 0.024 |
| Laptop i7-7600U (2C/4T) | 133.72 s | 56.38 s (4 T) | **2.37** | 59 % | 0.229 |

Must explain: where scaling stops and why (laptop: only 2 physical cores / 4 hardware threads, 8 threads = no gain; hyper-threads share execution units; memory bandwidth); scheduling comparison (desktop: static 10.53 s, dynamic 10.23 s, guided 10.40 s — dynamic best because rows have uneven cost); **false sharing found and fixed**: per-thread counters packed in one cache line 18.54 s → padded to 64 B 10.22 s (**1.81×**, desktop); small effect on the 2-core laptop (59.98 → 56.76 s) because fewer cores share the line. No races: each thread owns its Dijkstra state and its output rows.

### Section 6 — Distributed performance and scalability (2 pages)
Existing measurements:
- Table mode, 5,000 villages: laptop alone **203 s** → laptop + desktop **30.3 s** (`results/runs/2026-12-17_home_laptop+desktop_5000pts_2022-08-27.txt`).
- Full plan (60,333 villages) on laptop + desktop: **306.5 s**, 13.4 GB held (desktop 11.2 GB, laptop 2.2 GB) vs desktop sequential streaming 319.9 s (`results/timings/runs.csv`, logs). With the safer memory limit (18 Dec) the desktop filled at 9.7 GB and the laptop did 8 regions: 585.8 s — explain this trade-off (safety vs speed).
- **Two-laptop prediction**, measured share by share on one laptop (`results/simulation/SIMULATION_RESULTS.txt`): laptop 1 share 14.3 min / 5.86 GB, laptop 2 share 19.4 min / 7.54 GB → **≈ 19.5 min**; with the third laptop ≈ 12–15 min (`scripts/simulate_schedule.py`).
- Re-planning (`results/timings/replans.csv`): close depot 16 **15.5 s vs 320.9 s** from scratch (69.1 MB relayed); capacity 300 **15.0 s**; 20,000 villages close 16 **1.7 s**.
- **Computation vs communication** (required): each run's log ends with `compute X s, idle/comm Y s` per worker; re-plans log MB moved. Put these in a table.

**Strong and weak scaling on 1, 2, 3 nodes — MUST be run on Sunday (§6 below) and inserted here** with a speedup / efficiency / Karp–Flatt table and one figure. Compare with Part 1 predictions (Amdahl, Gustafson, comm model T = α + βn; targets in README §9).

### Section 7 — Fault tolerance (1 page)
Failure model (worker crash / network loss; master assumed reliable — say so as a limitation). Detection: **closed connection → instant**; silence → heartbeat timeout **10 s**. Recovery: unfinished and lost regions go back to PENDING and are recomputed by survivors (memory permitting); exactly-once results; in serve mode the lost rows are **rebuilt and checked** ("row checksum matches").
Evidence: crash tests (`results/runs/*crash*` tags in `results/timings/runs.csv`); 20,000-village crash while serving: laptop worker killed, desktop rebuilt 3 regions in 16 s, then close 16 gave the reference `57ea845e9c248fc1`; one-laptop rehearsal: 11 regions rebuilt, all checksums match.
**Recovery overhead**: from the Sunday crash run (§6 below): overhead = T(crash) − T(no crash), as % of T(no crash).
Also tell the **false-death bug** honestly (good engineering story): 3 s timeout + Wi-Fi + busy CPU → a living worker was dropped; fixed with 10 s timeout, time-critical heartbeat thread, above-normal master priority, near-miss warnings (log showed a 9.0 s silence that would have killed it before).

### Section 8 — Results for relief planning (0.75 page) — the "meaningful output"
Flood of **27 Aug 2022**, full Sindh (`results/runs/2026-12-17_211139_route.log`, `2026-12-18_104126_route.log`):
- **55,534 villages served (44.95 M people)**, 6,445,905 family packs, 4,885 full-truck trips + 8,378 routes, **18,776 truck-hours**.
- **4,777 villages (2,293,429 people) cut off**: no depot can reach them and get back.
- **Dadu depot** (region 6) keeps only 10 villages: its incoming roads are flooded — trucks can leave but not return.
- What-if: closing depot 16 (Qambar Shahdadkot) → 20,632 truck-hours (+1,856); trucks of 300 packs instead of 500 → **30,058 truck-hours (+60 %)**.
- Optional (Ahsan, if time): compare the four flood dates (commands in §6 below).
Use the dashboard screenshot as the figure.

### Section 9 — Targets vs results, limitations, improvements (0.5 page)
Table: each Part 1 target (README §9) → measured value → met / not met / changed, with one-line reason. Be honest (e.g. "detection ≤ 3 s" became "instant on crash, 10 s on silence"). Limitations: master is a single point of failure; full-size crash recovery needs spare memory on survivors; routes drawn as stop order, not road geometry; results depend on flood-map accuracy; Wi-Fi/hotspot bandwidth. Improvements: master checkpointing, splitting large regions, road-path reconstruction, more flood dates.

### Section 10 — Contributions, acknowledgements, references
Contribution table (final roles — **Abdul Wasay and Faseeh swapped relative to Part 1**):

| Member | Owns (code) | Experiments | Report sections | Demo |
|---|---|---|---|---|
| **Abdul Wasay Sial (233511)** | Distributed system: `net.hpp`, `master.cpp`, `worker.cpp`; fault tolerance; memory-aware scheduling; re-planning | Strong/weak scaling on 1–3 nodes; crash and recovery overhead; full-size runs | 6, 7, 9 | Runs the master laptop, crash demo |
| **Muhammad Ahsan Ali (233569)** | Data pipeline `src/prep/*`; sequential baseline `table_seq`, `route_seq`, `vrp.hpp`; validation `check_rows_scipy.py` | Correctness evidence; relief results; flood-date comparison | 1, 2, 4, 8 | Explains the problem, map and results |
| **Muhammad Faseeh Anjum (233583)** | OpenMP engine `dijkstra.hpp`, `table_omp.cpp`, OpenMP in `region.hpp`; dashboard `dashboard/` | Threads 1–8, scheduling, false sharing, Karp–Flatt | 3.3, 5 | Presents dashboard and OpenMP results |

All members: design discussions, testing, report review; **everyone must be able to explain the whole system** (viva is individual).

Acknowledgements (mandatory): data (OSM/Geofabrik ODbL, UNOSAT, Kontur CC BY 4.0, geoBoundaries CC BY 4.0); libraries (GCC/MSYS2, OpenMP/libgomp, Winsock, Python: numpy, scipy, shapely, pyogrio, osmium, h3, matplotlib, python-docx; Leaflet; OpenStreetMap tiles); **AI tools: Anthropic Claude (Claude Code) was used to assist with code, debugging, experiment scripts and drafting documentation; all results were produced by running the submitted code, and each member reviewed and can explain their part.**
References: the textbook list in the brief (Pacheco & Malensek; Grama et al.; van Steen & Tanenbaum; Kleppmann), OpenMP spec, plus Clarke & Wright (1964) savings algorithm, Shaw (1998) large neighbourhood search, Dijkstra (1959), UNOSAT 2022 flood report, Kontur dataset page.

---

## 4. What to include — and what NOT to include

**Include:** numbers with units and their source; one figure per key message; the changes table; honest limitations; the AI acknowledgement; captions that say what the reader should see ("Dynamic scheduling is 3 % faster than static because rows have uneven cost").

**Do NOT include:**
- Anything from the **rejected Apriori / Instacart project**.
- **Old-rule numbers**: the 20,000-village fingerprint `242d95c968103fbc`, the 102 s vs 688 s 20,000-village run (17 Dec, before the round-trip fix), and `results/reference/route_seq_20000_2022-08-27.txt` (git-ignored, outdated). Use only post-fix runs (from `2026-12-17_211139` on).
- **Part 1 estimates presented as measurements** (README §9 lists them; e.g. "0.12 s per Dijkstra", "f = 0.02") — replace with measured values or label them "predicted (Part 1)".
- Long code listings, raw log dumps, terminal screenshots (one small log excerpt for the crash is fine), AI chat text.
- 3-node claims that were not actually run (if the Sunday runs fail, say so and report 2-node results).
- WorldPop (not used), "replication" fault tolerance (not built), WSL (not used).

---

## 5. Where every number and figure lives

| What | File |
|---|---|
| OpenMP raw timings (5 repeats) | `results/timings/experiments_WASAYPC.csv`, `results/timings/experiments_WASAYPC Gaming.csv` |
| OpenMP medians, speedup, efficiency, Karp–Flatt | `results/analysis/summary.csv`, `results/analysis/speedup.csv` |
| OpenMP figures | `results/analysis/fig_*.png` (script `scripts/analyse_experiments.py`) |
| Every distributed run (one line each) | `results/timings/runs.csv` |
| Every re-plan (time, regions, MB moved, fingerprint) | `results/timings/replans.csv` |
| Full logs of every run | `results/runs/*.log` |
| Sequential references and fingerprints | `results/reference/*.txt` |
| Two-laptop simulation, memory trace, rehearsal screenshot | `results/simulation/` |
| Scheduling prediction model | `scripts/simulate_schedule.py`, `results/simulation/schedule_prediction.txt` |
| Third-laptop specs | `scripts/node_check.py` result: DESKTOP-LP47U92, i7-7820HQ 4C/8T, 8.5 GB, limit 1.72 GB (≈ 4 GB with Notepad closed) |
| Part 1 targets and predictions | `README.md` §9, `Part1_Flood/CCP_Part1_Design_Report_Flood_Routing.pdf` |
| Part 1 figures | `Part1_Flood/figures/` |

Hardware to state: laptops **Intel i7-7600U, 2 cores / 4 threads, 16 GB**; third laptop **i7-7820HQ, 4 cores / 8 threads, 8.5 GB**; desktop **AMD Ryzen 5 3600, 6 cores / 12 threads, 16 GB** (development, OpenMP experiments, references); Windows 10/11; GCC 16.2 (MSYS2 UCRT64) `-O3 -fopenmp`, static builds; network: home Wi-Fi / Windows Mobile Hotspot.

---

## 6. Experiments still to run (Sunday rehearsal, ~45 min) — owner: Abdul Wasay

Use the 3 laptops on the hotspot (`COMMANDS.txt` Parts 0–3 for setup). Each run prints a line `PLAN COMPLETE in X s` and appends a row to `results/timings/runs.csv`. Laptop 1 = master laptop. Start workers in the order laptop1, laptop2, laptop3 and use `--workers N`.

**A. Strong scaling** (same problem, 20,000 villages, more nodes) — expected fingerprint `046442338910be8c`:
```
.\build\master.exe --mode route --points 20000 --workers 1 --expect 046442338910be8c --tag strong-1node
.\build\master.exe --mode route --points 20000 --workers 2 --expect 046442338910be8c --tag strong-2nodes
.\build\master.exe --mode route --points 20000 --workers 3 --expect 046442338910be8c --tag strong-3nodes
```
(1 node ≈ 11 min, 2 ≈ 6 min, 3 ≈ 4 min.)

**B. Weak scaling** (≈ 7,000 villages per node):
```
.\build\master.exe --mode route --points 7000  --workers 1 --tag weak-1node
.\build\master.exe --mode route --points 14000 --workers 2 --tag weak-2nodes
.\build\master.exe --mode route --points 21000 --workers 3 --tag weak-3nodes
```

**C. Recovery overhead** (3 nodes, laptop 2's worker crashes on purpose after 3 regions):
```
.\build\master.exe --mode route --points 20000 --workers 3 --expect 046442338910be8c --tag crash-3nodes
laptop 2 (in worker_pack):  .\worker.exe --master MASTER_IP --name laptop2 --die-after 3
```
Overhead = T(crash-3nodes) − T(strong-3nodes).

**D. Sequential time for "speedup vs sequential"** (any laptop, ~25–30 min, can run Saturday night):
```
.\build\route_seq.exe --flood 2022-08-27 --points 20000 --threads 1 --out results
```

**E. (Optional, Ahsan) flood-date comparison** — on the desktop or any laptop, ~5 min each on the desktop:
```
.\build\route_seq.exe --flood 2022-08-06 --points 0 --threads 12 --out results
.\build\route_seq.exe --flood 2022-08-15 --points 0 --threads 12 --out results
.\build\route_seq.exe --flood 2022-08-31 --points 0 --threads 12 --out results
```
Compare served / cut-off people and truck-hours with 27 Aug.

Table to fill (strong scaling; T₁ = 1-node time; nodes are not identical — state it):

| Nodes | Time (s) | Speedup T₁/Tₙ | Efficiency S/n | Karp–Flatt e | Compute / comm per worker |
|---|---|---|---|---|---|
| 1 | | 1.00 | 100 % | – | |
| 2 | | | | | |
| 3 | | | | | |

Weak-scaling efficiency = T(1 node, 7,000) / T(n nodes, 7,000·n). After the rehearsal, commit `results/timings/runs.csv` and `results/runs/` so the numbers are in the repo.

---

## 7. Contribution statement (separate 1-page PDF in the ZIP)

Title "Contribution Statement — CCP Part 3", the three members with roll numbers, the role table from §3 Section 10, one paragraph per member (what they built, tested and wrote), the AI-tools sentence, and a line *"Each member has reviewed the final report and can explain the complete system."* followed by three names and signatures/dates.

---

## 8. Final checks before exporting

- [ ] ≤ 12 pages including the title page; TNR 12 pt; A4; title page lists all members
- [ ] Every figure and table is referenced in the text and has a caption
- [ ] Every number matches a file in §5 or a Sunday run (no estimates as results)
- [ ] Strong + weak scaling and the recovery overhead are in the report (or honestly marked as not run)
- [ ] Part 1 targets compared with results; design changes listed with reasons
- [ ] Contributions + AI acknowledgement + data licences present
- [ ] Spell-check; same terms throughout (village, depot, region, worker, master, row, re-plan)

## 9. The ZIP (submit by Sunday 11:59 pm)

Name: **`CCP_Part3_233511_233569_233583.zip`**, containing:
```
CCP_Part3_Final_Report.pdf
CCP_Part3_Contribution_Statement.pdf
source.zip           <- git archive (all code, scripts, results, README, COMMANDS.txt)
pdc-project.bundle   <- complete Git history
```
Make the last two in the repo folder (after the final commit):
```
git archive --format=zip -o source.zip HEAD
git bundle create pdc-project.bundle --all
```
Do **not** put the data (`data_flood/`), `build/` or `deploy/` in the ZIP (size); README §6 / `SETUP_ON_NEW_PC.txt` explain how to download and rebuild them.
