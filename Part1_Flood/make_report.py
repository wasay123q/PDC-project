"""Builds the revised Part 1 design report (DOCX): distributed flood-relief routing."""
import json, os
from docx import Document
from docx.shared import Pt, Inches, RGBColor
from docx.enum.text import WD_ALIGN_PARAGRAPH, WD_BREAK
from docx.enum.table import WD_TABLE_ALIGNMENT
from docx.oxml.ns import qn
from docx.oxml import OxmlElement

HERE = os.path.dirname(os.path.abspath(__file__))
FIG = os.path.join(HERE, "figures")
OUT = os.path.join(HERE, "CCP_Part1_Design_Report_Flood_Routing.docx")
FONT = "Times New Roman"
P = json.load(open(os.path.join(HERE, "profiling", "profile_output.json")))

doc = Document()
sec = doc.sections[0]
sec.page_width, sec.page_height = Inches(8.27), Inches(11.69)  # A4
for side in ("left_margin", "right_margin", "top_margin", "bottom_margin"):
    setattr(sec, side, Inches(1))


def set_font(style, size, bold=False, italic=False):
    style.font.name = FONT
    style.font.size = Pt(size)
    style.font.bold = bold
    style.font.italic = italic
    style.font.color.rgb = RGBColor(0, 0, 0)
    rpr = style.element.get_or_add_rPr()
    rfonts = rpr.find(qn("w:rFonts"))
    if rfonts is None:
        rfonts = OxmlElement("w:rFonts"); rpr.append(rfonts)
    for a in ("w:ascii", "w:hAnsi", "w:cs", "w:eastAsia"):
        rfonts.set(qn(a), FONT)
    for a in ("w:asciiTheme", "w:hAnsiTheme", "w:cstheme", "w:eastAsiaTheme"):
        if rfonts.get(qn(a)) is not None:
            del rfonts.attrib[qn(a)]


normal = doc.styles["Normal"]
set_font(normal, 12)
normal.paragraph_format.space_after = Pt(6)
normal.paragraph_format.line_spacing = 1.0
for name, size in (("Heading 1", 14), ("Heading 2", 12)):
    st = doc.styles[name]
    set_font(st, size, bold=True)
    st.paragraph_format.space_before = Pt(10 if name == "Heading 1" else 6)
    st.paragraph_format.space_after = Pt(4)
    st.paragraph_format.keep_with_next = True
for name in ("List Bullet", "List Number"):
    set_font(doc.styles[name], 12)
    doc.styles[name].paragraph_format.space_after = Pt(2)
set_font(doc.styles["Caption"], 10, italic=True)


def p(text="", bold_lead=None, align=None, size=None, after=None):
    para = doc.add_paragraph()
    if bold_lead:
        r = para.add_run(bold_lead); r.bold = True
        if size: r.font.size = Pt(size)
    r = para.add_run(text)
    if size: r.font.size = Pt(size)
    if align: para.alignment = align
    if after is not None: para.paragraph_format.space_after = Pt(after)
    return para


def bullets(items, style="List Bullet"):
    for it in items:
        para = doc.add_paragraph(style=style)
        if isinstance(it, tuple):
            r = para.add_run(it[0]); r.bold = True
            para.add_run(it[1])
        else:
            para.add_run(it)


def shade(cell, hex_fill):
    tcpr = cell._tc.get_or_add_tcPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear"); shd.set(qn("w:color"), "auto"); shd.set(qn("w:fill"), hex_fill)
    tcpr.append(shd)


def table(header, rows, widths, size=10):
    t = doc.add_table(rows=1, cols=len(header))
    t.style = "Table Grid"
    t.alignment = WD_TABLE_ALIGNMENT.CENTER
    for i, h in enumerate(header):
        c = t.rows[0].cells[i]
        c.text = ""
        r = c.paragraphs[0].add_run(h); r.bold = True; r.font.size = Pt(size)
        shade(c, "D9E2F3")
    hdr = OxmlElement("w:tblHeader"); hdr.set(qn("w:val"), "true")
    t.rows[0]._tr.get_or_add_trPr().append(hdr)
    for row in rows:
        cells = t.add_row().cells
        for i, v in enumerate(row):
            cells[i].text = ""
            r = cells[i].paragraphs[0].add_run(str(v)); r.font.size = Pt(size)
    for row in t.rows:
        for i, w in enumerate(widths):
            row.cells[i].width = Inches(w)
            for para in row.cells[i].paragraphs:
                para.paragraph_format.space_after = Pt(0)
    doc.add_paragraph().paragraph_format.space_after = Pt(0)
    return t


