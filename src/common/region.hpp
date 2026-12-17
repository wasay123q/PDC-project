// One service region = one depot and the points it reaches fastest.
// process_region(): travel-time rows for the region's points (OpenMP), then truck routing.
// Shared by the sequential baseline (route_seq) and the distributed worker, so both run
// exactly the same computation and must produce the same plan.
#pragma once
#include <omp.h>
#include <chrono>
#include <cstdint>
#include <vector>
#include "data.hpp"
#include "dijkstra.hpp"
#include "vrp.hpp"
#include "wire.hpp"

inline double clock_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Rows from the given source points, computed by OpenMP threads: out[r * N + j] = time src r -> point j.
inline void rows_from(const Graph& g, const Points& P, const Targets& T, const std::vector<uint32_t>& src,
                      std::vector<uint32_t>& out) {
    out.assign(src.size() * size_t(P.N), INF);
#pragma omp parallel
    {
        Dijkstra dj(g);
#pragma omp for schedule(dynamic, 1)
        for (long long r = 0; r < (long long)src.size(); ++r) {
            dj.run(P.node[src[r]], T);
            dj.row(P, out.data() + size_t(r) * P.N);
        }
    }
}

// The road graph with every edge reversed: a search from a depot on it gives point -> depot times.
inline Graph reverse_graph(const Graph& g) {
    Graph r; r.n = g.n; r.m = g.m;
    r.off.assign(g.n + 1, 0); r.to.resize(g.m); r.w.resize(g.m);
    for (uint32_t e = 0; e < g.m; ++e) ++r.off[g.to[e] + 1];
    for (uint32_t v = 0; v < g.n; ++v) r.off[v + 1] += r.off[v];
    std::vector<uint32_t> pos(r.off.begin(), r.off.end() - 1);
    for (uint32_t u = 0; u < g.n; ++u)
        for (uint32_t e = g.off[u]; e < g.off[u + 1]; ++e) { uint32_t k = pos[g.to[e]]++; r.to[k] = u; r.w[k] = g.w[e]; }
    return r;
}

// Depot rows in both directions: out[d*N+j] = depot d -> point j, back[d*N+j] = point j -> depot d.
inline void depot_rows_both(const Graph& g, const Points& P, const Targets& T,
                            std::vector<uint32_t>& out, std::vector<uint32_t>& back) {
    std::vector<uint32_t> depots(P.D);
    for (uint32_t d = 0; d < P.D; ++d) depots[d] = d;
    rows_from(g, P, T, depots, out);
    Graph rg = reverse_graph(g);
    rows_from(rg, P, T, depots, back);
}

// Service region of every point: the depot with the shortest ROUND TRIP (depot -> point -> depot),
// among depots that can both reach the point and be reached from it. -1 = no such depot (cut off).
// (A depot whose incoming roads are flooded can send trucks out but never get them back.)
inline std::vector<int> assign_regions(const Points& P, const std::vector<uint32_t>& out,
                                       const std::vector<uint32_t>& back) {
    std::vector<int> region(P.N, -1);
    for (uint32_t j = 0; j < P.N; ++j) {
        uint64_t best = UINT64_MAX;
        for (uint32_t d = 0; d < P.D; ++d) {
            uint32_t a = out[size_t(d) * P.N + j], b = back[size_t(d) * P.N + j];
            if (a == INF || b == INF) continue;
            if (uint64_t(a) + b < best) { best = uint64_t(a) + b; region[j] = int(d); }
        }
    }
    return region;
}

// Candidate points of region d (depots themselves are not delivery stops).
inline std::vector<uint32_t> region_points(const Points& P, const std::vector<int>& region, uint32_t d) {
    std::vector<uint32_t> c;
    for (uint32_t j = P.D; j < P.N; ++j) if (region[j] == int(d)) c.push_back(j);
    return c;
}

