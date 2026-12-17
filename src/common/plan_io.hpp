// Writing the relief plan (identical format for the sequential and the distributed program).
#pragma once
#include <cstdio>
#include <string>
#include <vector>
#include "data.hpp"
#include "region.hpp"

struct PlanTotals {
    uint64_t packs = 0, route_cost = 0, full_cost = 0, fingerprint = 0, cut_pop = 0, served_pop = 0;
    uint32_t full_trips = 0, routes = 0, cut = 0, served = 0;
};

// results must be indexed by region id; no_depot = points that no depot reaches.
inline PlanTotals write_plan(const std::string& plan_path, const std::string& cut_path, const Points& P,
                             const std::vector<RegionResult>& results, const std::vector<uint32_t>& no_depot) {
    PlanTotals tot;
    FILE* pf = open_or_die(plan_path, "w");
    std::fprintf(pf, "region,route,stop,point,arrival_ds\n");
    FILE* cf = open_or_die(cut_path, "w");
    std::fprintf(cf, "point,reason,depot\n");
    for (uint32_t j : no_depot) { std::fprintf(cf, "%u,no depot with a round trip,-1\n", j); ++tot.cut; tot.cut_pop += P.pop[j]; }
    for (const RegionResult& r : results) {
        for (uint32_t j : r.cut) { std::fprintf(cf, "%u,cannot return to depot,%u\n", j, r.region); ++tot.cut; tot.cut_pop += P.pop[j]; }
        for (size_t i = 0; i < r.plan.routes.size(); ++i)
            for (size_t s = 0; s < r.plan.routes[i].size(); ++s)
                std::fprintf(pf, "%u,%zu,%zu,%u,%u\n", r.region, i, s, r.plan.pts[r.plan.routes[i][s] - 1], r.arrival[i][s]);
        for (uint32_t x : r.plan.full_trips) tot.full_trips += x;
        for (uint32_t j : r.plan.pts) tot.served_pop += P.pop[j];
        tot.served += uint32_t(r.plan.pts.size());
        tot.routes += uint32_t(r.plan.routes.size());
        tot.packs += r.plan.packs; tot.route_cost += r.plan.route_cost; tot.full_cost += r.plan.full_cost;
        tot.fingerprint += plan_hash(r.plan);
    }
    std::fclose(pf); std::fclose(cf);
    return tot;
}