def caption(text):
    c = doc.add_paragraph(text, style="Caption")
    c.alignment = WD_ALIGN_PARAGRAPH.CENTER
    c.paragraph_format.space_after = Pt(8)


def figure(fname, width, cap):
    para = doc.add_paragraph(); para.alignment = WD_ALIGN_PARAGRAPH.CENTER
    para.paragraph_format.keep_with_next = True
    para.paragraph_format.space_after = Pt(2)
    para.add_run().add_picture(os.path.join(FIG, fname), width=Inches(width))
    caption(cap)


def equation(text):
    para = doc.add_paragraph(); para.alignment = WD_ALIGN_PARAGRAPH.CENTER
    r = para.add_run(text); r.italic = True
    para.paragraph_format.space_after = Pt(4)


nodes, edges = P["sindh_graph_nodes"], P["sindh_graph_directed_edges"]
ps = P["places_sindh"]; places_sindh = sum(ps.values())
t_row = P["dijkstra_seconds_per_source_scipy_1thread"]

# ------------------------------------------------------------------ title page
for _ in range(4):
    doc.add_paragraph()
p("Complex Computing Problem (CCP)", align=WD_ALIGN_PARAGRAPH.CENTER, size=16).runs[0].bold = True
p("Part 1: Problem Analysis and Design Report (Revised Proposal)", align=WD_ALIGN_PARAGRAPH.CENTER, size=14)
doc.add_paragraph()
p("Distributed Flood-Relief Routing on Pakistan's Damaged Road Network",
  align=WD_ALIGN_PARAGRAPH.CENTER, size=14).runs[0].bold = True
p("Domain E: Own Proposal (2022 Sindh floods, OpenStreetMap road network)", align=WD_ALIGN_PARAGRAPH.CENTER)
doc.add_paragraph()
p("Parallel and Distributed Computing (CS-426), BSCS-VII", align=WD_ALIGN_PARAGRAPH.CENTER)
doc.add_paragraph()
p("Group Members", align=WD_ALIGN_PARAGRAPH.CENTER).runs[0].bold = True
tm = doc.add_table(rows=1, cols=2); tm.style = "Table Grid"; tm.alignment = WD_TABLE_ALIGNMENT.CENTER
for i, h in enumerate(("Name", "Roll No.")):
    tm.rows[0].cells[i].text = ""; tm.rows[0].cells[i].paragraphs[0].add_run(h).bold = True
    shade(tm.rows[0].cells[i], "D9E2F3")
for n_, rno in (("Abdul Wasay Sial", "233511"), ("Muhammad Ahsan Ali", "233569"),
                ("Muhammad Faseeh Anjum", "233583")):
    c = tm.add_row().cells; c[0].text = n_; c[1].text = rno
for row in tm.rows:
    row.cells[0].width = Inches(3.0); row.cells[1].width = Inches(1.5)
doc.add_paragraph()
p("Revised submission after the Part 1 design review, December 2026", align=WD_ALIGN_PARAGRAPH.CENTER)
doc.add_paragraph().add_run().add_break(WD_BREAK.PAGE)

# ------------------------------------------------------------------ 1. Problem
doc.add_heading("1. Problem Definition", level=1)
p("In the 2022 monsoon floods about one third of Pakistan was under water, and 13,000 km of roads and "
  "410 bridges were damaged. Relief agencies had trucks and supplies, but reaching villages was slow "
  "because many roads were cut and there was no plan for which truck should go where on the roads that "
  "were still open. Sindh was the worst-affected province.")
