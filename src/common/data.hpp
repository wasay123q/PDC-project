// Loading of the binary files written by src/prep/export_binary.py.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

constexpr uint32_t INF = UINT32_MAX;   // "no road" / "unreachable", in deciseconds

struct Graph {                         // road network in CSR form
    uint32_t n = 0, m = 0;
    std::vector<uint32_t> off;         // n + 1 edge offsets
    std::vector<uint32_t> to;          // m edge targets
    std::vector<uint32_t> w;           // m travel times (deciseconds); INF = closed by flood
};

struct Points {                        // delivery points; depots are points 0..D-1
    uint32_t N = 0, D = 0;
    std::vector<uint32_t> node;        // road junction each point is attached to
    std::vector<uint32_t> pop;         // people living at the point
    std::vector<uint16_t> district;
};

inline FILE* open_or_die(const std::string& path, const char* mode) {
    FILE* f = std::fopen(path.c_str(), mode);
    if (!f) throw std::runtime_error("cannot open " + path);
    return f;
}

template <class T>
inline void read_into(FILE* f, std::vector<T>& v, size_t count, const std::string& what) {
    v.resize(count);
    if (count && std::fread(v.data(), sizeof(T), count, f) != count)
        throw std::runtime_error("short read in " + what);
}

inline void check_magic(FILE* f, const char* magic, const std::string& path) {
    char buf[4];
    if (std::fread(buf, 1, 4, f) != 4 || std::memcmp(buf, magic, 4) != 0)
        throw std::runtime_error(path + ": wrong file type (expected " + std::string(magic, 4) + ")");
}

inline Graph load_graph(const std::string& path) {
    FILE* f = open_or_die(path, "rb");
    check_magic(f, "FGR1", path);
    Graph g;
    uint32_t hdr[2];
    if (std::fread(hdr, 4, 2, f) != 2) throw std::runtime_error("short header in " + path);
    g.n = hdr[0]; g.m = hdr[1];
    read_into(f, g.off, g.n + 1, path);
    read_into(f, g.to, g.m, path);
    read_into(f, g.w, g.m, path);
    std::fclose(f);
    return g;
}

// Closes (sets to INF) every edge flooded on the given date. Returns the number closed.
inline uint32_t apply_flood(Graph& g, const std::string& path) {
    FILE* f = open_or_die(path, "rb");
    check_magic(f, "FFL1", path);
    uint32_t m = 0;
    if (std::fread(&m, 4, 1, f) != 1 || m != g.m) throw std::runtime_error(path + " does not match graph");
    std::vector<uint8_t> closed;
    read_into(f, closed, m, path);
    std::fclose(f);
    uint32_t count = 0;
    for (uint32_t e = 0; e < m; ++e)
        if (closed[e]) { g.w[e] = INF; ++count; }
    return count;
}

// Loads the first `limit` points (0 = all). Depots are always included.
inline Points load_points(const std::string& path, uint32_t limit = 0) {
    FILE* f = open_or_die(path, "rb");
    check_magic(f, "FPT1", path);
    uint32_t hdr[2];
    if (std::fread(hdr, 4, 2, f) != 2) throw std::runtime_error("short header in " + path);
    uint32_t N = hdr[0], D = hdr[1];
    std::vector<uint32_t> node, pop;
    std::vector<uint16_t> district;
    read_into(f, node, N, path);
    read_into(f, pop, N, path);
    read_into(f, district, N, path);
    std::fclose(f);
    Points p;
    p.N = (limit && limit < N) ? limit : N;
    p.D = D < p.N ? D : p.N;
    p.node.assign(node.begin(), node.begin() + p.N);
    p.pop.assign(pop.begin(), pop.begin() + p.N);
    p.district.assign(district.begin(), district.begin() + p.N);
    return p;
}
