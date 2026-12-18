// Master (coordinator) for the distributed system.
//
//   --mode table : Stage 1 only. The travel-time table is split into row blocks; workers compute
//                  and keep them. Result: order-independent table checksum.
//   --mode route : Stages 1+2. The master assigns every point to its depot (service region),
//                  hands out whole regions (largest first); each worker computes the region's table
//                  rows, keeps them, plans the region's truck routes and sends back only the routes.
//                  Result: plan files + plan fingerprint (must equal route_seq's).
//   --serve 1    : (route mode) keep running after the plan. Commands typed in this console or sent by
//                  the dashboard change the scenario, and the plan is re-computed from the rows the
//                  workers still hold in memory (no shortest-path search is repeated):
//                     close D[,D..]   depot(s) out of service: their points move to other depots
//                     open D[,D..]    depot(s) back in service
//                     capacity Q      family packs per truck
//                     iters N         route-improvement iterations per region
//                     reset           back to the original scenario
//                     quit            stop workers and exit
//
// Usage: master [--mode table|route] [--port P] [--flood DATE] [--points K] [--block B]
//               [--workers W] [--timeout S] [--expect HEX] [--capacity Q] [--iters N] [--tag TEXT]
//               [--serve 1]
//   --workers W   wait until W workers have joined before starting (default 2)
//   --timeout S   seconds without any message before a worker is declared dead (default 10; a worker
//                 that really crashes is detected at once, because its connection closes)
//   --expect HEX  result of the sequential baseline; printed as MATCH / MISMATCH
//   --tag TEXT    label stored with the run in results/timings/runs.csv (e.g. "home-2node")
//   --regions L   route mode: compute only these regions (e.g. 9,2,11) - one machine's share, to
//                 simulate a cluster on one PC; the fingerprints of the shares add up to the full one
// Every run writes results/runs/<time>_<mode>.log and appends one line to results/timings/runs.csv.
// Live state for the dashboard: results/live/status.json, plan.csv, cutoff.csv, assign.csv;
// the dashboard sends commands by appending lines to results/live/commands.txt.
#include <omp.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "../common/data.hpp"
#include "../common/dijkstra.hpp"
#include "../common/net.hpp"
#include "../common/plan_io.hpp"
#include "../common/region.hpp"

static FILE* g_log = nullptr;
static std::deque<std::string> g_events;                // last log lines, shown on the dashboard
static bool g_dirty = true;                              // status.json needs rewriting
static void logf(const char* fmt, ...) {               // print to the console and to the run's log file
    char buf[1024];
    va_list a; va_start(a, fmt); std::vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
    std::fputs(buf, stdout);
    if (g_log) { std::fputs(buf, g_log); std::fflush(g_log); }
    std::fflush(stdout);
    std::string s(buf);
    size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find('\n', i); if (j == std::string::npos) j = s.size();
        if (j > i) g_events.push_back(s.substr(i, j - i));
        i = j + 1;
    }
    while (g_events.size() > 80) g_events.pop_front();
    g_dirty = true;
}

static std::string jstr(const std::string& s) {         // JSON string literal
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o + "\"";
}

static std::string hex16(uint64_t v) { char b[17]; std::snprintf(b, sizeof(b), "%016llx", (unsigned long long)v); return b; }

enum class State { PENDING, ASSIGNED, DONE };

struct Task {                     // a row block (table mode) or a service region (route mode)
    uint32_t begin = 0, end = 0;  // table mode: rows [begin, end)
    uint32_t region = 0;          // route mode
    std::vector<uint32_t> cand;   // route mode: the region's points
    State state = State::PENDING;
    int owner = -1;
    bool rebuild = false;         // route mode: plan known, only the lost rows must be computed again
    uint64_t checksum = 0, unreachable = 0;
    double seconds = 0, t_assign = -1, t_done = -1;
    uint32_t size() const { return cand.empty() ? end - begin : uint32_t(cand.size()); }
};

struct Worker {
    SOCKET sock = INVALID_SOCKET;
    std::string name;
    uint32_t threads = 0, mem_mb = 0;
    bool alive = true, ready = false;
    double last_seen = 0, compute_s = 0;
    std::set<uint32_t> in_flight, done;
    // re-plan messages: one at a time per worker, so a large transfer never meets another one
    std::deque<std::pair<uint8_t, std::vector<uint8_t>>> outq;
    bool round_busy = false;
    bool silence_warned = false;
};

// One re-plan: the scenario, the regions that must be solved again and the rows they still need.
struct Block { uint32_t X = 0; bool local = false, have = false; std::vector<uint32_t> moved, rows; };
struct Job { uint32_t Y = 0; std::vector<uint32_t> cols; std::vector<Block> blocks; uint32_t waiting = 0; bool done = false; };
struct Round {
    uint32_t id = 0;
    bool active = false;
    double t0 = 0;
    std::vector<uint8_t> closed;
    RouteParams prm;
    std::vector<std::vector<uint32_t>> cand;   // per region: its points in this scenario (empty = closed)
    std::vector<uint32_t> no_depot;
    std::map<uint32_t, Job> jobs;
    uint32_t solved = 0, reused = 0, local_blocks = 0, remote_blocks = 0, jobs_left = 0;
    double mb_moved = 0, solve_s = 0;
};

static bool same_prm(const RouteParams& a, const RouteParams& b) {
    return a.capacity == b.capacity && a.household == b.household && a.neighbours == b.neighbours &&
           a.lns_iters == b.lns_iters && a.destroy == b.destroy;
}