p("Our question: given relief depots, flood-affected settlements, a fleet of trucks, and the roads "
  "that are flooded on a given day, which delivery routes reach every settlement in the shortest time, and "
  "which damaged roads cost the most delivery time? This is a multi-depot capacitated vehicle routing "
  "problem (VRP) on a real, partly flooded road network. It is NP-hard: even a small instance has an "
  "astronomical number of valid route plans, so the task is to find a very good plan, not just any plan.")
bullets([
    ("Input: ", "the Sindh road network from OpenStreetMap; the 2022 flood extent for chosen dates (roads under water are removed); "
                "delivery points from the WorldPop population grid; district headquarters as depots; truck capacity."),
    ("Output 1: ", "a travel-time table between all delivery points on the flooded network."),
    ("Output 2: ", "a delivery plan: routes per truck, arrival time at every point, trucks needed per depot."),
    ("Output 3 (insights): ", "a repair-priority list of damaged roads and bridges ranked by truck-hours saved; points that cannot be reached by road; districts where an extra depot helps most."),
])
p("Assumptions: demand at a point is proportional to its population (actual relief requests are not public); "
  "a road is closed if it intersects the flood extent; travel speed depends on road class; the master process "
  "does not fail (only workers do).")

# ------------------------------------------------------------------ 2. Why distributed
doc.add_heading("2. Why Distribution Is Necessary", level=1)
p("Route optimisation looks up the travel time between two points millions of times, so the full table of "
  "travel times must be held in memory: a lookup in RAM takes about 100 ns, while computing it on demand "
  f"takes a shortest-path search of {t_row:.2f} s (measured, Section 3), and a random read from an SSD "
  "takes about 100 µs, roughly 1,000 times slower than RAM. The table grows with the square of the "
  "number of points: n points need 4n² bytes (one 32-bit travel time per pair).")
figure("fig1_memory.png", 5.6, "Figure 1. Size of the travel-time table compared with the memory of our laptops.")
p("OpenStreetMap lists only "
  f"{places_sindh:,} settlements in Sindh, far fewer than really exist, so we use populated 1 km cells "
  "of the WorldPop grid as delivery points. Our planned instance has about 60,000 points, giving a 14.4 GB "
  "table. Each laptop has 16 GB of RAM, of which about 12 GB is usable after the operating system, so the "
  "table cannot be held by one laptop. Split across the nodes it needs 7.2 GB per laptop with two nodes, "
  "or 4.8 GB per node with three. Distribution is therefore what makes the full instance solvable at all, "
  "not only a way to make it faster. The exact number of populated cells is measured when the WorldPop "
  "data is processed in Part 2; the cell size (1 km or 2 km) is the parameter that sets the table size.")

# ------------------------------------------------------------------ 3. Data
doc.add_heading("3. Dataset and Workload Analysis", level=1)
p("All data is public and free. We profiled the OpenStreetMap extract for Pakistan (Geofabrik) with a "
  "script (profiling/profile_roads.py) that builds the drivable road graph for Sindh and times shortest-path "
  "searches on this laptop (Intel Core i7-7600U). Table 1 lists the measured values.")
