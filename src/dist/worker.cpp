// Stage 1 worker: computes row blocks of the travel-time table and keeps them in its own memory.
//
// Usage: worker --master HOST[:PORT] [--name NAME] [--threads T] [--data DIR] [--die-after B]
//   --die-after B  crash on purpose after finishing B blocks (repeatable failure test)
#include <omp.h>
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

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv) {
    std::string master = "127.0.0.1", name, dir = "data_flood/prepared";
    int threads = omp_get_max_threads(), die_after = -1;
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
        Hello h{}; std::snprintf(h.name, sizeof(h.name), "%s", name.c_str()); h.threads = uint32_t(threads);
        send_locked(MSG_HELLO, &h, sizeof(h));
        std::printf("[%s] connected to %s:%u with %d threads\n", name.c_str(), master.c_str(), port, threads);

        std::atomic<bool> running{true};
        std::thread heartbeat([&] {
            while (running) {
                if (!send_locked(MSG_HEARTBEAT, nullptr, 0)) break;
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        });

        Graph g; Points p; Targets* t = nullptr;
        std::map<uint32_t, std::vector<uint32_t>> rows;       // block id -> its rows (owner computes)
        int blocks_done = 0;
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
            } else if (m.type == MSG_SHUTDOWN) {
                std::printf("[%s] shutdown received; held %zu blocks\n", name.c_str(), rows.size());
                break;
            }
        }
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
