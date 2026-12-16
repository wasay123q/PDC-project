// Stage 1 master: splits the travel-time table into row blocks, hands them to workers,
// detects failed workers by heartbeat, and reassigns their blocks (recompute-on-failure).
//
// Usage: master [--port P] [--flood DATE] [--points K] [--block B] [--workers W]
//               [--timeout S] [--expect HEX]
//   --workers W   wait until W workers have joined before starting (default 2)
//   --timeout S   seconds without any message before a worker is declared dead (default 3)
//   --expect HEX  checksum of the sequential baseline; printed as MATCH / MISMATCH
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "../common/data.hpp"
#include "../common/net.hpp"

enum class State { PENDING, ASSIGNED, DONE };

struct Block {
    uint32_t begin = 0, end = 0;
    State state = State::PENDING;
    int owner = -1;                   // worker id while ASSIGNED or DONE
    uint64_t checksum = 0, unreachable = 0, settled = 0;
    double seconds = 0;
    int attempts = 0;
};

struct Worker {
    SOCKET sock = INVALID_SOCKET;
    std::string name;
    uint32_t threads = 0;
    bool alive = true, ready = false;
    double last_seen = 0;
    std::set<uint32_t> in_flight;     // ASSIGNED blocks
    std::set<uint32_t> done;          // DONE blocks whose rows this worker holds
    double compute_s = 0;
};

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv) {
    uint16_t port = 5555;
    std::string flood = "2022-08-27", expect;
    uint32_t K = 5000, B = 250, want_workers = 2;
    double timeout = 3.0;
    const uint32_t PREFETCH = 2;      // blocks in flight per worker, so a worker never waits for work
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string a = argv[i], v = argv[i + 1];
        if (a == "--port") port = uint16_t(std::atoi(v.c_str()));
        else if (a == "--flood") flood = v;
        else if (a == "--points") K = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--block") B = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--workers") want_workers = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--timeout") timeout = std::atof(v.c_str());
        else if (a == "--expect") expect = v;
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    try {
        net_init();
        Points pts = load_points("data_flood/prepared/points_" + flood + ".bin", K);
        K = pts.N;
        std::vector<Block> blocks;
        for (uint32_t r = 0; r < K; r += B) { Block b; b.begin = r; b.end = std::min(K, r + B); blocks.push_back(b); }
        std::deque<uint32_t> pending;
        for (uint32_t i = 0; i < blocks.size(); ++i) pending.push_back(i);
        std::printf("[master] flood %s, %u x %u table (%.2f GB), %zu blocks of %u rows; waiting for %u workers on port %u\n",
                    flood.c_str(), K, K, double(K) * K * 4 / 1e9, blocks.size(), B, want_workers, port);
        std::fflush(stdout);

        SOCKET listener = listen_on(port);
        std::vector<Worker> workers;
        bool started = false;
        double t_start = 0;
        uint32_t done_count = 0, reassigned = 0, duplicates = 0;

        auto assign_work = [&](int w) {
            Worker& wk = workers[w];
            while (wk.alive && wk.ready && wk.in_flight.size() < PREFETCH && !pending.empty()) {
                uint32_t b = pending.front(); pending.pop_front();
                Block& bl = blocks[b];
                bl.state = State::ASSIGNED; bl.owner = w; ++bl.attempts;
                wk.in_flight.insert(b);
                Assign a{b, bl.begin, bl.end};
                send_struct(wk.sock, MSG_ASSIGN, a);
            }
        };
        auto declare_dead = [&](int w, const char* why) {
            Worker& wk = workers[w];
            if (!wk.alive) return;
            wk.alive = false;
            closesocket(wk.sock);
            uint32_t lost_run = 0, lost_done = 0;
            for (uint32_t b : wk.in_flight) { blocks[b].state = State::PENDING; blocks[b].owner = -1; pending.push_front(b); ++lost_run; }
            for (uint32_t b : wk.done) {     // its rows were only in its memory: recompute them
                blocks[b].state = State::PENDING; blocks[b].owner = -1; pending.push_back(b); --done_count; ++lost_done;
            }
            reassigned += lost_run + lost_done;
            wk.in_flight.clear(); wk.done.clear();
            std::printf("[master] WORKER %s DEAD (%s): %u blocks back to PENDING (%u in progress, %u finished but lost)\n",
                        wk.name.c_str(), why, lost_run + lost_done, lost_run, lost_done);
            std::fflush(stdout);
            for (int o = 0; o < int(workers.size()); ++o) assign_work(o);
        };

        while (!(started && done_count == blocks.size())) {
            fd_set rd; FD_ZERO(&rd); FD_SET(listener, &rd);
            for (auto& wk : workers) if (wk.alive) FD_SET(wk.sock, &rd);
            timeval tv{0, 250000};
            select(0, &rd, nullptr, nullptr, &tv);
            double t = now_s();

            if (FD_ISSET(listener, &rd)) {                         // new worker connecting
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
                    wk.name = h.name; wk.threads = h.threads; wk.ready = true;
                    Config c{}; std::snprintf(c.flood, sizeof(c.flood), "%s", flood.c_str()); c.points = K;
                    send_struct(wk.sock, MSG_CONFIG, c);
                    std::printf("[master] worker %s joined (%u threads)\n", wk.name.c_str(), wk.threads);
                    std::fflush(stdout);
                    if (started) assign_work(w);
                } else if (m.type == MSG_DONE) {
                    Done d = m.as<Done>();
                    Block& bl = blocks[d.block];
                    wk.in_flight.erase(d.block);
                    if (bl.state == State::ASSIGNED && bl.owner == w) {    // exactly-once
                        bl.state = State::DONE; bl.checksum = d.checksum; bl.unreachable = d.unreachable;
                        bl.settled = d.settled; bl.seconds = d.seconds;
                        wk.done.insert(d.block); wk.compute_s += d.seconds; ++done_count;
                        std::printf("[master] block %3u done by %-12s %.2f s   (%u/%zu)\n",
                                    d.block, wk.name.c_str(), d.seconds, done_count, blocks.size());
                    } else {
                        ++duplicates;
                        std::printf("[master] late duplicate of block %u from %s dropped\n", d.block, wk.name.c_str());
                    }
                    std::fflush(stdout);
                    assign_work(w);
                }
            }
            for (int w = 0; w < int(workers.size()); ++w)       // heartbeat timeout
                if (workers[w].alive && t - workers[w].last_seen > timeout) declare_dead(w, "no heartbeat");

            uint32_t ready = 0;
            for (auto& wk : workers) ready += wk.alive && wk.ready;
            if (!started && ready >= want_workers) {
                started = true; t_start = t;
                std::printf("[master] %u workers ready: starting\n", ready);
                std::fflush(stdout);
                for (int w = 0; w < int(workers.size()); ++w) assign_work(w);
            }
        }
        double wall = now_s() - t_start;

        uint64_t checksum = 0, unreachable = 0;
        for (auto& b : blocks) { checksum += b.checksum; unreachable += b.unreachable; }
        std::printf("\n[master] TABLE COMPLETE in %.2f s: %u rows, unreachable pairs %.2f%%\n",
                    wall, K, 100.0 * unreachable / (double(K) * K));
        std::printf("[master] blocks reassigned after failures: %u, late duplicates dropped: %u\n", reassigned, duplicates);
        for (auto& wk : workers) {
            if (wk.name.empty()) continue;
            uint32_t r = 0; for (uint32_t b : wk.done) r += blocks[b].end - blocks[b].begin;
            std::printf("[master]   %-14s %-5s holds %5u rows (%.0f MB), compute %.1f s, idle/comm %.1f s\n",
                        wk.name.c_str(), wk.alive ? "alive" : "DEAD", r, double(r) * K * 4 / 1e6,
                        wk.compute_s, wk.alive ? wall - wk.compute_s : 0.0);
        }
        char hex[17]; std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)checksum);
        std::printf("[master] checksum %s%s\n", hex,
                    expect.empty() ? "" : (expect == hex ? "  MATCHES sequential baseline" : "  MISMATCH with sequential baseline"));
        for (auto& wk : workers) if (wk.alive) { send_msg(wk.sock, MSG_SHUTDOWN); closesocket(wk.sock); }
        closesocket(listener);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[master] error: %s\n", e.what());
        return 1;
    }
    return 0;
}