int main(int argc, char** argv) {
    std::string mode = "table", flood = "2022-08-27", expect, tag, dir = "data_flood/prepared", regions_list;
    uint16_t port = 5555;
    uint32_t K = 5000, B = 250, want_workers = 2;
    double timeout = 10.0;
    bool serve = false;
    RouteParams prm;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string a = argv[i], v = argv[i + 1];
        if (a == "--mode") mode = v;
        else if (a == "--port") port = uint16_t(std::atoi(v.c_str()));
        else if (a == "--flood") flood = v;
        else if (a == "--points") K = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--block") B = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--workers") want_workers = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--timeout") timeout = std::atof(v.c_str());
        else if (a == "--expect") expect = v;
        else if (a == "--capacity") prm.capacity = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--iters") prm.lns_iters = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--tag") tag = v;
        else if (a == "--serve") serve = v != "0";
        else if (a == "--regions") regions_list = v;
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    if (mode != "table" && mode != "route") { std::fprintf(stderr, "--mode must be table or route\n"); return 1; }
    const bool route = mode == "route";
    if (!route) serve = false;
    if (!regions_list.empty() && serve) { std::fprintf(stderr, "--regions cannot be combined with --serve\n"); return 1; }
    const uint32_t PREFETCH = route ? 1 : 2;   // regions are large: hand out one at a time to avoid stragglers

    char stamp[32]; std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H%M%S", std::localtime(&now));
    std::filesystem::create_directories("results/runs");
    std::filesystem::create_directories("results/timings");
    std::filesystem::create_directories("results/live");
    std::string log_path = std::string("results/runs/") + stamp + "_" + mode + ".log";
    g_log = std::fopen(log_path.c_str(), "w");
    const std::string LIVE = "results/live/";
    { FILE* f = std::fopen((LIVE + "commands.txt").c_str(), "w"); if (f) std::fclose(f); }
    std::remove((LIVE + "plan.csv").c_str()); std::remove((LIVE + "cutoff.csv").c_str()); std::remove((LIVE + "assign.csv").c_str());

    // Commands: typed in this console (reader thread) or appended to results/live/commands.txt.
    std::mutex cmd_mu;
    std::deque<std::string> cmd_queue;
    if (serve) std::thread([&] {
        std::string line;
        while (std::getline(std::cin, line)) { std::lock_guard<std::mutex> lk(cmd_mu); cmd_queue.push_back(line); }
    }).detach();
    long cmd_offset = 0;

    try {
        net_init();
        // The master shares its laptop with a worker that keeps every core busy: never let it starve.
        SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
        double t_setup0 = clock_s();
        Points P = load_points(dir + "/points_" + flood + ".bin", K);
        K = P.N;
        std::vector<Task> tasks;
        std::vector<uint32_t> no_depot, depot_rows, depot_back;
        std::vector<int> base_region;
        if (!route) {
            for (uint32_t r = 0; r < K; r += B) { Task t; t.begin = r; t.end = std::min(K, r + B); tasks.push_back(t); }
        } else {                                     // depot rows -> service regions (master does this itself)
            Graph g = load_graph(dir + "/graph_" + flood + ".bin");
            Targets T(g, P);
            depot_rows_both(g, P, T, depot_rows, depot_back);
            base_region = assign_regions(P, depot_rows, depot_back);
            for (uint32_t j = 0; j < P.N; ++j) if (base_region[j] < 0) no_depot.push_back(j);
            for (uint32_t d = 0; d < P.D; ++d) { Task t; t.region = d; t.cand = region_points(P, base_region, d); tasks.push_back(t); }
        }
        std::deque<uint32_t> pending;
        std::vector<uint32_t> order(tasks.size());
        for (uint32_t i = 0; i < tasks.size(); ++i) order[i] = i;
        if (route)                                   // largest region first (LPT), so no big region is left for the end
            std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return tasks[a].size() > tasks[b].size(); });
        // --regions: compute only these regions (one machine's share, for simulating a cluster on one PC).
        std::vector<uint8_t> only;
        uint32_t skipped = 0;
        if (route && !regions_list.empty()) {
            only = parse_depots(regions_list, P.D);
            for (uint32_t d = 0; d < P.D; ++d) if (!only[d]) { tasks[d].state = State::DONE; ++skipped; }
        }
        for (uint32_t i : order) if (only.empty() || only[i]) pending.push_back(i);
        double setup_s = clock_s() - t_setup0;
        if (skipped)
            logf("[master] --regions %s: computing %u of %u regions only (the plan fingerprint is partial)\n",
                 regions_list.c_str(), P.D - skipped, P.D);

        if (route)
            logf("[master] mode route, flood %s: %u points, %u depots -> %zu regions (largest %u points), "
                 "%zu points reached by no depot; setup %.2f s; waiting for %u workers on port %u\n",
                 flood.c_str(), K, P.D, tasks.size(), tasks[order[0]].size(), no_depot.size(), setup_s, want_workers, port);
        else
            logf("[master] mode table, flood %s: %u x %u table (%.2f GB), %zu blocks of %u rows; waiting for %u workers on port %u\n",
                 flood.c_str(), K, K, double(K) * K * 4 / 1e9, tasks.size(), B, want_workers, port);

        SOCKET listener = listen_on(port);
        std::vector<Worker> workers;
        std::vector<RegionResult> results(route ? tasks.size() : 0);   // base plan, per region
        std::vector<uint8_t> have_base(tasks.size(), 0);
        bool started = false, stall_warned = false, base_complete = false, quit = false;
        double t_start = 0, wall = 0;
        uint32_t done_count = skipped, reassigned = 0, duplicates = 0;
        std::string result_hex;

        // Current plan (after re-plans): per region its result and the scenario it was solved for.
        std::vector<RegionResult> cur_res(tasks.size());
        std::vector<std::vector<uint32_t>> cur_cand(tasks.size());
        std::vector<RouteParams> cur_prm(tasks.size());
        std::vector<uint8_t> cur_valid(tasks.size(), 0);
        std::vector<std::string> cur_how(tasks.size(), "");       // base / kept / re-planned / closed
        std::vector<uint8_t> want_closed(route ? P.D : 0, 0), cur_closed(route ? P.D : 0, 0);
        RouteParams want_prm = prm, cur_scn_prm = prm;
        const RouteParams base_prm = prm;
        Round round;
        bool round_wanted = false;
        uint32_t plan_version = 0;
        PlanTotals cur_tot, base_tot;
        std::string last_replan_json = "null";

        auto send_task = [&](Worker& wk, uint32_t ti) {
            Task& t = tasks[ti];
            if (!route) { Assign a{ti, t.begin, t.end}; send_struct(wk.sock, MSG_ASSIGN, a); return; }
            Writer w;
            w.put(t.region); w.put(prm.capacity); w.put(prm.household); w.put(prm.neighbours);
            w.put(prm.lns_iters); w.put(prm.destroy); w.put_vec(t.cand); w.put(uint32_t(t.rebuild ? 1 : 0));
            send_msg(wk.sock, MSG_ASSIGN_REGION, w.buf.data(), uint32_t(w.buf.size()));
        };
        // Bytes of table rows a task leaves in the worker's memory (rows x K points x 4 bytes).
        auto task_bytes = [&](uint32_t ti) { return double(tasks[ti].size()) * K * 4; };
        auto held_bytes = [&](const Worker& wk) {
            double b = 0;
            for (uint32_t ti : wk.done) b += task_bytes(ti);
            for (uint32_t ti : wk.in_flight) b += task_bytes(ti);
            return b;
        };
        auto assign_work = [&](int w) {
            Worker& wk = workers[w];
            while (wk.alive && wk.ready && !wk.round_busy && wk.in_flight.size() < PREFETCH && !pending.empty()) {
                // first task (in priority order) that still fits in this worker's memory limit
                auto it = pending.begin();
                double free_b = double(wk.mem_mb) * 1e6 - held_bytes(wk);
                while (it != pending.end() && task_bytes(*it) > free_b) ++it;
                if (it == pending.end()) break;               // nothing fits: leave the rest to other workers
                uint32_t ti = *it; pending.erase(it);
                tasks[ti].state = State::ASSIGNED; tasks[ti].owner = w;
                tasks[ti].t_assign = clock_s() - t_start; tasks[ti].t_done = -1;
                wk.in_flight.insert(ti);
                send_task(wk, ti);
                if (route) logf("[master] region %2u (%5u points) -> %s%s\n", tasks[ti].region, tasks[ti].size(),
                                wk.name.c_str(), tasks[ti].rebuild ? "  (rebuild lost rows)" : "");
            }
            g_dirty = true;
        };
        auto pump_round = [&](int w) {                 // send this worker its next re-plan message if it is idle
            Worker& wk = workers[w];
            if (!wk.alive || wk.round_busy || wk.outq.empty()) return;
            auto msg = std::move(wk.outq.front()); wk.outq.pop_front();
            wk.round_busy = true;
            send_msg(wk.sock, msg.first, msg.second.data(), uint32_t(msg.second.size()));
        };
        auto declare_dead = [&](int w, const char* why) {
            Worker& wk = workers[w];
            if (!wk.alive) return;
            wk.alive = false;
            closesocket(wk.sock);
            uint32_t lost_run = 0, lost_done = 0;
            for (uint32_t ti : wk.in_flight) { tasks[ti].state = State::PENDING; tasks[ti].owner = -1; pending.push_front(ti); ++lost_run; }
            // Table rows lived only in its memory. Table mode: recompute them. Route mode: the plans are
            // already here; with --serve the rows are still needed for re-planning, so rebuild them.
            if (!route || serve)
                for (uint32_t ti : wk.done) {
                    tasks[ti].state = State::PENDING; tasks[ti].owner = -1; pending.push_back(ti); --done_count; ++lost_done;
                    if (route && have_base[ti]) tasks[ti].rebuild = true;
                }
            reassigned += lost_run + lost_done;
            wk.in_flight.clear(); wk.outq.clear(); wk.round_busy = false;
            if (!route || serve) wk.done.clear();
            logf("[master] WORKER %s DEAD (%s): %u tasks back to PENDING (%u in progress, %u finished but rows lost)\n",
                 wk.name.c_str(), why, lost_run + lost_done, lost_run, lost_done);
            if (round.active) {                        // the re-plan needs rows that are gone: restart it later
                round.active = false; round_wanted = true;
                for (auto& o : workers) o.outq.clear();
                logf("[master] re-plan %u interrupted: it restarts once the lost rows are rebuilt\n", round.id);
            }
            for (int o = 0; o < int(workers.size()); ++o) assign_work(o);
        };

        // Writes the current plan for the dashboard (results/live/) and returns its totals.
        auto write_live = [&](const std::vector<RegionResult>& res, const std::vector<uint32_t>& nod) {
            PlanTotals tot = write_plan(LIVE + "plan.csv.tmp", LIVE + "cutoff.csv.tmp", P, res, nod);
            if (FILE* f = std::fopen((LIVE + "assign.csv.tmp").c_str(), "w")) {
                std::fprintf(f, "point,region,full_trips,base_region\n");
                for (const RegionResult& r : res)
                    for (size_t k = 0; k < r.plan.pts.size(); ++k)
                        std::fprintf(f, "%u,%u,%u,%d\n", r.plan.pts[k], r.region, r.plan.full_trips[k + 1], base_region[r.plan.pts[k]]);
                std::fclose(f);
            }
            for (const char* n : {"plan.csv", "cutoff.csv", "assign.csv"})
                MoveFileExA((LIVE + n + ".tmp").c_str(), (LIVE + n).c_str(), MOVEFILE_REPLACE_EXISTING);
            ++plan_version;
            cur_tot = tot;
            return tot;
        };

        auto finish_round = [&] {
            std::vector<RegionResult> res;
            for (uint32_t d = 0; d < P.D; ++d) if (!round.closed[d]) res.push_back(cur_res[d]);
            PlanTotals tot = write_live(res, round.no_depot);
            cur_closed = round.closed; cur_scn_prm = round.prm;
            double secs = clock_s() - round.t0;
            std::string cl;
            for (uint32_t d = 0; d < P.D; ++d) if (round.closed[d]) cl += (cl.empty() ? "" : ",") + std::to_string(d);
            logf("\n[master] RE-PLAN %u COMPLETE in %.2f s: %u regions re-solved, %u reused, 0 shortest-path searches\n",
                 round.id, secs, round.solved, round.reused);
            logf("[master]   rows moved between workers: %.1f MB (%u relayed blocks); %u blocks used in place on their owner\n",
                 round.mb_moved, round.remote_blocks, round.local_blocks);
            logf("[master]   %u points served (%.2f M people), %u cut off (%llu people), %.0f truck-hours\n",
                 tot.served, tot.served_pop / 1e6, tot.cut, (unsigned long long)tot.cut_pop, (tot.route_cost + tot.full_cost) / 36000.0);
            logf("[master]   plan fingerprint %s; check with: route_seq --flood %s --points %u --capacity %u --iters %u%s%s\n",
                 hex16(tot.fingerprint).c_str(), flood.c_str(), K, round.prm.capacity, round.prm.lns_iters,
                 cl.empty() ? "" : " --close ", cl.c_str());
            char buf[512];
            std::snprintf(buf, sizeof(buf), "{\"id\":%u,\"seconds\":%.3f,\"solved\":%u,\"reused\":%u,\"mb_moved\":%.2f,"
                          "\"remote_blocks\":%u,\"local_blocks\":%u,\"fingerprint\":\"%s\",\"check\":\"route_seq --flood %s --points %u --capacity %u --iters %u%s%s\"}",
                          round.id, secs, round.solved, round.reused, round.mb_moved, round.remote_blocks, round.local_blocks,
                          hex16(tot.fingerprint).c_str(), flood.c_str(), K, round.prm.capacity, round.prm.lns_iters,
                          cl.empty() ? "" : " --close ", cl.c_str());
            last_replan_json = buf;
            std::string csv = "results/timings/replans.csv";
            bool fresh = !std::filesystem::exists(csv);
            if (FILE* f = std::fopen(csv.c_str(), "a")) {
                if (fresh) std::fprintf(f, "timestamp,flood,points,closed,capacity,iters,seconds,solved,reused,mb_moved,remote_blocks,local_blocks,fingerprint\n");
                char ts[32]; std::time_t tn = std::time(nullptr); std::strftime(ts, sizeof(ts), "%Y-%m-%d_%H%M%S", std::localtime(&tn));
                std::fprintf(f, "%s,%s,%u,%s,%u,%u,%.3f,%u,%u,%.2f,%u,%u,%s\n", ts, flood.c_str(), K, cl.c_str(), round.prm.capacity,
                             round.prm.lns_iters, secs, round.solved, round.reused, round.mb_moved, round.remote_blocks,
                             round.local_blocks, hex16(tot.fingerprint).c_str());
                std::fclose(f);
            }
            round.active = false;
        };

        auto enqueue_solve = [&](Job& jb) {
            uint32_t Y = jb.Y;
            Writer w;
            w.put(round.id); w.put(Y);
            w.put(round.prm.capacity); w.put(round.prm.household); w.put(round.prm.neighbours);
            w.put(round.prm.lns_iters); w.put(round.prm.destroy);
            w.put_vec(round.cand[Y]); w.put_vec(jb.cols);
            w.put(uint32_t(jb.blocks.size()));
            for (Block& b : jb.blocks) {
                w.put(b.X); w.put(uint32_t(b.local ? 1 : 0)); w.put_vec(b.moved);
                if (!b.local) { w.put_vec(b.rows); std::vector<uint32_t>().swap(b.rows); }
            }
            int ow = tasks[Y].owner;
            workers[ow].outq.emplace_back(MSG_SOLVE, std::move(w.buf));
            pump_round(ow);
        };

        auto start_round = [&] {
            for (auto& t : tasks) if (t.state != State::DONE) return;     // rows still being (re)built
            round_wanted = false;
            round.id += 1; round.active = true; round.t0 = clock_s();
            round.closed = want_closed; round.prm = want_prm;
            round.jobs.clear(); round.solved = round.reused = round.local_blocks = round.remote_blocks = round.jobs_left = 0;
            round.mb_moved = 0; round.solve_s = 0;
            std::vector<int> reg = assign_regions(P, depot_rows, depot_back, &round.closed);
            round.no_depot.clear();
            for (uint32_t j = 0; j < P.N; ++j) if (reg[j] < 0) round.no_depot.push_back(j);
            round.cand.assign(P.D, {});
            std::string cl;
            for (uint32_t d = 0; d < P.D; ++d) {
                if (round.closed[d]) { cl += (cl.empty() ? "" : ",") + std::to_string(d); cur_how[d] = "closed"; continue; }
                round.cand[d] = region_points(P, reg, d);
            }
            logf("\n[master] RE-PLAN %u: closed depots [%s], capacity %u, %u iterations\n",
                 round.id, cl.c_str(), round.prm.capacity, round.prm.lns_iters);
            for (uint32_t Y = 0; Y < P.D; ++Y) {
                if (round.closed[Y]) continue;
                const std::vector<uint32_t>& c = round.cand[Y];
                if (c == tasks[Y].cand && same_prm(round.prm, base_prm)) {
                    cur_res[Y] = results[Y]; cur_cand[Y] = c; cur_prm[Y] = round.prm; cur_valid[Y] = 1;
                    cur_how[Y] = "base"; ++round.reused; continue;
                }
                if (cur_valid[Y] && c == cur_cand[Y] && same_prm(round.prm, cur_prm[Y])) {
                    cur_how[Y] = cur_how[Y] == "closed" ? "kept" : cur_how[Y]; ++round.reused; continue;
                }
                Job& jb = round.jobs[Y];
                jb.Y = Y;
                jb.cols.push_back(Y);
                jb.cols.insert(jb.cols.end(), c.begin(), c.end());
                std::map<uint32_t, std::vector<uint32_t>> moved;      // base region -> its points now in Y
                for (uint32_t j : c) if (base_region[j] != int(Y)) moved[uint32_t(base_region[j])].push_back(j);
                for (auto& kv : moved) {
                    Block b; b.X = kv.first; b.moved = kv.second;
                    b.local = tasks[b.X].owner == tasks[Y].owner;
                    if (b.local) ++round.local_blocks;
                    else {
                        ++round.remote_blocks; ++jb.waiting;
                        Writer w; w.put(round.id); w.put(b.X); w.put(Y); w.put_vec(b.moved); w.put_vec(jb.cols);
                        workers[tasks[b.X].owner].outq.emplace_back(MSG_EXTRACT, std::move(w.buf));
                    }
                    logf("[master]   region %2u takes %5zu points of closed region %2u (rows %s)\n", Y, b.moved.size(), b.X,
                         b.local ? "already on the same worker" : ("relayed from " + workers[tasks[b.X].owner].name).c_str());
                    jb.blocks.push_back(std::move(b));
                }
                ++round.jobs_left;
            }
            for (auto& kv : round.jobs) if (kv.second.waiting == 0) enqueue_solve(kv.second);
            for (int w = 0; w < int(workers.size()); ++w) pump_round(w);
            if (round.jobs_left == 0) finish_round();
        };

        auto handle_command = [&](std::string line) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.empty()) return;
            std::string cmd = line.substr(0, line.find(' ')), arg = line.find(' ') == std::string::npos ? "" : line.substr(line.find(' ') + 1);
            logf("[master] command: %s\n", line.c_str());
            try {
                if (cmd == "quit" || cmd == "exit") { quit = true; return; }
                if (!route || !serve) return;
                if (cmd == "close" || cmd == "open") {
                    std::vector<uint8_t> m = parse_depots(arg, P.D);
                    for (uint32_t d = 0; d < P.D; ++d) if (m[d]) want_closed[d] = cmd == "close";
                } else if (cmd == "capacity") {
                    uint32_t q = std::strtoul(arg.c_str(), nullptr, 10);
                    if (q < 10) throw std::runtime_error("capacity must be at least 10");
                    want_prm.capacity = q;
                } else if (cmd == "iters") {
                    want_prm.lns_iters = std::strtoul(arg.c_str(), nullptr, 10);
                } else if (cmd == "reset") {
                    want_closed.assign(P.D, 0); want_prm = base_prm;
                } else {
                    logf("[master] commands: close D[,D..] | open D[,D..] | capacity Q | iters N | reset | quit\n");
                    return;
                }
                round_wanted = true;
            } catch (const std::exception& e) { logf("[master] bad command: %s\n", e.what()); }
        };

        auto finish_base = [&] {                        // the first plan is complete
            base_complete = true;
            wall = clock_s() - t_start;
            uint64_t checksum = 0, unreachable = 0;
            for (auto& tk : tasks) { checksum += tk.checksum; unreachable += tk.unreachable; }
            if (route) {
                std::vector<RegionResult> part;              // --regions: only the regions computed here
                std::vector<uint32_t> part_nod;
                if (skipped) for (uint32_t d = 0; d < P.D; ++d) if (only[d]) part.push_back(results[d]);
                const std::vector<RegionResult>& res_out = skipped ? part : results;
                const std::vector<uint32_t>& nod_out = skipped ? part_nod : no_depot;
                PlanTotals tot = write_plan("results/plan_" + flood + ".csv", "results/cutoff_" + flood + ".csv", P, res_out, nod_out);
                base_tot = write_live(res_out, nod_out);
                for (uint32_t d = 0; d < P.D; ++d) {
                    cur_res[d] = results[d]; cur_cand[d] = tasks[d].cand; cur_prm[d] = base_prm; cur_valid[d] = 1; cur_how[d] = "base";
                }
                round.closed.assign(P.D, 0); round.no_depot = no_depot;
                logf("\n[master] PLAN COMPLETE in %.2f s (+ %.2f s setup)\n", wall, setup_s);
                logf("[master] %u points served (%.2f M people), %llu packs, %u full trips + %u routes, %.0f truck-hours\n",
                     tot.served, tot.served_pop / 1e6, (unsigned long long)tot.packs, tot.full_trips, tot.routes,
                     (tot.route_cost + tot.full_cost) / 36000.0);
                logf("[master] cut off: %u points, %llu people; plan written to results/plan_%s.csv\n",
                     tot.cut, (unsigned long long)tot.cut_pop, flood.c_str());
                logf("[master] table checksum (region rows) %016llx\n", (unsigned long long)checksum);
                result_hex = hex16(tot.fingerprint);
            } else {
                logf("\n[master] TABLE COMPLETE in %.2f s: %u rows, unreachable pairs %.2f%%\n", wall, K, 100.0 * unreachable / (double(K) * K));
                result_hex = hex16(checksum);
            }
            logf("[master] tasks reassigned after failures: %u, late duplicates dropped: %u\n", reassigned, duplicates);
            std::string worker_summary, names;
            uint32_t total_threads = 0;
            for (auto& wk : workers) {
                if (wk.name.empty()) continue;
                uint64_t rows = 0; for (uint32_t ti : wk.done) rows += tasks[ti].size();
                logf("[master]   %-14s %-5s %5llu rows (%.0f MB held), compute %.1f s, idle/comm %.1f s\n",
                     wk.name.c_str(), wk.alive ? "alive" : "DEAD", (unsigned long long)rows, double(rows) * K * 4 / 1e6,
                     wk.compute_s, wk.alive ? wall - wk.compute_s : 0.0);
                char buf[160];
                std::snprintf(buf, sizeof(buf), "%s%s:%u:%llu:%.1f", worker_summary.empty() ? "" : " ", wk.name.c_str(),
                              wk.threads, (unsigned long long)rows, wk.compute_s);
                worker_summary += buf; total_threads += wk.threads;
                names += (names.empty() ? "" : "+") + wk.name;
            }
            const char* verdict = expect.empty() ? "" : (expect == result_hex ? "MATCH" : "MISMATCH");
            logf("[master] %s %s%s%s\n", route ? "plan fingerprint" : "checksum", result_hex.c_str(),
                 expect.empty() ? "" : "  ", expect.empty() ? "" : (expect == result_hex ? "MATCHES sequential baseline" : "MISMATCH with sequential baseline"));
            logf("[master] log saved to %s\n", log_path.c_str());
            std::string csv = "results/timings/runs.csv";
            bool fresh = !std::filesystem::exists(csv);
            if (FILE* f = std::fopen(csv.c_str(), "a")) {
                if (fresh) std::fprintf(f, "timestamp,tag,mode,flood,points,workers,total_threads,wall_s,setup_s,reassigned,result,expected,match,worker_detail\n");
                std::fprintf(f, "%s,%s,%s,%s,%u,%s,%u,%.3f,%.3f,%u,%s,%s,%s,%s\n", stamp, tag.c_str(), mode.c_str(), flood.c_str(),
                             K, names.c_str(), total_threads, wall, setup_s, reassigned, result_hex.c_str(), expect.c_str(), verdict,
                             worker_summary.c_str());
                std::fclose(f);
            }
            if (serve)
                logf("\n[master] SERVING: the workers keep %.0f MB of travel-time rows in memory.\n"
                     "[master] type a command (close D | open D | capacity Q | iters N | reset | quit) or use the dashboard\n",
                     double(P.N - P.D - no_depot.size()) * K * 4 / 1e6);
            else quit = true;
        };

        double last_status = 0;
        auto write_status = [&](double t) {
            std::string s = "{";
            char b[512];
            const char* phase = !started ? "waiting" : !base_complete ? "building" : round.active ? "replanning"
                              : (done_count < tasks.size()) ? "rebuilding" : "ready";
            std::snprintf(b, sizeof(b), "\"mode\":\"%s\",\"flood\":\"%s\",\"points\":%u,\"depots\":%u,\"phase\":\"%s\","
                          "\"serve\":%s,\"elapsed\":%.2f,\"wall\":%.2f,\"setup_s\":%.2f,\"tasks_total\":%zu,\"tasks_done\":%u,"
                          "\"reassigned\":%u,\"plan_version\":%u,\"want_workers\":%u,\"expect\":%s,\"base_fingerprint\":%s,",
                          mode.c_str(), flood.c_str(), K, route ? P.D : 0, phase, serve ? "true" : "false",
                          started ? t - t_start : 0.0, wall, setup_s, tasks.size(), done_count, reassigned, plan_version, want_workers,
                          jstr(expect).c_str(), jstr(result_hex).c_str());
            s += b;
            s += "\"workers\":[";
            bool first = true;
            for (auto& wk : workers) {
                if (wk.name.empty()) continue;
                std::string fl, dn;
                for (uint32_t ti : wk.in_flight) fl += (fl.empty() ? "" : ",") + std::to_string(route ? tasks[ti].region : ti);
                for (uint32_t ti : wk.done) dn += (dn.empty() ? "" : ",") + std::to_string(route ? tasks[ti].region : ti);
                std::snprintf(b, sizeof(b), "%s{\"name\":%s,\"threads\":%u,\"mem_mb\":%u,\"alive\":%s,\"held_mb\":%.1f,"
                              "\"compute_s\":%.2f,\"last_seen\":%.2f,\"busy\":%s,",
                              first ? "" : ",", jstr(wk.name).c_str(), wk.threads, wk.mem_mb, wk.alive ? "true" : "false",
                              wk.alive ? held_bytes(wk) / 1e6 : 0.0, wk.compute_s, t - wk.last_seen,
                              (!wk.in_flight.empty() || wk.round_busy) ? "true" : "false");
                s += b; s += "\"in_flight\":[" + fl + "],\"done\":[" + dn + "]}";
                first = false;
            }
            s += "],";
            if (route) {
                s += "\"regions\":[";
                for (uint32_t d = 0; d < tasks.size(); ++d) {
                    const Task& tk = tasks[d];
                    const RegionResult& r = cur_valid[d] ? cur_res[d] : results[d];
                    bool have = cur_valid[d] || have_base[d];
                    uint32_t ft = 0; for (uint32_t x : r.plan.full_trips) ft += x;
                    const char* st = tk.state == State::DONE ? "done" : tk.state == State::ASSIGNED ? "assigned" : "pending";
                    std::string how = cur_how[d];
                    if (round.active && round.jobs.count(d) && !round.jobs[d].done) how = "re-planning";
                    if (!base_complete) how = have_base[d] ? "base" : "";
                    std::snprintf(b, sizeof(b), "%s{\"id\":%u,\"points\":%u,\"state\":\"%s\",\"owner\":%s,\"rebuild\":%s,"
                                  "\"t_assign\":%.2f,\"t_done\":%.2f,\"rows_s\":%.2f,\"solve_s\":%.2f,\"plan\":\"%s\","
                                  "\"served\":%zu,\"routes\":%zu,\"full_trips\":%u,\"packs\":%llu,\"hours\":%.1f}",
                                  d ? "," : "", d, tk.size(), st,
                                  jstr(tk.owner >= 0 ? workers[tk.owner].name : "").c_str(), tk.rebuild ? "true" : "false",
                                  tk.t_assign, tk.t_done, have_base[d] ? results[d].rows_s : 0.0, have ? r.solve_s : 0.0, how.c_str(),
                                  have ? r.plan.pts.size() : 0, have ? r.plan.routes.size() : 0, have ? ft : 0,
                                  (unsigned long long)(have ? r.plan.packs : 0), have ? (r.plan.route_cost + r.plan.full_cost) / 36000.0 : 0.0);
                    s += b;
                }
                s += "],";
                std::string cl, wcl;
                for (uint32_t d = 0; d < P.D; ++d) {
                    if (cur_closed[d]) cl += (cl.empty() ? "" : ",") + std::to_string(d);
                    if (want_closed[d]) wcl += (wcl.empty() ? "" : ",") + std::to_string(d);
                }
                std::snprintf(b, sizeof(b), "\"scenario\":{\"closed\":[%s],\"capacity\":%u,\"iters\":%u},"
                              "\"requested\":{\"closed\":[%s],\"capacity\":%u,\"iters\":%u},",
                              cl.c_str(), cur_scn_prm.capacity, cur_scn_prm.lns_iters, wcl.c_str(), want_prm.capacity, want_prm.lns_iters);
                s += b;
                std::snprintf(b, sizeof(b), "\"totals\":{\"served\":%u,\"served_pop\":%llu,\"cut\":%u,\"cut_pop\":%llu,\"packs\":%llu,"
                              "\"full_trips\":%u,\"routes\":%u,\"truck_hours\":%.1f,\"fingerprint\":\"%s\"},",
                              cur_tot.served, (unsigned long long)cur_tot.served_pop, cur_tot.cut, (unsigned long long)cur_tot.cut_pop,
                              (unsigned long long)cur_tot.packs, cur_tot.full_trips, cur_tot.routes,
                              (cur_tot.route_cost + cur_tot.full_cost) / 36000.0, plan_version ? hex16(cur_tot.fingerprint).c_str() : "");
                s += b;
                std::snprintf(b, sizeof(b), "\"base_totals\":{\"served\":%u,\"served_pop\":%llu,\"cut\":%u,\"cut_pop\":%llu,"
                              "\"packs\":%llu,\"truck_hours\":%.1f},",
                              base_tot.served, (unsigned long long)base_tot.served_pop, base_tot.cut, (unsigned long long)base_tot.cut_pop,
                              (unsigned long long)base_tot.packs, (base_tot.route_cost + base_tot.full_cost) / 36000.0);
                s += b;
                s += "\"last_replan\":" + last_replan_json + ",";
            }
            s += "\"events\":[";
            for (size_t i = 0; i < g_events.size(); ++i) s += (i ? "," : "") + jstr(g_events[i]);
            s += "]}";
            if (FILE* f = std::fopen((LIVE + "status.json.tmp").c_str(), "wb")) {
                std::fwrite(s.data(), 1, s.size(), f); std::fclose(f);
                MoveFileExA((LIVE + "status.json.tmp").c_str(), (LIVE + "status.json").c_str(), MOVEFILE_REPLACE_EXISTING);
            }
            last_status = t; g_dirty = false;
        };

        while (!quit) {
            fd_set rd; FD_ZERO(&rd); FD_SET(listener, &rd);
            for (auto& wk : workers) if (wk.alive) FD_SET(wk.sock, &rd);
            timeval tv{0, 250000};
            select(0, &rd, nullptr, nullptr, &tv);
            double t = clock_s();
            if (FD_ISSET(listener, &rd)) {
                SOCKET s = accept(listener, nullptr, nullptr);
                if (s != INVALID_SOCKET) { Worker wk; wk.sock = s; wk.last_seen = t; workers.push_back(wk); }
            }
            for (int w = 0; w < int(workers.size()); ++w) {
                Worker& wk = workers[w];
                if (!wk.alive || !FD_ISSET(wk.sock, &rd)) continue;
                Message m;
                if (!recv_msg(wk.sock, m)) { declare_dead(w, "connection closed"); continue; }
                if (wk.silence_warned) { wk.silence_warned = false; logf("[master] %s is back after %.1f s\n", wk.name.c_str(), t - wk.last_seen); }
                wk.last_seen = t;
                if (m.type == MSG_HELLO) {
                    Hello h = m.as<Hello>();
                    wk.name = h.name; wk.threads = h.threads; wk.mem_mb = h.mem_mb; wk.ready = true;
                    Config c{}; std::snprintf(c.flood, sizeof(c.flood), "%s", flood.c_str()); c.points = K;
                    send_struct(wk.sock, MSG_CONFIG, c);
                    logf("[master] worker %s joined (%u threads, memory limit %.1f GB)\n", wk.name.c_str(), wk.threads, wk.mem_mb / 1000.0);
                    if (started) assign_work(w);
                } else if (m.type == MSG_DONE || m.type == MSG_REGION_DONE) {
                    uint32_t ti; double secs; RegionResult rr;
                    if (m.type == MSG_DONE) {
                        Done d = m.as<Done>(); ti = d.block; secs = d.seconds;
                        if (tasks[ti].state == State::ASSIGNED && tasks[ti].owner == w) { tasks[ti].checksum = d.checksum; tasks[ti].unreachable = d.unreachable; }
                    } else {
                        rr = decode_result(m.payload); ti = rr.region; secs = rr.rows_s + rr.solve_s;
                    }
                    Task& tk = tasks[ti];
                    wk.in_flight.erase(ti);
                    if (tk.state == State::ASSIGNED && tk.owner == w) {    // exactly-once
                        tk.state = State::DONE; tk.seconds = secs; tk.t_done = t - t_start;
                        wk.done.insert(ti); wk.compute_s += secs; ++done_count;
                        if (route && tk.rebuild) {
                            logf("[master] region %2u rows rebuilt by %-10s in %.1f s (row checksum %s)   (%u/%zu)\n",
                                 rr.region, wk.name.c_str(), rr.rows_s, rr.rows_checksum == tk.checksum ? "matches" : "DIFFERS",
                                 done_count, tasks.size());
                            tk.rebuild = false;
                        } else if (route) {
                            tk.checksum = rr.rows_checksum;
                            uint32_t ft = 0; for (uint32_t x : rr.plan.full_trips) ft += x;
                            logf("[master] region %2u done by %-10s rows %6.1f s + routing %5.1f s: %5zu served, %3zu cut, "
                                 "%4u full trips + %4zu routes   (%u/%zu)\n",
                                 rr.region, wk.name.c_str(), rr.rows_s, rr.solve_s, rr.plan.pts.size(), rr.cut.size(),
                                 ft, rr.plan.routes.size(), done_count, tasks.size());
                            results[ti] = std::move(rr); have_base[ti] = 1;
                        } else {
                            logf("[master] block %3u done by %-12s %.2f s   (%u/%zu)\n", ti, wk.name.c_str(), secs, done_count, tasks.size());
                        }
                    } else {
                        ++duplicates;
                        logf("[master] late duplicate of task %u from %s dropped\n", ti, wk.name.c_str());
                    }
                    assign_work(w);
                } else if (m.type == MSG_ROWS) {
                    wk.round_busy = false;
                    Reader rdr(m.payload.data(), m.payload.size());
                    uint32_t rid = rdr.get<uint32_t>(), X = rdr.get<uint32_t>(), Y = rdr.get<uint32_t>();
                    if (round.active && rid == round.id && round.jobs.count(Y)) {
                        Job& jb = round.jobs[Y];
                        for (Block& b : jb.blocks)
                            if (b.X == X && !b.local && !b.have) {
                                b.rows = rdr.get_vec(); b.have = true; --jb.waiting;
                                round.mb_moved += b.rows.size() * 4 / 1e6;
                                logf("[master]   rows of %zu points (region %u -> %u, %.1f MB) received from %s\n",
                                     b.moved.size(), X, Y, b.rows.size() * 4 / 1e6, wk.name.c_str());
                                break;
                            }
                        if (jb.waiting == 0) enqueue_solve(jb);
                    }
                    pump_round(w);
                    assign_work(w);
                } else if (m.type == MSG_SOLVE_DONE) {
                    wk.round_busy = false;
                    Reader rdr(m.payload.data(), m.payload.size());
                    uint32_t rid = rdr.get<uint32_t>();
                    std::vector<uint8_t> rest(m.payload.begin() + 4, m.payload.end());
                    RegionResult rr = decode_result(rest);
                    if (round.active && rid == round.id && round.jobs.count(rr.region) && !round.jobs[rr.region].done) {
                        uint32_t Y = rr.region;
                        round.jobs[Y].done = true; ++round.solved; --round.jobs_left; round.solve_s += rr.solve_s;
                        uint32_t ft = 0; for (uint32_t x : rr.plan.full_trips) ft += x;
                        logf("[master]   region %2u re-planned by %-10s in %.2f s: %5zu served, %4u full trips + %4zu routes\n",
                             Y, wk.name.c_str(), rr.solve_s, rr.plan.pts.size(), ft, rr.plan.routes.size());
                        cur_res[Y] = std::move(rr); cur_cand[Y] = round.cand[Y]; cur_prm[Y] = round.prm; cur_valid[Y] = 1;
                        cur_how[Y] = "re-planned";
                        if (round.jobs_left == 0) finish_round();
                    }
                    pump_round(w);
                    assign_work(w);
                }
            }
            for (int w = 0; w < int(workers.size()); ++w) {
                Worker& wk = workers[w];
                if (!wk.alive) continue;
                double silent = t - wk.last_seen;
                if (silent > timeout) {
                    char why[64]; std::snprintf(why, sizeof(why), "no heartbeat for %.1f s", silent);
                    declare_dead(w, why);
                } else if (silent > 3.0 && !wk.silence_warned) {
                    wk.silence_warned = true;          // a near-miss: shows how close a slow network comes to the limit
                    logf("[master] warning: %s silent for %.1f s (declared dead after %.0f s)\n", wk.name.c_str(), silent, timeout);
                }
            }
            if (started && !pending.empty() && !stall_warned) {   // idle workers but nothing fits anywhere
                bool busy = false;
                for (auto& wk : workers) busy |= wk.alive && !wk.in_flight.empty();
                if (!busy) {
                    stall_warned = true;
                    logf("[master] WARNING: %zu regions do not fit in any live worker's memory limit; "
                         "add a worker or use fewer points\n", pending.size());
                }
            }
            uint32_t ready = 0;
            for (auto& wk : workers) ready += wk.alive && wk.ready;
            if (!started && ready >= want_workers) {
                started = true; t_start = t;
                logf("[master] %u workers ready: starting\n", ready);
                for (int w = 0; w < int(workers.size()); ++w) assign_work(w);
            }
            if (started && !base_complete && done_count == tasks.size()) finish_base();

            // commands (console thread + dashboard file)
            std::vector<std::string> cmds;
            { std::lock_guard<std::mutex> lk(cmd_mu); cmds.assign(cmd_queue.begin(), cmd_queue.end()); cmd_queue.clear(); }
            if (FILE* f = std::fopen((LIVE + "commands.txt").c_str(), "rb")) {
                std::fseek(f, 0, SEEK_END); long n = std::ftell(f);
                if (n > cmd_offset) {
                    std::string buf(size_t(n - cmd_offset), '\0');
                    std::fseek(f, cmd_offset, SEEK_SET);
                    size_t got = std::fread(&buf[0], 1, buf.size(), f);
                    buf.resize(got);
                    size_t last = buf.rfind('\n');
                    if (last != std::string::npos) {
                        cmd_offset += long(last + 1);
                        size_t i = 0;
                        while (i <= last) { size_t j = buf.find('\n', i); cmds.push_back(buf.substr(i, j - i)); i = j + 1; }
                    }
                }
                std::fclose(f);
            }
            for (auto& c : cmds) handle_command(c);
            if (serve && base_complete && round_wanted && !round.active) start_round();

            if (g_dirty || t - last_status > 1.0) write_status(t);
        }
        write_status(clock_s());
        for (auto& wk : workers) if (wk.alive) { send_msg(wk.sock, MSG_SHUTDOWN); closesocket(wk.sock); }
        closesocket(listener);
        logf("[master] stopped\n");
    } catch (const std::exception& e) {
        logf("[master] error: %s\n", e.what());
        return 1;
    }
    if (g_log) std::fclose(g_log);
    std::fflush(stdout);
    std::_Exit(0);                                   // do not wait for the console reader thread
}
