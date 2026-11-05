#include "Systems/ChatUtils.h"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <random>
#include <sstream>

namespace SHam::Systems::ChatUtils {

std::optional<DataUrl> ParseDataUrl(std::string_view dataUrl)
{
    if (dataUrl.substr(0, 5) != "data:") return std::nullopt;

    const auto comma = dataUrl.find(',');
    if (comma == std::string_view::npos) return std::nullopt;

    DataUrl out;

    // Заголовок: "image/png;base64" (или без mime). ";base64" обязательный, запятая — тоже.
    std::string_view header = dataUrl.substr(5, comma - 5);
    if (auto semi = header.find(';'); semi != std::string_view::npos)
        out.mime = std::string(header.substr(0, semi));
    else
        out.mime = std::string(header);

    // По спецификации (rfc2397) после ";base64" обязательно запятая.
    // Строгая проверка позиции: "data:<mime>;base64,<payload>" (mime может быть пустым).
    // Проверяем каждый символ позиции, а не "startswith", чтобы мусор вроде
    // "data:image/png;base64XYZ" (без запятой) не пропарсился как base64="XYZ".
    const auto semi = header.find(';');
    if (semi == std::string_view::npos)      return std::nullopt;
    if (header.substr(semi + 1, 6) != "base64") return std::nullopt;
    if (header[semi + 7] != ',')             return std::nullopt;

    out.base64 = std::string(dataUrl.substr(comma + 1));
    if (out.base64.empty()) return std::nullopt;

    return out;
}

std::string NowIso()
{
    const auto now = std::chrono::system_clock::now();
    const auto t   = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string GenerateId(std::string_view prefix)
{
    static thread_local std::mt19937_64 rng{ std::random_device{}() };
    static constexpr char kHex[] = "0123456789abcdef";
    std::string id(prefix);
    id.reserve(prefix.size() + 12);
    for (int i = 0; i < 12; ++i) id += kHex[rng() % 16];
    return id;
}

} // namespace SHam::Systems::ChatUtils