table(["Measure", "Value"], [
    ("OpenStreetMap extract for Pakistan", f"{P['pbf_mb']} MB (compressed PBF)"),
    ("Drivable road ways in Pakistan", f"{P['pakistan_drivable_ways']:,} ({P['pakistan_drivable_km']:,} km)"),
    ("Sindh road graph: junctions (nodes)", f"{nodes:,}"),
    ("Sindh road graph: directed road segments", f"{edges:,}"),
    ("Largest connected part of the Sindh graph", f"{P['sindh_largest_component_nodes']:,} nodes ({P['sindh_largest_component_nodes']/nodes:.1%})"),
    ("Sindh graph in compact form (CSR)", f"{P['sindh_graph_csr_mb']} MB"),
    ("Settlements in OpenStreetMap, Sindh", f"{places_sindh:,} (villages {ps.get('village',0):,}, hamlets {ps.get('hamlet',0):,}, towns {ps.get('town',0)}, cities {ps.get('city',0)})"),
    ("One shortest-path search over all of Sindh", f"{t_row:.3f} s (single thread, SciPy Dijkstra)"),
    ("Parsing the PBF file in Python", f"{P['parse_seconds']:.0f} s"),
], [3.0, 3.2])
caption("Table 1. Measured characteristics of the Sindh road network (OpenStreetMap, December 2026 extract).")
p("Further sources, all free: the 2022 flooded-roads dataset (IKCEST, 25 Aug – 3 Sep 2022) and the "
  "TU Wien Sentinel-1 flood maps (10 Aug – 23 Sep 2022) give the flood extent; the WorldPop 1 km "
  "population grid gives delivery points and demand. Three findings drive the design. First, the road "
  "graph itself is small (84 MB), so every node keeps a full copy and only the table is split. Second, the "
  "table is the memory problem: 60,000 points need 3.6 billion entries. Third, parsing takes 202 s, so the "
  "graph is converted once into a binary file before any timed run.")

# ------------------------------------------------------------------ 4. Sequential
doc.add_heading("4. Sequential Algorithm, Hotspots and Serial Fraction", level=1)
bullets([
    ("Stage 0, preparation (offline): ", "build the road graph, remove flooded roads, contract chains of degree-2 nodes, and snap each delivery point to its nearest road node."),
    ("Stage 1, travel-time table (hotspot 1): ", "one Dijkstra search from every delivery point; each search fills one row of the table."),
    ("Stage 2, route optimisation (hotspot 2): ", "build an initial plan with the Clarke–Wright savings method, then improve it with large neighbourhood search (LNS): repeatedly remove 10–20% of the points from their routes and reinsert them in the cheapest position."),
    ("Stage 3, insights: ", "for each damaged road or bridge, reopen it, recompute the depot rows only, and measure the truck-hours saved."),
], style="List Number")
p(f"Profiling result. One Dijkstra search over the full Sindh graph takes {t_row:.3f} s, so the table for "
  f"60,000 points would take about {60000*t_row/3600:.1f} hours on one core. Contracting degree-2 chains "
  "typically removes most nodes of an OpenStreetMap graph; we plan for about 0.12 s per search (an estimate "
  "to be measured in Part 2), or about 2 hours on one core. Stage 1 is almost fully parallel because every "
  "row is independent. The serial parts are loading the graph, handing out work and, in Stage 2, merging "
  "region plans and coordinating border moves. Our planning estimates are f = 0.02 for Stage 1 and f = 0.10 "
  "for Stage 2; both will be replaced by measured values from the timed C++ baseline in Part 2.")

# ------------------------------------------------------------------ 5. Targets
doc.add_heading("5. Measurable Performance Targets", level=1)
p("Hardware: two laptops with an Intel Core i7 (7th generation, 2 physical cores, 4 hardware threads, 16 GB "
  "RAM each). For scaling experiments a desktop (AMD Ryzen 5 3600, 6 cores, 12 threads) is the third "
  "physical node. Speedup is measured on a 20,000-point instance (1.6 GB table) that still fits in one laptop; "
  "the full 60,000-point instance runs only on the cluster.")
table(["Metric", "Target"], [
    ("Full 60,000-point instance", "completes in memory on the cluster; shown not to fit on one laptop"),
    ("Stage 1 speedup, 1 laptop, 2 / 4 threads", "≥ 1.8× / ≥ 2.1× (20,000-point instance)"),
    ("Stage 1 speedup, 2 laptops, all threads", "≥ 3.8× against the sequential baseline"),
    ("Stage 1 with the desktop as third node", "≥ 70% of the capacity-weighted ideal speedup"),
    ("Stage 2 route quality, Design A vs Design B", "Design A total travel time within 5% of Design B"),
    ("Communication time", "≤ 10% of total run time"),
    ("Recovery from one killed worker", "correct output; detection ≤ 3 s; overhead ≤ 30%"),
    ("Correctness", "table rows identical to a single-machine computation; every plan passes the validator"),
], [3.0, 3.2])
caption("Table 2. Performance, scalability and recovery targets.")

