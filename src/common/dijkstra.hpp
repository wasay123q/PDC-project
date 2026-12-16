// Single-source shortest paths on the road graph, and one table row per search.
#pragma once
#include <cstdint>
#include <functional>
#include <queue>
#include <utility>
#include <vector>
#include "data.hpp"

// Marks which road junctions have delivery points, so a search can stop once all are reached.
struct Targets {
    std::vector<uint8_t> is_target;    // per junction
    uint32_t count = 0;                // distinct junctions with at least one point
    Targets(const Graph& g, const Points& p) : is_target(g.n, 0) {
        for (uint32_t j = 0; j < p.N; ++j)
            if (!is_target[p.node[j]]) { is_target[p.node[j]] = 1; ++count; }
    }
};

// Reusable Dijkstra state: one per thread. Only the touched part of `dist` is reset between runs.
class Dijkstra {
public:
    explicit Dijkstra(const Graph& g) : g_(g), dist_(g.n, INF) {}

    // Shortest travel times from `src`; stops once every target junction is settled.
    // Returns the number of junctions settled (a measure of the work done).
    // `work`, if given, is incremented once per edge examined (used by the false-sharing experiment;
    // volatile so every increment really goes to memory).
    uint32_t run(uint32_t src, const Targets& t, volatile uint64_t* work = nullptr) {
        for (uint32_t v : touched_) dist_[v] = INF;
        touched_.clear();
        using Item = std::pair<uint32_t, uint32_t>;                     // (distance, node)
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
        dist_[src] = 0; touched_.push_back(src); pq.push({0, src});
        uint32_t left = t.count, settled = 0;
        while (!pq.empty()) {
            auto [d, u] = pq.top(); pq.pop();
            if (d != dist_[u]) continue;                                  // stale queue entry
            ++settled;
            if (t.is_target[u] && --left == 0) break;
            for (uint32_t e = g_.off[u]; e < g_.off[u + 1]; ++e) {
                if (work) *work = *work + 1;
                if (g_.w[e] == INF) continue;                             // flooded road
                uint32_t nd = d + g_.w[e], v = g_.to[e];
                if (nd < dist_[v]) {
                    if (dist_[v] == INF) touched_.push_back(v);
                    dist_[v] = nd; pq.push({nd, v});
                }
            }
        }
        return settled;
    }

    uint32_t dist(uint32_t node) const { return dist_[node]; }

    // Fills one table row: travel time from the last source to every point (INF = unreachable).
    void row(const Points& p, uint32_t* out) const {
        for (uint32_t j = 0; j < p.N; ++j) out[j] = dist_[p.node[j]];
    }

private:
    const Graph& g_;
    std::vector<uint32_t> dist_;
    std::vector<uint32_t> touched_;
};

// Order-independent checksum of a table: sum over rows of hash(row index, row contents).
// Any machine can add up its own rows; the sums of all machines equal the sequential sum.
inline uint64_t mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

inline uint64_t row_hash(uint32_t row_index, const uint32_t* row, uint32_t n) {
    uint64_t h = 1469598103934665603ULL;                                 // FNV-1a over the values
    for (uint32_t j = 0; j < n; ++j) { h ^= row[j]; h *= 1099511628211ULL; }
    return mix64(h ^ mix64(row_index));
}
