// Master (coordinator) for the distributed system.
//
//   --mode table : Stage 1 only. The travel-time table is split into row blocks; workers compute
//                  and keep them. Result: order-independent table checksum.
//   --mode route : Stages 1+2. The master assigns every point to its fastest depot (service region),
//                  hands out whole regions (largest first); each worker computes the region's table
//                  rows, keeps them, plans the region's truck routes and sends back only the routes.
//                  Result: plan files + plan fingerprint (must equal route_seq's).
//
// Usage: master [--mode table|route] [--port P] [--flood DATE] [--points K] [--block B]
//               [--workers W] [--timeout S] [--expect HEX] [--capacity Q] [--iters N] [--tag TEXT]
//   --workers W   wait until W workers have joined before starting (default 2)
//   --timeout S   seconds without any message before a worker is declared dead (default 3)
//   --expect HEX  result of the sequential baseline; printed as MATCH / MISMATCH
//   --tag TEXT    label stored with the run in results/timings/runs.csv (e.g. "home-2node")
// Every run writes results/runs/<time>_<mode>.log and appends one line to results/timings/runs.csv.
#include <omp.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <set>
#include <string>
#include <vector>
#include "../common/data.hpp"
#include "../common/dijkstra.hpp"
#include "../common/net.hpp"
#include "../common/plan_io.hpp"
#include "../common/region.hpp"

static FILE* g_log = nullptr;
static void logf(const char* fmt, ...) {               // print to the console and to the run's log file
    va_list a; va_start(a, fmt); std::vprintf(fmt, a); va_end(a);
    if (g_log) { va_start(a, fmt); std::vfprintf(g_log, fmt, a); va_end(a); std::fflush(g_log); }
    std::fflush(stdout);
}

enum class State { PENDING, ASSIGNED, DONE };

struct Task {                     // a row block (table mode) or a service region (route mode)
    uint32_t begin = 0, end = 0;  // table mode: rows [begin, end)
    uint32_t region = 0;          // route mode
    std::vector<uint32_t> cand;   // route mode: the region's points
    State state = State::PENDING;
    int owner = -1;
    uint64_t checksum = 0, unreachable = 0;
    double seconds = 0;
    uint32_t size() const { return cand.empty() ? end - begin : uint32_t(cand.size()); }
};

struct Worker {
    SOCKET sock = INVALID_SOCKET;
    std::string name;
    uint32_t threads = 0, mem_mb = 0;
    bool alive = true, ready = false;
    double last_seen = 0, compute_s = 0;
    std::set<uint32_t> in_flight, done;
};

