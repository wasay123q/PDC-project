// Sequential baseline for Stages 1+2: relief routing for every depot's service region.
//
// Usage: route_seq [--flood DATE] [--points K] [--threads T] [--capacity Q] [--iters N] [--out DIR]
//                  [--close D1,D2,...]
//   Region of a point = the open depot with the shortest round trip on the flooded roads.
//   --close  depots out of service (their points move to other depots). This is the from-scratch
//            reference for the distributed re-plan (master --serve), which must give the same plan.
//   Points no depot can reach (or that cannot return to their depot) are reported as cut off.
// Writes DIR/plan_<DATE>.csv (one line per stop) and DIR/cutoff_<DATE>.csv.
// With --threads 1 this is the purely sequential baseline; more threads only speed up the
// travel-time rows (OpenMP) and give the identical plan.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../common/data.hpp"
#include "../common/dijkstra.hpp"
#include "../common/plan_io.hpp"
#include "../common/region.hpp"

int main(int argc, char** argv) {
    std::string dir = "data_flood/prepared", flood = "2022-08-27", outdir = "results";
    uint32_t K = 0;
    int threads = 1;
    std::string close_list;
    RouteParams prm;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string a = argv[i], v = argv[i + 1];
        if (a == "--flood") flood = v;
        else if (a == "--points") K = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--threads") threads = std::atoi(v.c_str());
        else if (a == "--capacity") prm.capacity = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--iters") prm.lns_iters = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--out") outdir = v;
        else if (a == "--data") dir = v;
        else if (a == "--close") close_list = v;
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    omp_set_num_threads(threads);
    try {
        double t0 = clock_s();
        Graph g = load_graph(dir + "/graph_" + flood + ".bin");
        Points P = load_points(dir + "/points_" + flood + ".bin", K);
        Targets T(g, P);
        std::vector<uint32_t> drow, dback;
        depot_rows_both(g, P, T, drow, dback);
        std::vector<uint8_t> closed = parse_depots(close_list, P.D);
        std::vector<int> region = assign_regions(P, drow, dback, &closed);
        std::vector<uint32_t> no_depot;
        for (uint32_t j = 0; j < P.N; ++j) if (region[j] < 0) no_depot.push_back(j);
        std::printf("flood %s: %u points, %u depots, %d threads, capacity %u, LNS %u iterations%s%s\n",
                    flood.c_str(), P.N, P.D, threads, prm.capacity, prm.lns_iters,
                    close_list.empty() ? "" : ", closed depots ", close_list.c_str());

        std::vector<RegionResult> results;                // open depots only
        double t_rows = 0, t_solve = 0;
        uint64_t table_sum = 0;
        for (uint32_t d = 0; d < P.D; ++d) {
            if (closed[d]) continue;
            std::vector<uint32_t> dr(drow.begin() + size_t(d) * P.N, drow.begin() + size_t(d + 1) * P.N);
            results.push_back(process_region(g, P, T, d, dr, region_points(P, region, d), prm));
            const RegionResult& r = results.back();
            t_rows += r.rows_s; t_solve += r.solve_s; table_sum += r.rows_checksum;
            uint32_t ft = 0; for (uint32_t x : r.plan.full_trips) ft += x;
            std::printf("  region %2u: %5zu points, %8llu packs, %5u full trips + %4zu routes, "
                        "rows %.1f s, routing %.1f s (savings %.0f -> LNS %.0f route-h)\n",
                        d, r.plan.pts.size(), (unsigned long long)r.plan.packs, ft, r.plan.routes.size(),
                        r.rows_s, r.solve_s, r.plan.cost_after_savings / 36000.0, r.plan.route_cost / 36000.0);
            std::fflush(stdout);
        }
        PlanTotals tot = write_plan(outdir + "/plan_" + flood + ".csv", outdir + "/cutoff_" + flood + ".csv",
                                    P, results, no_depot);
        std::printf("TOTAL: %u points served (%.2f M people), %llu packs, %u full trips + %u routes, %.0f truck-hours\n",
                    tot.served, tot.served_pop / 1e6, (unsigned long long)tot.packs, tot.full_trips, tot.routes,
                    (tot.route_cost + tot.full_cost) / 36000.0);
        std::printf("cut off: %u points, %llu people\n", tot.cut, (unsigned long long)tot.cut_pop);
        std::printf("time: rows %.1f s, routing %.1f s, total %.1f s\n", t_rows, t_solve, clock_s() - t0);
        std::printf("table checksum (region rows) %016llx\n", (unsigned long long)table_sum);
        std::printf("plan fingerprint %016llx\n", (unsigned long long)tot.fingerprint);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
