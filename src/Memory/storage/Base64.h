#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Минимальная реализация base64 без внешних зависимостей.
// Используется для сохранения эмбеддингов в JSON-хранилище (вектор float[] не
// сериализуется в строку напрямую, а base64 влезает в json-строку).
namespace SHam::Memory::Base64 {

// Стандартный алфавит.
inline const char kTable[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string encode(const std::vector<std::uint8_t>& in);

std::vector<std::uint8_t> decode(const std::string& in);

// Удобен для float: кодирует по 4 байта (big-endian) на символ base64.
std::string encode_float(const float* data, int n);

std::vector<float> decode_float(const std::string& encoded);

}  // namespace SHam::Memory::Base64