int main(int argc, char** argv) {
    std::string mode = "table", flood = "2022-08-27", expect, tag, dir = "data_flood/prepared";
    uint16_t port = 5555;
    uint32_t K = 5000, B = 250, want_workers = 2;
    double timeout = 3.0;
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
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    if (mode != "table" && mode != "route") { std::fprintf(stderr, "--mode must be table or route\n"); return 1; }
    const bool route = mode == "route";
    const uint32_t PREFETCH = route ? 1 : 2;   // regions are large: hand out one at a time to avoid stragglers

    char stamp[32]; std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H%M%S", std::localtime(&now));
    std::filesystem::create_directories("results/runs");
    std::filesystem::create_directories("results/timings");
    std::string log_path = std::string("results/runs/") + stamp + "_" + mode + ".log";
    g_log = std::fopen(log_path.c_str(), "w");

    try {
        net_init();
        double t_setup0 = clock_s();
        Points P = load_points(dir + "/points_" + flood + ".bin", K);
        K = P.N;
        std::vector<Task> tasks;
        std::vector<uint32_t> no_depot, depot_rows;
        if (!route) {
            for (uint32_t r = 0; r < K; r += B) { Task t; t.begin = r; t.end = std::min(K, r + B); tasks.push_back(t); }
        } else {                                     // depot rows -> service regions (master does this itself)
            Graph g = load_graph(dir + "/graph_" + flood + ".bin");
            Targets T(g, P);
            std::vector<uint32_t> depots(P.D);
            for (uint32_t d = 0; d < P.D; ++d) depots[d] = d;
            rows_from(g, P, T, depots, depot_rows);
            std::vector<int> region = assign_regions(P, depot_rows);
            for (uint32_t j = 0; j < P.N; ++j) if (region[j] < 0) no_depot.push_back(j);
            for (uint32_t d = 0; d < P.D; ++d) { Task t; t.region = d; t.cand = region_points(P, region, d); tasks.push_back(t); }
        }
        std::deque<uint32_t> pending;
        std::vector<uint32_t> order(tasks.size());
        for (uint32_t i = 0; i < tasks.size(); ++i) order[i] = i;
        if (route)                                   // largest region first (LPT), so no big region is left for the end
            std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return tasks[a].size() > tasks[b].size(); });
        for (uint32_t i : order) pending.push_back(i);
        double setup_s = clock_s() - t_setup0;

        if (route)
            logf("[master] mode route, flood %s: %u points, %u depots -> %zu regions (largest %u points), "
                 "%zu points reached by no depot; setup %.2f s; waiting for %u workers on port %u\n",
                 flood.c_str(), K, P.D, tasks.size(), tasks[order[0]].size(), no_depot.size(), setup_s, want_workers, port);
        else
            logf("[master] mode table, flood %s: %u x %u table (%.2f GB), %zu blocks of %u rows; waiting for %u workers on port %u\n",
                 flood.c_str(), K, K, double(K) * K * 4 / 1e9, tasks.size(), B, want_workers, port);

        SOCKET listener = listen_on(port);
        std::vector<Worker> workers;
        std::vector<RegionResult> results(route ? tasks.size() : 0);
        bool started = false, stall_warned = false;
        double t_start = 0;
        uint32_t done_count = 0, reassigned = 0, duplicates = 0;

        auto send_task = [&](Worker& wk, uint32_t ti) {
            Task& t = tasks[ti];
            if (!route) { Assign a{ti, t.begin, t.end}; send_struct(wk.sock, MSG_ASSIGN, a); return; }
            Writer w;
            w.put(t.region); w.put(prm.capacity); w.put(prm.household); w.put(prm.neighbours);
            w.put(prm.lns_iters); w.put(prm.destroy); w.put_vec(t.cand);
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
            while (wk.alive && wk.ready && wk.in_flight.size() < PREFETCH && !pending.empty()) {
                // first task (in priority order) that still fits in this worker's memory limit
                auto it = pending.begin();
                double free_b = double(wk.mem_mb) * 1e6 - held_bytes(wk);
                while (it != pending.end() && task_bytes(*it) > free_b) ++it;
                if (it == pending.end()) break;               // nothing fits: leave the rest to other workers
                uint32_t ti = *it; pending.erase(it);
                tasks[ti].state = State::ASSIGNED; tasks[ti].owner = w;
                wk.in_flight.insert(ti);
                send_task(wk, ti);
                if (route) logf("[master] region %2u (%5u points) -> %s\n", tasks[ti].region, tasks[ti].size(), wk.name.c_str());
            }
        };
        auto declare_dead = [&](int w, const char* why) {
            Worker& wk = workers[w];
            if (!wk.alive) return;
            wk.alive = false;
            closesocket(wk.sock);
            uint32_t lost_run = 0, lost_done = 0;
            for (uint32_t ti : wk.in_flight) { tasks[ti].state = State::PENDING; tasks[ti].owner = -1; pending.push_front(ti); ++lost_run; }
            if (!route)                               // table rows lived only in its memory: recompute them.
                for (uint32_t ti : wk.done) {         // (route mode: finished regions' plans are already here.)
                    tasks[ti].state = State::PENDING; tasks[ti].owner = -1; pending.push_back(ti); --done_count; ++lost_done;
                }
            reassigned += lost_run + lost_done;
            wk.in_flight.clear(); if (!route) wk.done.clear();
            logf("[master] WORKER %s DEAD (%s): %u tasks back to PENDING (%u in progress, %u finished but lost)\n",
                 wk.name.c_str(), why, lost_run + lost_done, lost_run, lost_done);
            for (int o = 0; o < int(workers.size()); ++o) assign_work(o);
        };

        while (!(started && done_count == tasks.size())) {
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
                        tk.state = State::DONE; tk.seconds = secs;
                        wk.done.insert(ti); wk.compute_s += secs; ++done_count;
                        if (route) {
                            tk.checksum = rr.rows_checksum;
                            uint32_t ft = 0; for (uint32_t x : rr.plan.full_trips) ft += x;
                            logf("[master] region %2u done by %-10s rows %6.1f s + routing %5.1f s: %5zu served, %3zu cut, "
                                 "%4u full trips + %4zu routes   (%u/%zu)\n",
                                 rr.region, wk.name.c_str(), rr.rows_s, rr.solve_s, rr.plan.pts.size(), rr.cut.size(),
                                 ft, rr.plan.routes.size(), done_count, tasks.size());
                            results[ti] = std::move(rr);
                        } else {
                            logf("[master] block %3u done by %-12s %.2f s   (%u/%zu)\n", ti, wk.name.c_str(), secs, done_count, tasks.size());
                        }
                    } else {
                        ++duplicates;
                        logf("[master] late duplicate of task %u from %s dropped\n", ti, wk.name.c_str());
                    }
                    assign_work(w);
                }
            }
            for (int w = 0; w < int(workers.size()); ++w)
                if (workers[w].alive && t - workers[w].last_seen > timeout) declare_dead(w, "no heartbeat");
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
        }
        double wall = clock_s() - t_start;

        uint64_t checksum = 0, unreachable = 0;
        for (auto& tk : tasks) { checksum += tk.checksum; unreachable += tk.unreachable; }
        std::string result_hex;
        char hex[17];
        if (route) {
            PlanTotals tot = write_plan("results/plan_" + flood + ".csv", "results/cutoff_" + flood + ".csv", P, results, no_depot);
            logf("\n[master] PLAN COMPLETE in %.2f s (+ %.2f s setup)\n", wall, setup_s);
            logf("[master] %u points served (%.2f M people), %llu packs, %u full trips + %u routes, %.0f truck-hours\n",
                 tot.served, tot.served_pop / 1e6, (unsigned long long)tot.packs, tot.full_trips, tot.routes,
                 (tot.route_cost + tot.full_cost) / 36000.0);
            logf("[master] cut off: %u points, %llu people; plan written to results/plan_%s.csv\n",
                 tot.cut, (unsigned long long)tot.cut_pop, flood.c_str());
            logf("[master] table checksum (region rows) %016llx\n", (unsigned long long)checksum);
            std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)tot.fingerprint);
        } else {
            logf("\n[master] TABLE COMPLETE in %.2f s: %u rows, unreachable pairs %.2f%%\n", wall, K, 100.0 * unreachable / (double(K) * K));
            std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)checksum);
        }
        result_hex = hex;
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
        for (auto& wk : workers) if (wk.alive) { send_msg(wk.sock, MSG_SHUTDOWN); closesocket(wk.sock); }
        closesocket(listener);
    } catch (const std::exception& e) {
        logf("[master] error: %s\n", e.what());
        return 1;
    }
    if (g_log) std::fclose(g_log);
    return 0;
}
