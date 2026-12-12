# CCP Part 1 (Revised) – Distributed Flood-Relief Routing

Group: Abdul Wasay Sial (233511), Muhammad Ahsan Ali (233569), Muhammad Faseeh Anjum (233583)

- `CCP_Part1_Design_Report_Flood_Routing.pdf` – design report (submission copy)
- `CCP_Part1_Design_Report_Flood_Routing.docx` – editable source
- `profiling/profile_roads.py` – builds the Sindh road graph from OpenStreetMap and times shortest-path searches
- `profiling/profile_output.json` – its measured output (used in Table 1)
- `make_figures.py`, `make_report.py`, `to_pdf.ps1` – regenerate the figures, the DOCX and the PDF

Reproduce the profiling: download https://download.geofabrik.de/asia/pakistan-latest.osm.pbf into
`profiling/osm/`, `pip install osmium scipy numpy`, then run `python profiling/profile_roads.py`.
