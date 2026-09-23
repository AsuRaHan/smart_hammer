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

    // Заголовок: "image/png;base64" (или без ";base64").
    std::string_view header = dataUrl.substr(5, comma - 5);
    if (auto semi = header.find(';'); semi != std::string_view::npos)
        out.mime = std::string(header.substr(0, semi));
    else
        out.mime = std::string(header);

    std::string_view payload = dataUrl.substr(comma + 1);
    if (payload.substr(0, 7) == "base64,")      payload.remove_prefix(7);
    else if (payload.substr(0, 6) == "base64")  payload.remove_prefix(6);

    if (payload.empty()) return std::nullopt;

    out.base64 = std::string(payload);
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