# ------------------------------------------------------------------ 6. Design
doc.add_heading("6. Parallel and Distributed Design", level=1)
figure("fig2_pipeline.png", 5.4, "Figure 2. Processing pipeline. Stages 1 and 2 run on the cluster.")
doc.add_heading("6.1 Decomposition and mapping", level=2)
p("Stage 1 uses data decomposition over table rows with an owner-computes rule: the 60,000 rows are cut into "
  "row blocks, and a worker that computes a block keeps it in its own memory. Rows never travel over the "
  "network, only short task and completion messages do. Rows are grouped by district, so a worker owns the "
  "rows of whole districts; this makes Stage 2 local. Stage 2 uses domain decomposition: each worker "
  "optimises the routes of the districts whose rows it holds (Design A, Section 8).")
doc.add_heading("6.2 Shared-memory level (OpenMP)", level=2)
bullets([
    ("Parallel searches: ", "4 OpenMP threads per laptop each run independent Dijkstra searches over the shared, read-only road graph."),
    ("Private working memory: ", "each thread has its own distance array and priority queue (about 35 MB each), so no locks are needed."),
    ("Scheduling: ", "schedule(dynamic), because searches from isolated or flood-cut points finish much faster than searches from well-connected ones."),
    ("False sharing: ", "per-thread counters are padded to 64-byte cache lines; each thread writes its finished row to a separate part of the table."),
])
doc.add_heading("6.3 Distributed level, communication and load balancing", level=2)
p("The master and workers communicate over TCP sockets with length-prefixed binary messages; MPI is not used "
  "because a standard MPI job aborts when one process fails. Load balancing is pull-based: an idle worker "
  "asks for the next row block, so the faster desktop simply takes more blocks. In Stage 2, workers exchange "
  "only border information. Demonstration setup: only two laptops are available, so the third node is a "
  "virtual machine on the second laptop, which the brief allows; scaling results are measured on three "
  "physical nodes (two laptops and the desktop).")

figure("fig3_architecture.png", 5.2, "Figure 3. Cluster architecture: one master, one multi-threaded worker per node.")

# ------------------------------------------------------------------ 7. Fault tolerance
doc.add_heading("7. Fault Tolerance", level=1)
bullets([
    ("Failure model: ", "crash-stop of one worker process, virtual machine or node. Master failure, corrupted data and malicious nodes are out of scope."),
    ("Detection: ", "heartbeats every 1 s; a worker is declared dead after 3 missed beats or at once if its socket closes."),
    ("Replication: ", "each finished row block is written to its owner's disk and copied to one peer's disk, so no finished work is lost when a node dies."),
    ("Recovery: ", "blocks that were in progress return to PENDING and are recomputed by survivors; the dead worker's finished blocks are loaded by survivors from the replica; its districts in Stage 2 are reassigned."),
    ("Capacity rule: ", "the table size is chosen so the surviving nodes can still hold it (14.4 GB over 3 workers leaves room for one failure). This is our trade-off between fault tolerance and problem size."),
    ("Consistency: ", "a block or region result is accepted only once; late duplicates are dropped. Rows are deterministic, so recomputed rows are identical to lost ones."),
])

# ------------------------------------------------------------------ 8. Alternatives
doc.add_heading("8. Candidate Designs and Selection", level=1)
p("Stage 1 has one natural design (independent rows). The real choice is in Stage 2, where route quality "
  "competes with communication: this is the brief's accuracy versus communication conflict.")
