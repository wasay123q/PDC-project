// Simple binary encoding for variable-length messages (region tasks and results).
#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

class Writer {
public:
    std::vector<uint8_t> buf;
    template <class T> void put(const T& v) {
        size_t o = buf.size(); buf.resize(o + sizeof(T)); std::memcpy(buf.data() + o, &v, sizeof(T));
    }
    void put_vec(const std::vector<uint32_t>& v) {
        put(uint32_t(v.size()));
        size_t o = buf.size(); buf.resize(o + v.size() * 4);
        if (!v.empty()) std::memcpy(buf.data() + o, v.data(), v.size() * 4);
    }
};

class Reader {
public:
    Reader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    template <class T> T get() {
        if (pos_ + sizeof(T) > n_) throw std::runtime_error("message too short");
        T v; std::memcpy(&v, p_ + pos_, sizeof(T)); pos_ += sizeof(T); return v;
    }
    std::vector<uint32_t> get_vec() {
        uint32_t k = get<uint32_t>();
        if (pos_ + size_t(k) * 4 > n_) throw std::runtime_error("message too short");
        std::vector<uint32_t> v(k);
        if (k) std::memcpy(v.data(), p_ + pos_, size_t(k) * 4);
        pos_ += size_t(k) * 4;
        return v;
    }
private:
    const uint8_t* p_; size_t n_, pos_ = 0;
};
