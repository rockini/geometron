#pragma once

// Lettura/scrittura di interi e double in little/big endian da/verso buffer di byte.
// Indipendente dall'endianness della macchina (niente cast di puntatori).

#include <cstdint>
#include <cstring>
#include <vector>

namespace geometron::io {

inline int32_t read_i32_be(const uint8_t* p) {
    return static_cast<int32_t>((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]));
}
inline int32_t read_i32_le(const uint8_t* p) {
    return static_cast<int32_t>((uint32_t(p[3]) << 24) | (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[0]));
}
inline uint16_t read_u16_le(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t read_u32_le(const uint8_t* p) { return static_cast<uint32_t>(read_i32_le(p)); }
inline double read_f64_le(const uint8_t* p) {
    uint64_t u = 0;
    for (int i = 7; i >= 0; --i) u = (u << 8) | p[i];
    double d;
    std::memcpy(&d, &u, sizeof d);
    return d;
}

inline void write_i32_be(uint8_t* p, int32_t v) {
    uint32_t u = static_cast<uint32_t>(v);
    p[0] = uint8_t(u >> 24); p[1] = uint8_t(u >> 16); p[2] = uint8_t(u >> 8); p[3] = uint8_t(u);
}
inline void write_i32_le(uint8_t* p, int32_t v) {
    uint32_t u = static_cast<uint32_t>(v);
    p[0] = uint8_t(u); p[1] = uint8_t(u >> 8); p[2] = uint8_t(u >> 16); p[3] = uint8_t(u >> 24);
}
inline void write_u16_le(uint8_t* p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
inline void write_f64_le(uint8_t* p, double d) {
    uint64_t u;
    std::memcpy(&u, &d, sizeof u);
    for (int i = 0; i < 8; ++i) { p[i] = uint8_t(u); u >>= 8; }
}

// Buffer di scrittura con append tipizzati.
class ByteWriter {
public:
    void i32_be(int32_t v) { size_t o = grow(4); write_i32_be(&buf_[o], v); }
    void i32_le(int32_t v) { size_t o = grow(4); write_i32_le(&buf_[o], v); }
    void f64_le(double v)  { size_t o = grow(8); write_f64_le(&buf_[o], v); }
    void bytes(const void* p, size_t n) { size_t o = grow(n); if (n) std::memcpy(&buf_[o], p, n); }
    std::vector<uint8_t>& data() { return buf_; }
    size_t size() const { return buf_.size(); }

private:
    size_t grow(size_t n) { size_t o = buf_.size(); buf_.resize(o + n); return o; }
    std::vector<uint8_t> buf_;
};

// Lettore con controllo dei limiti: ogni lettura oltre la fine lancia un'eccezione.
class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t size) : p_(data), size_(size) {}
    int32_t i32_le() { need(4); int32_t v = read_i32_le(p_ + pos_); pos_ += 4; return v; }
    int32_t i32_be() { need(4); int32_t v = read_i32_be(p_ + pos_); pos_ += 4; return v; }
    double  f64_le() { need(8); double v = read_f64_le(p_ + pos_); pos_ += 8; return v; }
    void skip(size_t n) { need(n); pos_ += n; }
    size_t remaining() const { return size_ - pos_; }
    size_t pos() const { return pos_; }

private:
    void need(size_t n) const;
    const uint8_t* p_;
    size_t size_;
    size_t pos_ = 0;
};

} // namespace geometron::io