figure("fig4_designs.png", 5.8, "Figure 4. The two candidate designs for distributed route optimisation.")
table(["Criterion", "Design A: region decomposition (selected)", "Design B: global cooperative search"], [
    ("Work split", "each node routes its own districts", "all nodes search the whole problem"),
    ("Remote distance lookups", "only for border points, cached after first use", "thousands per search iteration"),
    ("Estimated traffic per run", "about 0.15 GB (1,000 border points)", "about 2 GB (10,000 iterations)"),
    ("Transfer time, 1 GbE / Wi-Fi", "≈ 1.4 s / 15 s", "≈ 18 s / 200 s"),
    ("Route quality", "small loss at district borders", "best possible with LNS"),
    ("Effect of a failure", "only that node's districts are redone", "all nodes slow down while rows are restored"),
], [1.7, 2.35, 2.35], size=9.5)
caption("Table 3. Comparison of the candidate designs (traffic figures are planning estimates).")
p("We select Design A. It sends about 13 times less data, which matters on a university Wi-Fi network, and a "
  "failure affects only one region. Its risk is lower quality at district borders. Decision rule: in Part 2 "
  "we run both designs on a 20,000-point instance; if Design A is more than 5% worse than Design B, we add "
  "more border-exchange rounds, and if that does not close the gap we switch to Design B and record why.")

# ------------------------------------------------------------------ 9. Prediction
doc.add_heading("9. Performance Prediction", level=1)
p("We use Amdahl's law (fixed problem size), Gustafson's law (problem grown with the cluster) and the "
  "Karp–Flatt metric e to check measured results:")
equation("S_Amdahl(p) = 1 / [ f + (1 − f) / p ]")
equation("S_Gustafson(p) = p − f (p − 1)")
equation("e = (1/S − 1/p) / (1 − 1/p)")
p("Hyper-threading is counted as 1.2 cores per physical pair (an assumption we will measure), so one laptop "
  "with 4 threads is about 2.4 effective cores. Table 4 gives the predictions for Stage 1 (f = 0.02) and "
  "Stage 2 (f = 0.10).")
table(["Configuration", "Effective p", "Stage 1 (Amdahl)", "Stage 2 (Amdahl)", "Stage 1 (Gustafson)"], [
    ("1 laptop, 2 threads", "2", "1.96", "1.82", "1.98"),
    ("1 laptop, 4 threads", "2.4", "2.33", "2.11", "2.37"),
    ("1 laptop, 8 threads (over-subscribed)", "2.4", "≤ 2.33", "≤ 2.11", "—"),
    ("2 laptops, 4 threads each", "4.8", "4.46", "3.48", "4.72"),
], [2.3, 0.9, 1.1, 1.1, 1.1], size=10)
caption("Table 4. Predicted speedup (planning estimates of f).")
p("Communication model: a message of n bytes costs T = α + βn, with α ≈ 0.5 ms and "
  "β ≈ 9 ns per byte on 1 GbE or ≈ 100 ns per byte on Wi-Fi. Stage 1 sends only control "
  "messages because rows stay with their owner, so its communication cost is negligible. With an estimated "
  "2 hours of sequential Stage 1 work, two laptops are predicted to finish the table in about 27 minutes. "
  "For Stage 2, Design A adds about 15 s of Wi-Fi transfer and Design B about 200 s, which supports the "
  "choice of Design A.")

# ------------------------------------------------------------------ 10. Tests
doc.add_heading("10. Test Plan and Experiment Plan", level=1)
bullets([
    ("Known-answer test: ", "a hand-made road network of 10 nodes with travel times and routes worked out by hand."),
    ("Table correctness: ", "on a 5,000-point instance the whole distributed table must equal a single-machine table; on the full instance 200 random rows are recomputed on one machine and must be identical."),
    ("Parallel = sequential: ", "Design A with fixed random seeds per district gives the same plan whichever node runs a district, so the distributed plan must equal the sequential plan exactly."),
    ("Plan validator: ", "an independent checker confirms every point is served once, no truck exceeds capacity, no flooded road is used, and recomputes the total travel time."),
    ("Fault tests: ", "kill a worker during Stage 1 and during Stage 2; output must still pass all checks."),
])
table(["Experiment", "Settings", "Measured"], [
    ("Thread scaling", "1, 2, 4, 8 threads; static vs dynamic", "time, speedup, efficiency"),
    ("False sharing", "padded vs unpadded per-thread counters", "time before and after the fix"),
    ("Strong scaling", "1, 2, 3 nodes, 20,000 points", "speedup, efficiency, Karp–Flatt e"),
    ("Weak scaling", "20,000 points per node", "time per node, scaled speedup"),
    ("Memory limit", "60,000 points on 1 laptop vs cluster", "out-of-memory or out-of-core time"),
    ("Design A vs B", "20,000 points, LAN and Wi-Fi", "travel time of plan, traffic, run time"),
    ("Recovery", "one worker killed in Stage 1 and Stage 2", "detection time, redone work, overhead"),
], [1.6, 2.6, 2.2], size=10)
caption("Table 5. Experiment plan. Every run is repeated 5 times; the median is reported and raw times are saved to CSV.")