struct RegionResult {
    uint32_t region = 0;
    RegionPlan plan;                                   // plan.pts = served points
    std::vector<uint32_t> cut;                         // reachable from the depot but cannot return to it
    std::vector<std::vector<uint32_t>> arrival;        // per route, per stop: time since leaving the depot (ds)
    uint64_t rows_checksum = 0;                        // sum of row hashes of this region's table rows
    double rows_s = 0, solve_s = 0;
};

// keep_rows (optional) receives the region's full table rows (|cand| x N): the worker keeps them in memory.
inline RegionResult process_region(const Graph& g, const Points& P, const Targets& T, uint32_t d,
                                   const std::vector<uint32_t>& depot_row, const std::vector<uint32_t>& cand,
                                   const RouteParams& prm, std::vector<uint32_t>* keep_rows = nullptr) {
    RegionResult res; res.region = d;
    double t0 = clock_s();
    std::vector<uint32_t> rows;
    rows_from(g, P, T, cand, rows);
    for (size_t k = 0; k < cand.size(); ++k) res.rows_checksum += row_hash(cand[k], rows.data() + k * P.N, P.N);
    res.rows_s = clock_s() - t0;

    std::vector<uint32_t> pts, src;
    for (size_t k = 0; k < cand.size(); ++k) {
        if (rows[k * P.N + d] == INF) res.cut.push_back(cand[k]);
        else { pts.push_back(cand[k]); src.push_back(uint32_t(k)); }
    }
    LocalMatrix M; M.n = uint32_t(pts.size()) + 1; M.d.assign(size_t(M.n) * M.n, 0);
    for (uint32_t a = 0; a < M.n; ++a) {
        const uint32_t* row = a == 0 ? depot_row.data() : rows.data() + size_t(src[a - 1]) * P.N;
        for (uint32_t b = 0; b < M.n; ++b) M.d[size_t(a) * M.n + b] = row[b == 0 ? d : pts[b - 1]];
    }
    double t1 = clock_s();
    res.plan = solve_region(d, d, pts, M, P, prm);
    for (auto& r : res.plan.routes) {
        std::vector<uint32_t> arr; uint32_t t = 0, prev = 0;
        for (uint32_t k : r) { t += M(prev, k); prev = k; arr.push_back(t); }
        res.arrival.push_back(arr);
    }
    res.solve_s = clock_s() - t1;
    if (keep_rows) keep_rows->swap(rows);
    return res;
}

inline std::vector<uint8_t> encode_result(const RegionResult& r) {
    Writer w;
    w.put(r.region); w.put(r.plan.depot); w.put(r.rows_s); w.put(r.solve_s); w.put(r.rows_checksum);
    w.put(r.plan.route_cost); w.put(r.plan.full_cost); w.put(r.plan.cost_after_savings); w.put(r.plan.packs);
    w.put_vec(r.plan.pts); w.put_vec(r.plan.full_trips); w.put_vec(r.cut);
    w.put(uint32_t(r.plan.routes.size()));
    for (size_t i = 0; i < r.plan.routes.size(); ++i) { w.put_vec(r.plan.routes[i]); w.put_vec(r.arrival[i]); }
    return w.buf;
}

inline RegionResult decode_result(const std::vector<uint8_t>& b) {
    Reader rd(b.data(), b.size());
    RegionResult r;
    r.region = rd.get<uint32_t>(); r.plan.depot = rd.get<uint32_t>();
    r.rows_s = rd.get<double>(); r.solve_s = rd.get<double>(); r.rows_checksum = rd.get<uint64_t>();
    r.plan.route_cost = rd.get<uint64_t>(); r.plan.full_cost = rd.get<uint64_t>();
    r.plan.cost_after_savings = rd.get<uint64_t>(); r.plan.packs = rd.get<uint64_t>();
    r.plan.pts = rd.get_vec(); r.plan.full_trips = rd.get_vec(); r.cut = rd.get_vec();
    uint32_t nr = rd.get<uint32_t>();
    for (uint32_t i = 0; i < nr; ++i) { r.plan.routes.push_back(rd.get_vec()); r.arrival.push_back(rd.get_vec()); }
    return r;
}
