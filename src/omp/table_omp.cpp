// Shared-memory (OpenMP) version of Stage 1: table rows computed by parallel threads.
//
// Usage: table_omp [table_seq options] [--threads T] [--schedule static|dynamic|guided]
//                  [--chunk C] [--count 0|1] [--pad 0|1]
//   --threads T   number of OpenMP threads (default: all hardware threads)
//   --schedule    loop schedule for the rows (default dynamic), --chunk its chunk size (default 1)
//   --count 1     each thread counts every edge it examines in a per-thread counter
//   --pad 0|1     counters packed in one array (0: false sharing) or one per cache line (1)
// The checksum must equal table_seq's for the same flood date, points and rows.
#include <omp.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../common/data.hpp"
#include "../common/dijkstra.hpp"

struct alignas(64) PaddedCounter { uint64_t v = 0; };   // one counter per 64-byte cache line

int main(int argc, char** argv) {
    std::string dir = "data_flood/prepared", flood = "2022-08-27", sched = "dynamic";
    uint32_t K = 5000, R = 0;
    int threads = omp_get_max_threads(), chunk = 1, count = 0, pad = 1;
    bool contracted = false;
    for (int i = 1; i < argc; i += 2) {
        std::string a = argv[i];
        if (a == "--contracted") { contracted = true; --i; continue; }
        if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", a.c_str()); return 1; }
        std::string v = argv[i + 1];
        if (a == "--data") dir = v;
        else if (a == "--flood") flood = v;
        else if (a == "--points") K = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--rows") R = std::strtoul(v.c_str(), nullptr, 10);
        else if (a == "--threads") threads = std::atoi(v.c_str());
        else if (a == "--schedule") sched = v;
        else if (a == "--chunk") chunk = std::atoi(v.c_str());
        else if (a == "--count") count = std::atoi(v.c_str());
        else if (a == "--pad") pad = std::atoi(v.c_str());
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    if (sched == "static") omp_set_schedule(omp_sched_static, chunk);
    else if (sched == "guided") omp_set_schedule(omp_sched_guided, chunk);
    else if (sched == "dynamic") omp_set_schedule(omp_sched_dynamic, chunk);
    else { std::fprintf(stderr, "unknown schedule %s\n", sched.c_str()); return 1; }
    omp_set_num_threads(threads);

    try {
        auto t0 = std::chrono::steady_clock::now();
        Graph g = load_graph(dir + (contracted ? "/graph_" + flood + ".bin" : "/graph.bin"));
        uint32_t closed = (contracted || flood == "none") ? 0 : apply_flood(g, dir + "/flood_" + flood + ".bin");
        Points p = load_points(dir + (contracted ? "/points_" + flood + ".bin" : "/points.bin"), K);
        if (R == 0 || R > p.N) R = p.N;
        Targets t(g, p);
        double t_load = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%sgraph %u nodes, %u edges, %u closed by flood %s; %u points; rows %u; "
                    "threads %d, schedule %s,%d, count %d, pad %d; load %.2f s\n",
                    contracted ? "contracted " : "", g.n, g.m, closed, flood.c_str(), p.N, R,
                    threads, sched.c_str(), chunk, count, pad, t_load);

        std::vector<uint64_t> packed(threads, 0);          // adjacent counters share cache lines
        std::vector<PaddedCounter> padded(threads);
        std::vector<double> busy(threads, 0.0);            // seconds each thread spent on rows
        uint64_t checksum = 0, settled = 0, unreachable = 0;
        auto t1 = std::chrono::steady_clock::now();
#pragma omp parallel reduction(+ : checksum, settled, unreachable)
        {
            int tid = omp_get_thread_num();
            Dijkstra dj(g);                                 // private search state per thread
            std::vector<uint32_t> row(p.N);
            volatile uint64_t* work = !count ? nullptr : pad ? &padded[tid].v : &packed[tid];
            double tb = omp_get_wtime();
#pragma omp for schedule(runtime) nowait
            for (uint32_t i = 0; i < R; ++i) {
                settled += dj.run(p.node[i], t, work);
                dj.row(p, row.data());
                for (uint32_t x : row) unreachable += (x == INF);
                checksum += row_hash(i, row.data(), p.N);
            }
            busy[tid] = omp_get_wtime() - tb;
        }
        double t_rows = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
        double bmin = busy[0], bmax = busy[0];
        for (double b : busy) { bmin = b < bmin ? b : bmin; bmax = b > bmax ? b : bmax; }
        std::printf("rows %u in %.2f s (%.4f s/row); avg settled %.0f nodes; unreachable pairs %.2f%%; "
                    "thread busy min %.2f s max %.2f s\n",
                    R, t_rows, t_rows / R, double(settled) / R, 100.0 * unreachable / (double(R) * p.N), bmin, bmax);
        std::printf("checksum %016llx\n", (unsigned long long)checksum);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
