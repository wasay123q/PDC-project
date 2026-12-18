// Worker: computes travel-time rows, keeps them in its own memory (owner computes), plans regions,
// and later re-plans regions from those kept rows when the master sends a new scenario.
//
// Usage: worker --master HOST[:PORT] [--name NAME] [--threads T] [--data DIR] [--die-after B] [--mem-gb G]
//   --mem-gb G     memory this worker may fill with table rows (default: free RAM at start - 2 GB, at most
//                  70% of all RAM); the master only assigns work that fits
//   --die-after B  crash on purpose after finishing B blocks (repeatable failure test)
#include <omp.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "../common/data.hpp"
#include "../common/dijkstra.hpp"
#include "../common/net.hpp"
#include "../common/region.hpp"

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv) {
    std::string master = "127.0.0.1", name, dir = "data_flood/prepared";
    int threads = omp_get_max_threads(), die_after = -1;
    double mem_gb = 0;                                       // 0 = 70% of physical RAM
    uint16_t port = 5555;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string a = argv[i], v = argv[i + 1];
        if (a == "--master") {
            auto c = v.find(':');
            master = v.substr(0, c);
            if (c != std::string::npos) port = uint16_t(std::atoi(v.c_str() + c + 1));
        } else if (a == "--name") name = v;
        else if (a == "--threads") threads = std::atoi(v.c_str());
        else if (a == "--data") dir = v;
        else if (a == "--die-after") die_after = std::atoi(v.c_str());
        else if (a == "--mem-gb") mem_gb = std::atof(v.c_str());
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    if (name.empty()) name = "worker-" + std::to_string(GetCurrentProcessId());
    omp_set_num_threads(threads);

    try {
        net_init();
        SOCKET s = connect_to(master, port);
        std::mutex send_mu;                                   // heartbeat thread and main thread share the socket
        auto send_locked = [&](uint8_t type, const void* p, uint32_t n) {
            std::lock_guard<std::mutex> lk(send_mu);
            return send_msg(s, type, p, n);
        };
        // Default limit: the RAM that is FREE now (other programs already take their share) minus 2 GB of
        // headroom for Windows and this process, and never more than 70% of all RAM. A limit taken from the
        // total RAM alone let a busy 16 GB desktop run out of memory and freeze.
        MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
        double total_gb = double(ms.ullTotalPhys) / 1e9, free_gb = double(ms.ullAvailPhys) / 1e9;
        if (mem_gb <= 0) mem_gb = std::max(0.5, std::min(0.7 * total_gb, free_gb - 2.0));
        Hello h{}; std::snprintf(h.name, sizeof(h.name), "%s", name.c_str()); h.threads = uint32_t(threads);
        h.mem_mb = uint32_t(mem_gb * 1000);
        send_locked(MSG_HELLO, &h, sizeof(h));
        std::printf("[%s] connected to %s:%u with %d threads; RAM %.1f GB, free %.1f GB -> memory limit for rows %.1f GB\n",
                    name.c_str(), master.c_str(), port, threads, total_gb, free_gb, mem_gb);
        if (free_gb < 6.0)
            std::printf("[%s] WARNING: only %.1f GB free - close other programs (browser, games) for full-size runs\n",
                        name.c_str(), free_gb);

        std::atomic<bool> running{true};
        std::thread heartbeat([&] {
            // Top priority: the OpenMP threads keep every core busy, the heartbeat must still go out on time.
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
            while (running) {
                if (!send_locked(MSG_HEARTBEAT, nullptr, 0)) break;
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        });

        Graph g; Points p; Targets* t = nullptr;
        std::map<uint32_t, std::vector<uint32_t>> rows;       // block / region id -> its rows (owner computes)
        struct Kept { std::vector<uint32_t> cand, depot_row; };
        std::map<uint32_t, Kept> kept;                        // route mode: each kept region's points + depot row
        auto held_mb = [&] { size_t h = 0; for (auto& kv : rows) h += kv.second.size(); return h * 4 / 1e6; };
        int blocks_done = 0;
        bool shutdown = false;
        Message m;
        while (recv_msg(s, m)) {
            if (m.type == MSG_CONFIG) {
                Config c = m.as<Config>();
                double t0 = now_s();
                std::string flood(c.flood);
                g = load_graph(dir + "/graph_" + flood + ".bin");
                p = load_points(dir + "/points_" + flood + ".bin", c.points);
                delete t; t = new Targets(g, p);
                std::printf("[%s] loaded flood %s: %u nodes, %u points in %.2f s\n",
                            name.c_str(), flood.c_str(), g.n, p.N, now_s() - t0);
            } else if (m.type == MSG_ASSIGN) {
                Assign a = m.as<Assign>();
                uint32_t nrows = a.row_end - a.row_begin;
                std::vector<uint32_t>& block = rows[a.block];
                block.assign(size_t(nrows) * p.N, 0);
                uint64_t checksum = 0, unreachable = 0, settled = 0;
                double t0 = now_s();
#pragma omp parallel reduction(+ : checksum, unreachable, settled)
                {
                    Dijkstra dj(g);
#pragma omp for schedule(dynamic, 1)
                    for (uint32_t i = a.row_begin; i < a.row_end; ++i) {
                        settled += dj.run(p.node[i], *t);
                        uint32_t* row = block.data() + size_t(i - a.row_begin) * p.N;
                        dj.row(p, row);
                        for (uint32_t j = 0; j < p.N; ++j) unreachable += (row[j] == INF);
                        checksum += row_hash(i, row, p.N);
                    }
                }
                Done d{a.block, nrows, checksum, unreachable, settled, now_s() - t0};
                send_locked(MSG_DONE, &d, sizeof(d));
                ++blocks_done;
                std::printf("[%s] block %u (rows %u-%u) in %.2f s; holding %zu blocks, %.0f MB\n",
                            name.c_str(), a.block, a.row_begin, a.row_end - 1, d.seconds, rows.size(),
                            double(rows.size()) * nrows * p.N * 4 / 1e6);
                std::fflush(stdout);
                if (die_after >= 0 && blocks_done >= die_after) {
                    std::printf("[%s] --die-after %d reached: crashing on purpose\n", name.c_str(), die_after);
                    std::fflush(stdout);
                    std::_Exit(3);                              // no goodbye, like a real crash
                }
            } else if (m.type == MSG_ASSIGN_REGION) {
                Reader rd(m.payload.data(), m.payload.size());
                uint32_t region = rd.get<uint32_t>();
                RouteParams prm;
                prm.capacity = rd.get<uint32_t>(); prm.household = rd.get<uint32_t>();
                prm.neighbours = rd.get<uint32_t>(); prm.lns_iters = rd.get<uint32_t>(); prm.destroy = rd.get<uint32_t>();
                std::vector<uint32_t> cand = rd.get_vec();
                bool rows_only = rd.get<uint32_t>() != 0;
                std::printf("[%s] region %u: %zu points - computing travel times%s ...\n", name.c_str(), region,
                            cand.size(), rows_only ? " (rebuilding rows lost with a dead worker)" : "");
                std::fflush(stdout);
                Kept& kp = kept[region];
                kp.cand = cand;
                kp.depot_row.assign(p.N, INF);
                { Dijkstra dj(g); dj.run(p.node[region], *t); dj.row(p, kp.depot_row.data()); }
                RegionResult res = process_region(g, p, *t, region, kp.depot_row, cand, prm, &rows[region], rows_only);
                std::vector<uint8_t> payload = encode_result(res);
                send_locked(MSG_REGION_DONE, payload.data(), uint32_t(payload.size()));
                ++blocks_done;
                std::printf("[%s] region %u done: rows %.1f s, routing %.1f s, %zu routes; holding %.0f MB of table rows\n",
                            name.c_str(), region, res.rows_s, res.solve_s, res.plan.routes.size(), held_mb());
                std::fflush(stdout);
                if (die_after >= 0 && blocks_done >= die_after) {
                    std::printf("[%s] --die-after %d reached: crashing on purpose\n", name.c_str(), die_after);
                    std::fflush(stdout);
                    std::_Exit(3);
                }
            } else if (m.type == MSG_EXTRACT) {
                // Rows of some of region X's points, restricted to the columns region Y needs.
                Reader rd(m.payload.data(), m.payload.size());
                uint32_t round = rd.get<uint32_t>(), X = rd.get<uint32_t>(), Y = rd.get<uint32_t>();
                std::vector<uint32_t> moved = rd.get_vec(), cols = rd.get_vec();
                const Kept& kp = kept.at(X);
                const std::vector<uint32_t>& R = rows.at(X);
                std::vector<uint32_t> out(moved.size() * cols.size());
                for (size_t i = 0; i < moved.size(); ++i) {
                    size_t k = std::lower_bound(kp.cand.begin(), kp.cand.end(), moved[i]) - kp.cand.begin();
                    const uint32_t* row = R.data() + k * p.N;
                    for (size_t c = 0; c < cols.size(); ++c) out[i * cols.size() + c] = row[cols[c]];
                }
                Writer w; w.put(round); w.put(X); w.put(Y); w.put_vec(out);
                send_locked(MSG_ROWS, w.buf.data(), uint32_t(w.buf.size()));
                std::printf("[%s] re-plan: sent %zu kept rows of region %u (%zu columns, %.1f MB) for region %u\n",
                            name.c_str(), moved.size(), X, cols.size(), out.size() * 4 / 1e6, Y);
                std::fflush(stdout);
            } else if (m.type == MSG_SOLVE) {
                // Re-plan region Y from rows in memory: Y's own kept rows, kept rows of other regions on this
                // machine (local blocks) and rows relayed from other workers (remote blocks). No Dijkstra.
                double t0 = now_s();
                Reader rd(m.payload.data(), m.payload.size());
                uint32_t round = rd.get<uint32_t>(), Y = rd.get<uint32_t>();
                RouteParams prm;
                prm.capacity = rd.get<uint32_t>(); prm.household = rd.get<uint32_t>();
                prm.neighbours = rd.get<uint32_t>(); prm.lns_iters = rd.get<uint32_t>(); prm.destroy = rd.get<uint32_t>();
                std::vector<uint32_t> cand = rd.get_vec(), cols = rd.get_vec();
                uint32_t nblocks = rd.get<uint32_t>();
                std::vector<int32_t> colpos(p.N, -1);
                for (size_t c = 0; c < cols.size(); ++c) colpos[cols[c]] = int32_t(c);
                struct Ref { const uint32_t* row; bool compact; };
                std::vector<Ref> ref(p.N, Ref{nullptr, false});
                auto use_kept = [&](uint32_t X, const std::vector<uint32_t>& pts) {
                    const Kept& kp = kept.at(X);
                    const std::vector<uint32_t>& R = rows.at(X);
                    for (uint32_t j : pts) {
                        size_t k = std::lower_bound(kp.cand.begin(), kp.cand.end(), j) - kp.cand.begin();
                        ref[j] = Ref{R.data() + k * p.N, false};
                    }
                };
                use_kept(Y, kept.at(Y).cand);
                std::vector<std::vector<uint32_t>> remote;              // keeps relayed rows alive
                remote.reserve(nblocks);
                uint32_t local_blocks = 0;
                for (uint32_t b = 0; b < nblocks; ++b) {
                    uint32_t X = rd.get<uint32_t>(), local = rd.get<uint32_t>();
                    std::vector<uint32_t> moved = rd.get_vec();
                    if (local) { use_kept(X, moved); ++local_blocks; continue; }
                    remote.push_back(rd.get_vec());
                    for (size_t i = 0; i < moved.size(); ++i) ref[moved[i]] = Ref{remote.back().data() + i * cols.size(), true};
                }
                for (uint32_t j : cand) if (!ref[j].row) throw std::runtime_error("re-plan: no row for point " + std::to_string(j));
                RegionResult res = plan_region(p, Y, kept.at(Y).depot_row, cand, prm, [&](size_t k, uint32_t j) {
                    const Ref& r = ref[cand[k]];
                    return r.compact ? r.row[colpos[j]] : r.row[j];
                });
                res.rows_s = 0;
                Writer w; w.put(round);
                std::vector<uint8_t> enc = encode_result(res);
                w.buf.insert(w.buf.end(), enc.begin(), enc.end());
                send_locked(MSG_SOLVE_DONE, w.buf.data(), uint32_t(w.buf.size()));
                std::printf("[%s] re-plan region %u: %zu points (%u local + %zu relayed row blocks), %zu routes in %.2f s, no Dijkstra\n",
                            name.c_str(), Y, cand.size(), local_blocks, remote.size(), res.plan.routes.size(), now_s() - t0);
                std::fflush(stdout);
            } else if (m.type == MSG_SHUTDOWN) {
                std::printf("[%s] shutdown received; held %zu tasks\n", name.c_str(), rows.size());
                shutdown = true;
                break;
            }
        }
        if (!shutdown)
            std::printf("[%s] connection to the master LOST (the master hung up or the network dropped); "
                        "the rows of %zu tasks it held are recomputed elsewhere\n", name.c_str(), rows.size());
        running = false;
        closesocket(s);
        heartbeat.join();
        delete t;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[%s] error: %s\n", name.c_str(), e.what());
        return 1;
    }
    return 0;
}
