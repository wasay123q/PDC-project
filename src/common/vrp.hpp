// Relief-truck routing for one service region (one depot and its delivery points).
//
// Model: demand q_i = ceil(pop_i / HOUSEHOLD) family packs; trucks carry Q packs.
//   1. Full-truck trips: point i gets floor(q_i / Q) out-and-back trips.
//   2. Remaining demand (q_i mod Q > 0) is routed as a capacitated VRP:
//      Clarke-Wright savings (nearest K neighbours) followed by large neighbourhood search
//      (remove a cluster of related points, reinsert each at its cheapest feasible position).
// Everything is integer and the random generator is seeded by the region id, so the result
// is identical on every machine (needed to verify the distributed plan exactly).
#pragma once
#include <algorithm>
#include <cstdint>
#include <numeric>
#include <random>
#include <vector>
#include "data.hpp"

struct RouteParams {
    uint32_t capacity = 500;          // family packs per truck
    uint32_t household = 7;           // people per family pack
    uint32_t neighbours = 40;         // savings considered per point
    uint32_t lns_iters = 3000;        // improvement iterations per region
    uint32_t destroy = 25;            // points removed per iteration (at most)
};

struct RegionPlan {
    uint32_t depot = 0;                              // point index of the depot
    std::vector<uint32_t> pts;                       // point indices served (local index k+1 in routes)
    std::vector<std::vector<uint32_t>> routes;       // local indices 1..n
    std::vector<uint32_t> full_trips;                // per local point, number of full-truck trips
    uint64_t route_cost = 0;                         // deciseconds, multi-stop routes
    uint64_t full_cost = 0;                          // deciseconds, full-truck out-and-back trips
    uint64_t cost_after_savings = 0;
    uint64_t packs = 0;
};

// Local distance matrix for the region: index 0 = depot, k = pts[k-1].
class LocalMatrix {
public:
    uint32_t n = 0;                                  // including depot
    std::vector<uint32_t> d;
    uint32_t operator()(uint32_t a, uint32_t b) const { return d[size_t(a) * n + b]; }
};

inline uint64_t route_cost(const LocalMatrix& M, const std::vector<uint32_t>& r) {
    if (r.empty()) return 0;
    uint64_t c = M(0, r.front()) + M(r.back(), 0);
    for (size_t k = 1; k < r.size(); ++k) c += M(r[k - 1], r[k]);
    return c;
}