# ------------------------------------------------------------------ 11. Work plan
doc.add_heading("11. Work Plan, Roles and Risks", level=1)
table(["Member", "Main responsibility", "Shared work"], [
    ("Abdul Wasay Sial (233511)", "OpenMP shortest-path engine for Stage 1; scheduling and false-sharing experiments", "Part 2 timing and plots"),
    ("Muhammad Ahsan Ali (233569)", "Stage 0 data pipeline (roads, flood map, population); sequential baseline; plan validator", "Profiling, insights (Stage 3)"),
    ("Muhammad Faseeh Anjum (233583)", "Master and workers, row-block distribution, replication and recovery, Stage 2 border exchange", "Part 3 scaling and failure demo"),
], [2.0, 2.8, 1.6], size=10)
caption("Table 6. Division of work. All members write the reports and must explain the whole system.")
bullets([
    ("Part 2: ", "data pipeline, sequential baseline and validator, OpenMP Stage 1 with thread experiments, progress report."),
    ("Part 3: ", "distributed Stages 1 and 2, replication and recovery, scaling experiments, insights, final report and demo."),
])
table(["Risk", "Mitigation"], [
    ("Flood map does not match the road data well", "use two independent flood sources; report how many roads each closes"),
    ("Fewer populated cells than planned", "use smaller cells (0.5 km) or add a second flood date to reach the table size"),
    ("Only 2 laptops at the demo", "third node as a virtual machine; scaling results measured with the desktop"),
    ("Free disk space for replicas (about 10 GB per node)", "free space on each laptop before Part 3"),
    ("Wi-Fi bandwidth and firewall", "Design A keeps traffic low; open one fixed port; test before Part 3"),
], [3.0, 3.4], size=10)
caption("Table 7. Main risks and mitigations.")

# ------------------------------------------------------------------ References
doc.add_heading("References", level=1)
for ref in [
    "G. Clarke and J. W. Wright, “Scheduling of vehicles from a central depot to a number of delivery points,” Operations Research, 12(4), 1964.",
    "P. Shaw, “Using constraint programming and local search methods to solve vehicle routing problems,” Proc. CP, 1998.",
    "S. Ropke and D. Pisinger, “An adaptive large neighborhood search heuristic for the pickup and delivery problem with time windows,” Transportation Science, 40(4), 2006.",
    "E. W. Dijkstra, “A note on two problems in connexion with graphs,” Numerische Mathematik, 1, 1959.",
    "A. H. Karp and H. P. Flatt, “Measuring parallel processor performance,” Communications of the ACM, 33(5), 1990.",
    "United Nations, Pakistan 2022 Floods Response Plan, 2022. https://pakistan.un.org/en/download/115254/197499",
    "OpenStreetMap contributors, Pakistan extract, Geofabrik. https://download.geofabrik.de/asia/pakistan.html",
    "Dataset of flooded roads across Pakistan (2022), IKCEST-DRR. https://ikcest-drr.data.ac.cn/data/9be5f",
    "WorldPop, Pakistan population counts, 1 km grid. https://www.worldpop.org/",
    "P. Pacheco and M. Malensek, An Introduction to Parallel Programming, 2nd ed., Morgan Kaufmann, 2021.",
]:
    para = doc.add_paragraph(ref)
    para.paragraph_format.space_after = Pt(2)
    for r in para.runs: r.font.size = Pt(11)

doc.save(OUT)
print("saved", OUT)
