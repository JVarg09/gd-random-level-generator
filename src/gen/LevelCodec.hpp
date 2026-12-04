// Encodes a raw level string the way GD stores it: gzip, then URL-safe base64 ("H4sIA...").
// Uses deflate "stored" blocks (no compression), which every gzip reader accepts, so no zlib dependency is needed.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>

namespace gdgen {

inline uint32_t crc32(std::string const& data) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : data) c = table[(c ^ b) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

inline std::string gzipStored(std::string const& data) {
    std::string out;
    out.reserve(data.size() + data.size() / 65535 * 5 + 32);
    const unsigned char hdr[10] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0x0b };
    out.append(reinterpret_cast<const char*>(hdr), 10);
    size_t pos = 0;
    do {
        size_t n = std::min<size_t>(65535, data.size() - pos);
        bool last = pos + n >= data.size();
        out.push_back(last ? 1 : 0);
        out.push_back(char(n & 0xFF)); out.push_back(char(n >> 8));
        out.push_back(char(~n & 0xFF)); out.push_back(char((~n >> 8) & 0xFF));
        out.append(data, pos, n);
        pos += n;
    } while (pos < data.size());
    uint32_t crc = crc32(data), sz = (uint32_t)data.size();
    for (int i = 0; i < 4; i++) out.push_back(char((crc >> (8 * i)) & 0xFF));
    for (int i = 0; i < 4; i++) out.push_back(char((sz >> (8 * i)) & 0xFF));
    return out;
}

inline std::string base64Url(std::string const& in) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = (uint8_t)in[i] << 16 | (uint8_t)in[i + 1] << 8 | (uint8_t)in[i + 2];
        out += A[v >> 18]; out += A[(v >> 12) & 63]; out += A[(v >> 6) & 63]; out += A[v & 63];
    }
    if (i + 1 == in.size()) {
        uint32_t v = (uint8_t)in[i] << 16;
        out += A[v >> 18]; out += A[(v >> 12) & 63]; out += "==";
    } else if (i + 2 == in.size()) {
        uint32_t v = (uint8_t)in[i] << 16 | (uint8_t)in[i + 1] << 8;
        out += A[v >> 18]; out += A[(v >> 12) & 63]; out += A[(v >> 6) & 63]; out += '=';
    }
    return out;
}

// The form GD keeps in GJGameLevel::m_levelString for local levels.
inline std::string encodeLevelString(std::string const& raw) { return base64Url(gzipStored(raw)); }

} // namespace gdgen
