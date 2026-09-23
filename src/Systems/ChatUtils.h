#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace SHam::Systems::ChatUtils {

struct DataUrl {
    std::string mime;    // "image/png"
    std::string base64;  // payload после запятой, без префикса "base64,"
};

// "data:image/png;base64,AAAA..." -> {mime, base64}.
// nullopt, если это не data-URL или payload пустой.
std::optional<DataUrl> ParseDataUrl(std::string_view dataUrl);

// ISO8601 UTC: "2025-01-31T12:34:56Z".
std::string NowIso();

// <prefix> + 12 hex-символов, например "c3f2a1b09e4d".
std::string GenerateId(std::string_view prefix = "c");

} // namespace SHam::Systems::ChatUtils