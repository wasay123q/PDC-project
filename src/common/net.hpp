// Minimal TCP messaging for the master/worker programs (Windows sockets).
// Every message on the wire: u32 length (= 1 + payload bytes), u8 type, payload.
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

enum MsgType : uint8_t {
    MSG_HELLO = 1,      // worker -> master: Hello
    MSG_CONFIG = 2,     // master -> worker: Config
    MSG_ASSIGN = 3,     // master -> worker: Assign (compute a row block)
    MSG_DONE = 4,       // worker -> master: Done (block finished)
    MSG_HEARTBEAT = 5,  // worker -> master: no payload
    MSG_SHUTDOWN = 6,   // master -> worker: no payload
    MSG_ASSIGN_REGION = 7,  // master -> worker: region task (see master.cpp send_task)
    MSG_REGION_DONE = 8,    // worker -> master: encoded RegionResult (region.hpp)
    // Re-planning from the rows workers already hold (master --serve):
    MSG_EXTRACT = 9,        // master -> owner of region X: send these kept rows, only these columns
    MSG_ROWS = 10,          // worker -> master: the extracted rows (relayed to the target region's owner)
    MSG_SOLVE = 11,         // master -> owner of region Y: re-plan Y (new point list, rows for moved points)
    MSG_SOLVE_DONE = 12,    // worker -> master: round id + encoded RegionResult
};

#pragma pack(push, 1)
struct Hello  { char name[32]; uint32_t threads; uint32_t mem_mb; };  // mem_mb: memory this worker may use for table rows
struct Config { char flood[16]; uint32_t points; };
struct Assign { uint32_t block, row_begin, row_end; };
struct Done   { uint32_t block, rows; uint64_t checksum, unreachable, settled; double seconds; };
#pragma pack(pop)

struct Message {
    uint8_t type = 0;
    std::vector<uint8_t> payload;
    template <class T> T as() const {
        if (payload.size() != sizeof(T)) throw std::runtime_error("bad payload size");
        T v; std::memcpy(&v, payload.data(), sizeof(T)); return v;
    }
};

inline void net_init() {
    WSADATA d;
    if (WSAStartup(MAKEWORD(2, 2), &d) != 0) throw std::runtime_error("WSAStartup failed");
}

inline bool send_all(SOCKET s, const void* data, size_t n) {
    const char* p = static_cast<const char*>(data);
    while (n > 0) {
        int k = send(s, p, int(n), 0);
        if (k <= 0) return false;
        p += k; n -= size_t(k);
    }
    return true;
}

inline bool recv_all(SOCKET s, void* data, size_t n) {
    char* p = static_cast<char*>(data);
    while (n > 0) {
        int k = recv(s, p, int(n), 0);
        if (k <= 0) return false;              // closed or error
        p += k; n -= size_t(k);
    }
    return true;
}

inline bool send_msg(SOCKET s, uint8_t type, const void* payload = nullptr, uint32_t n = 0) {
    uint8_t head[5];
    uint32_t len = 1 + n;
    std::memcpy(head, &len, 4);
    head[4] = type;
    return send_all(s, head, 5) && (n == 0 || send_all(s, payload, n));
}

template <class T> inline bool send_struct(SOCKET s, uint8_t type, const T& v) {
    return send_msg(s, type, &v, sizeof(T));
}

inline bool recv_msg(SOCKET s, Message& m) {
    uint32_t len = 0;
    if (!recv_all(s, &len, 4) || len == 0 || len > (1u << 30)) return false;
    if (!recv_all(s, &m.type, 1)) return false;
    m.payload.resize(len - 1);
    return len == 1 || recv_all(s, m.payload.data(), len - 1);
}

inline SOCKET listen_on(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) throw std::runtime_error("socket failed");
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = INADDR_ANY;
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || listen(s, 16) != 0)
        throw std::runtime_error("cannot listen on port " + std::to_string(port));
    return s;
}

inline SOCKET connect_to(const std::string& host, uint16_t port) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
        throw std::runtime_error("cannot resolve " + host);
    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    int rc = connect(s, res->ai_addr, int(res->ai_addrlen));
    freeaddrinfo(res);
    if (rc != 0) { closesocket(s); throw std::runtime_error("cannot connect to " + host + ":" + std::to_string(port)); }
    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    return s;
}