inline RegionPlan solve_region(uint32_t region_id, uint32_t depot, const std::vector<uint32_t>& pts,
                               const LocalMatrix& M, const Points& P, const RouteParams& prm) {
    RegionPlan plan; plan.depot = depot; plan.pts = pts;
    const uint32_t n = uint32_t(pts.size());
    std::vector<uint32_t> q(n + 1, 0);
    plan.full_trips.assign(n + 1, 0);
    for (uint32_t k = 1; k <= n; ++k) {
        uint32_t packs = (P.pop[pts[k - 1]] + prm.household - 1) / prm.household;
        plan.packs += packs;
        plan.full_trips[k] = packs / prm.capacity;
        plan.full_cost += uint64_t(plan.full_trips[k]) * (uint64_t(M(0, k)) + M(k, 0));
        q[k] = packs % prm.capacity;
    }
    std::vector<uint32_t> cust;
    for (uint32_t k = 1; k <= n; ++k) if (q[k] > 0) cust.push_back(k);

    // --- Clarke-Wright savings on the K nearest neighbours of each point ---
    std::vector<int> route_of(n + 1, -1);
    std::vector<std::vector<uint32_t>> R;
    std::vector<uint32_t> load;
    for (uint32_t k : cust) { route_of[k] = int(R.size()); R.push_back({k}); load.push_back(q[k]); }
    struct Saving { int64_t s; uint32_t i, j; };
    std::vector<Saving> sv;
    std::vector<uint32_t> cand(cust.size());
    for (uint32_t i : cust) {
        cand = cust;
        uint32_t K = std::min<uint32_t>(prm.neighbours, uint32_t(cand.size()));
        std::partial_sort(cand.begin(), cand.begin() + K, cand.end(), [&](uint32_t a, uint32_t b) {
            return M(i, a) != M(i, b) ? M(i, a) < M(i, b) : a < b; });
        for (uint32_t t = 0; t < K; ++t) {
            uint32_t j = cand[t];
            if (j == i) continue;
            int64_t s = int64_t(M(i, 0)) + M(0, j) - int64_t(M(i, j));
            if (s > 0) sv.push_back({s, i, j});
        }
    }
    std::sort(sv.begin(), sv.end(), [](const Saving& a, const Saving& b) {
        return a.s != b.s ? a.s > b.s : (a.i != b.i ? a.i < b.i : a.j < b.j); });
    for (const Saving& s : sv) {                     // join route ending at i with route starting at j
        int ri = route_of[s.i], rj = route_of[s.j];
        if (ri == rj || R[ri].back() != s.i || R[rj].front() != s.j) continue;
        if (load[ri] + load[rj] > prm.capacity) continue;
        for (uint32_t k : R[rj]) { R[ri].push_back(k); route_of[k] = ri; }
        load[ri] += load[rj]; R[rj].clear(); load[rj] = 0;
    }
    std::vector<std::vector<uint32_t>> routes;
    for (auto& r : R) if (!r.empty()) routes.push_back(r);
    auto total = [&](const std::vector<std::vector<uint32_t>>& rs) {
        uint64_t c = 0; for (auto& r : rs) c += route_cost(M, r); return c; };
    uint64_t best = total(routes);
    plan.cost_after_savings = best;

    // --- Large neighbourhood search (deterministic) ---
    std::mt19937 rng(0x5EED0000u + region_id);
    std::vector<uint32_t> ld;
    for (uint32_t it = 0; it < prm.lns_iters && cust.size() > 2; ++it) {
        auto cur = routes;
        // destroy: a random seed point and its nearest neighbours
        uint32_t seed = cust[rng() % cust.size()];
        std::vector<uint32_t> rem(cust);
        uint32_t D = std::min<uint32_t>(1 + rng() % prm.destroy, uint32_t(cust.size()) - 1);
        std::partial_sort(rem.begin(), rem.begin() + D, rem.end(), [&](uint32_t a, uint32_t b) {
            uint32_t da = std::min(M(seed, a), M(a, seed)), db = std::min(M(seed, b), M(b, seed));
            return da != db ? da < db : a < b; });
        rem.resize(D);
        std::vector<uint8_t> gone(n + 1, 0);
        for (uint32_t k : rem) gone[k] = 1;
        for (auto& r : cur) r.erase(std::remove_if(r.begin(), r.end(), [&](uint32_t k) { return gone[k]; }), r.end());
        cur.erase(std::remove_if(cur.begin(), cur.end(), [](const std::vector<uint32_t>& r) { return r.empty(); }), cur.end());
        ld.assign(cur.size(), 0);
        for (size_t r = 0; r < cur.size(); ++r) for (uint32_t k : cur[r]) ld[r] += q[k];
        // repair: insert in random order at the cheapest feasible position (or a new route)
        std::shuffle(rem.begin(), rem.end(), rng);
        for (uint32_t k : rem) {
            int64_t bestd = int64_t(M(0, k)) + M(k, 0);  // new route
            int br = -1; size_t bp = 0;
            for (size_t r = 0; r < cur.size(); ++r) {
                if (ld[r] + q[k] > prm.capacity) continue;
                const auto& rt = cur[r];
                for (size_t p = 0; p <= rt.size(); ++p) {
                    uint32_t a = p == 0 ? 0 : rt[p - 1], b = p == rt.size() ? 0 : rt[p];
                    int64_t delta = int64_t(M(a, k)) + M(k, b) - int64_t(M(a, b));
                    if (delta < bestd) { bestd = delta; br = int(r); bp = p; }
                }
            }
            if (br < 0) { cur.push_back({k}); ld.push_back(q[k]); }
            else { cur[br].insert(cur[br].begin() + bp, k); ld[br] += q[k]; }
        }
        uint64_t c = total(cur);
        if (c < best) { best = c; routes.swap(cur); }
    }
    plan.routes = routes;
    plan.route_cost = best;
    return plan;
}

// Order-independent fingerprint of a plan (to compare sequential and distributed results).
inline uint64_t plan_hash(const RegionPlan& p) {
    uint64_t h = 1469598103934665603ULL ^ p.depot;
    for (auto& r : p.routes) {
        h ^= 0xABCDEFULL; h *= 1099511628211ULL;
        for (uint32_t k : r) { h ^= p.pts[k - 1]; h *= 1099511628211ULL; }
    }
    for (size_t k = 1; k < p.full_trips.size(); ++k) { h ^= p.full_trips[k]; h *= 1099511628211ULL; }
    return h;
}
