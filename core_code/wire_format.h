// core_code/wire_format.h
//
// Little-endian integer serialization into/from Message (std::vector<std::byte>).
// Used by every method that encodes wire messages.
#pragma once
#include "agent.hpp"
#include <cstdint>
#include <string>

inline void w8(Message& buf, uint8_t v) {
    buf.push_back(std::byte(v));
}
inline void w32(Message& buf, uint32_t v) {
    for (int i = 0; i < 4; ++i) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}
inline void w64(Message& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}
inline void wI64(Message& buf, int64_t v) {
    w64(buf, static_cast<uint64_t>(v));
}
inline void wStr(Message& buf, const std::string& s) {
    w32(buf, static_cast<uint32_t>(s.size()));
    for (char c : s) buf.push_back(std::byte(static_cast<uint8_t>(c)));
}
inline void wRaw(Message& buf, const unsigned char* data, size_t n) {
    for (size_t i = 0; i < n; ++i) buf.push_back(std::byte(data[i]));
}

inline uint8_t r8(const Message& buf, size_t& pos) {
    return static_cast<uint8_t>(buf[pos++]);
}
inline uint32_t r32(const Message& buf, size_t& pos) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(buf[pos++]) << (8*i);
    return v;
}
inline uint64_t r64(const Message& buf, size_t& pos) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(buf[pos++]) << (8*i);
    return v;
}
inline int64_t rI64(const Message& buf, size_t& pos) {
    return static_cast<int64_t>(r64(buf, pos));
}
inline std::string rStr(const Message& buf, size_t& pos) {
    uint32_t len = r32(buf, pos);
    std::string s(len, '\0');
    for (uint32_t i = 0; i < len; ++i) s[i] = static_cast<char>(buf[pos++]);
    return s;
}
