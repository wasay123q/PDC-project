// Sequential baseline for Stages 1+2: relief routing for every depot's service region.
//
// Usage: route_seq [--flood DATE] [--points K] [--threads T] [--capacity Q] [--iters N] [--out DIR]
//   Region of a point = the depot that reaches it fastest on the flooded roads.
//   Points no depot can reach (or that cannot return to their depot) are reported as cut off.
// Writes DIR/plan_<DATE>.csv (one line per stop) and DIR/cutoff_<DATE>.csv.
#include <omp.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../common/data.hpp"
#include "../common/dijkstra.hpp"
#include "../common/vrp.hpp"

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Rows from the given sources, computed with OpenMP: out[r * P.N + j] = time from src r to point j.
static void rows_from(const Graph& g, const Points& P, const Targets& T, const std::vector<uint32_t>& src_pts,
                      std::vector<uint32_t>& out) {
    out.assign(src_pts.size() * size_t(P.N), INF);
#pragma omp parallel
    {
        Dijkstra dj(g);
#pragma omp for schedule(dynamic, 1)
        for (long long r = 0; r < (long long)src_pts.size(); ++r) {
            dj.run(P.node[src_pts[r]], T);
            dj.row(P, out.data() + size_t(r) * P.N);
        }
    }
}

int main(int argc, char** argv) {
    std::string dir = "data_flood/prepared", flood = "2022-08-27", outdir = "results";
    uint32_t K = 0;
    int threads = 1;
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
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    omp_set_num_threads(threads);
    try {
        double t0 = now_s();
        Graph g = load_graph(dir + "/graph_" + flood + ".bin");
        Points P = load_points(dir + "/points_" + flood + ".bin", K);
        Targets T(g, P);
        const uint32_t D = P.D;

        // Depot rows -> service region of every point
        std::vector<uint32_t> depots(D), drow;
        for (uint32_t d = 0; d < D; ++d) depots[d] = d;
        rows_from(g, P, T, depots, drow);
        std::vector<int> region(P.N, -1);
        for (uint32_t j = 0; j < P.N; ++j) {
            uint32_t best = INF;
            for (uint32_t d = 0; d < D; ++d)
                if (drow[size_t(d) * P.N + j] < best) { best = drow[size_t(d) * P.N + j]; region[j] = int(d); }
        }
        std::printf("flood %s: %u points, %u depots, %d threads\n", flood.c_str(), P.N, D, threads);

        FILE* plan_csv = open_or_die(outdir + "/plan_" + flood + ".csv", "w");
        std::fprintf(plan_csv, "region,route,stop,point,arrival_ds\n");
        FILE* cut_csv = open_or_die(outdir + "/cutoff_" + flood + ".csv", "w");
        std::fprintf(cut_csv, "point,reason\n");
        uint64_t total_route = 0, total_full = 0, total_packs = 0, plan_sum = 0, cut_pop = 0;
        uint32_t total_routes = 0, total_full_trips = 0, cut = 0;
        double t_rows = 0, t_solve = 0;
        for (uint32_t j = 0; j < P.N; ++j)
            if (region[j] < 0) { std::fprintf(cut_csv, "%u,no depot reaches it\n", j); ++cut; cut_pop += P.pop[j]; }

        for (uint32_t d = 0; d < D; ++d) {
            std::vector<uint32_t> cand;
            for (uint32_t j = D; j < P.N; ++j) if (region[j] == int(d)) cand.push_back(j);
            double ta = now_s();
            std::vector<uint32_t> rows;
            rows_from(g, P, T, cand, rows);
            t_rows += now_s() - ta;
            std::vector<uint32_t> pts, src;                 // keep points that can also return to the depot
            for (size_t k = 0; k < cand.size(); ++k) {
                if (rows[k * P.N + d] == INF) { std::fprintf(cut_csv, "%u,cannot return to depot %u\n", cand[k], d); ++cut; cut_pop += P.pop[cand[k]]; }
                else { pts.push_back(cand[k]); src.push_back(uint32_t(k)); }
            }
            LocalMatrix M; M.n = uint32_t(pts.size()) + 1; M.d.assign(size_t(M.n) * M.n, 0);
            for (uint32_t a = 0; a < M.n; ++a) {
                const uint32_t* row = a == 0 ? drow.data() + size_t(d) * P.N : rows.data() + size_t(src[a - 1]) * P.N;
                for (uint32_t b = 0; b < M.n; ++b) M.d[size_t(a) * M.n + b] = row[b == 0 ? d : pts[b - 1]];
            }
            double tb = now_s();
            RegionPlan pl = solve_region(d, d, pts, M, P, prm);
            t_solve += now_s() - tb;
            for (size_t r = 0; r < pl.routes.size(); ++r) {
                uint64_t t = 0; uint32_t prev = 0;
                for (size_t s = 0; s < pl.routes[r].size(); ++s) {
                    uint32_t k = pl.routes[r][s]; t += M(prev, k); prev = k;
                    std::fprintf(plan_csv, "%u,%zu,%zu,%u,%llu\n", d, r, s, pts[k - 1], (unsigned long long)t);
                }
            }
            uint32_t ft = 0; for (uint32_t x : pl.full_trips) ft += x;
            total_route += pl.route_cost; total_full += pl.full_cost; total_packs += pl.packs;
            total_routes += uint32_t(pl.routes.size()); total_full_trips += ft; plan_sum += plan_hash(pl);
            std::printf("  depot %2u: %5zu points, %8llu packs, %5u full-truck trips + %4zu routes, "
                        "%8.0f truck-h (savings %.0f -> LNS %.0f route-h)\n",
                        d, pts.size(), (unsigned long long)pl.packs, ft, pl.routes.size(),
                        (pl.route_cost + pl.full_cost) / 36000.0, pl.cost_after_savings / 36000.0, pl.route_cost / 36000.0);
            std::fflush(stdout);
        }
        std::fclose(plan_csv); std::fclose(cut_csv);
        std::printf("TOTAL: %llu packs, %u full-truck trips + %u multi-stop routes, %.0f truck-hours\n",
                    (unsigned long long)total_packs, total_full_trips, total_routes, (total_route + total_full) / 36000.0);
        std::printf("cut off: %u points, %llu people\n", cut, (unsigned long long)cut_pop);
        std::printf("time: rows %.1f s, routing %.1f s, total %.1f s\n", t_rows, t_solve, now_s() - t0);
        std::printf("plan fingerprint %016llx\n", (unsigned long long)plan_sum);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
