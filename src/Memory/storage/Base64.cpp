#include "Memory/storage/Base64.h"

#include <array>
#include <cstring>
#include <stdexcept>

namespace SHam::Memory::Base64 {

std::string encode(const std::vector<std::uint8_t>& in) {
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        std::uint32_t triple =
            (static_cast<std::uint32_t>(in[i]) << 16) |
            (i + 1 < in.size() ? (static_cast<std::uint32_t>(in[i + 1]) << 8) : 0) |
            (i + 2 < in.size() ? static_cast<std::uint32_t>(in[i + 2]) : 0);
        out.push_back(kTable[(triple >> 18) & 0x3F]);
        out.push_back(kTable[(triple >> 12) & 0x3F]);
        out.push_back(i + 1 < in.size() ? kTable[(triple >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < in.size() ? kTable[triple & 0x3F] : '=');
    }
    return out;
}

std::vector<std::uint8_t> decode(const std::string& in) {
    // Таблица значений символа или -1 (невалидно).
    std::array<int, 256> val{};
    for (int c = 0; c < 256; ++c) val[c] = -1;
    for (int i = 0; i < 64; ++i) val[static_cast<unsigned char>(kTable[i])] = i;
    for (int c = 0; c < 256; ++c)
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ' || c == '\f' || c == '\v')
            val[static_cast<unsigned char>(c)] = 0;  // игнорируем

    std::vector<std::uint8_t> out;
    int buffer = 0;
    int bits = 0;
    for (unsigned char c : in) {
        int v = val[c];
        if (v < 0) continue;  // пропустить '=' и мусор
        buffer = (buffer << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

std::string encode_float(const float* data, int n) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n) * 4);  // resize, не reserve
    for (int i = 0; i < n; ++i) {
        std::memcpy(bytes.data() + i * 4, &data[i], 4);
    }
    return encode(bytes);
}

std::vector<float> decode_float(const std::string& encoded) {
    std::vector<std::uint8_t> bytes = decode(encoded);
    if (bytes.size() % 4 != 0) return {};
    std::vector<float> out(bytes.size() / 4);
    for (size_t i = 0; i < out.size(); ++i) {
        std::memcpy(&out[i], bytes.data() + i * 4, 4);
    }
    return out;
}

}  // namespace SHam::Memory::Base64
