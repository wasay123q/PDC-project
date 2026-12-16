// Sequential baseline for Stage 1: builds the travel-time table one row at a time.
//
// Usage: table_seq [--data DIR] [--flood DATE|none] [--points K] [--rows R] [--dump FILE]
//   --points K   use the first K points (0 = all)          table is K x K
//   --rows R     compute only the first R rows (for timing; 0 = all K rows)
//   --contracted use graph_<DATE>.bin / points_<DATE>.bin (degree-2 contracted, flood already removed)
//   --dump FILE  also write the computed rows to FILE (uint32, row-major) for verification
// Prints timing, work done and the order-independent table checksum.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../common/data.hpp"
#include "../common/dijkstra.hpp"

int main(int argc, char** argv) {
    std::string dir = "data_flood/prepared", flood = "2022-08-27", dump;
    uint32_t K = 5000, R = 0;
    bool contracted = false;
    for (int i = 1; i < argc; i += 2) {
        std::string a = argv[i];
        if (a == "--contracted") { contracted = true; --i; continue; }
        if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", a.c_str()); return 1; }
        if (a == "--data") dir = argv[i + 1];
        else if (a == "--flood") flood = argv[i + 1];
        else if (a == "--points") K = std::strtoul(argv[i + 1], nullptr, 10);
        else if (a == "--rows") R = std::strtoul(argv[i + 1], nullptr, 10);
        else if (a == "--dump") dump = argv[i + 1];
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    try {
        auto t0 = std::chrono::steady_clock::now();
        Graph g = load_graph(dir + (contracted ? "/graph_" + flood + ".bin" : "/graph.bin"));
        uint32_t closed = (contracted || flood == "none") ? 0 : apply_flood(g, dir + "/flood_" + flood + ".bin");
        Points p = load_points(dir + (contracted ? "/points_" + flood + ".bin" : "/points.bin"), K);
        if (R == 0 || R > p.N) R = p.N;
        Targets t(g, p);
        double t_load = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%sgraph %u nodes, %u edges, %u closed by flood %s; %u points (%u depots); rows %u; load %.2f s\n",
                    contracted ? "contracted " : "", g.n, g.m, closed, flood.c_str(), p.N, p.D, R, t_load);

        FILE* out = dump.empty() ? nullptr : open_or_die(dump, "wb");
        Dijkstra dj(g);
        std::vector<uint32_t> row(p.N);
        uint64_t checksum = 0, settled = 0, unreachable = 0;
        auto t1 = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < R; ++i) {
            settled += dj.run(p.node[i], t);
            dj.row(p, row.data());
            for (uint32_t x : row) unreachable += (x == INF);
            checksum += row_hash(i, row.data(), p.N);
            if (out) std::fwrite(row.data(), 4, p.N, out);
        }
        double t_rows = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
        if (out) std::fclose(out);
        std::printf("rows %u in %.2f s (%.4f s/row); avg settled %.0f nodes; unreachable pairs %.2f%%\n",
                    R, t_rows, t_rows / R, double(settled) / R, 100.0 * unreachable / (double(R) * p.N));
        std::printf("checksum %016llx\n", (unsigned long long)checksum);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
