#include "Core/WorkingDirectory.h"

#include <nlohmann/json.hpp>

#include <windows.h>
#include <errhandlingapi.h>

#include <spdlog/spdlog.h>

#include <fstream>

#include <codecvt>
#include <locale>

namespace Core {

bool WorkingDirectory::ApplyFromConfig(const std::filesystem::path& home) const
{
    // Путь к конфиг-файлу всегда относительно «дома» (а не CWD), иначе при
    // смене рабочей директории конфиг мог бы исчезнуть.
    std::filesystem::path cfg = home / "config.json";
    if (!std::filesystem::exists(cfg)) return false;

    std::ifstream in(cfg);
    if (!in.is_open()) return false;

    try {
        nlohmann::json j;
        in >> j;
        if (j.contains("app") && j["app"].contains("working_directory")
                && j["app"]["working_directory"].is_string()) {
            const std::string wd = j["app"]["working_directory"].get<std::string>();
            if (!wd.empty()) {
                // Проверяем существование через дом.
                std::error_code ec;
                std::filesystem::create_directories((home / wd), ec);
                if (!ec) return Set(wd, home);
            }
        }
    } catch (const std::exception& e) {
        spdlog::warn("[WorkingDirectory] Failed to parse working_directory: {}", e.what());
    }

    return false;
}

bool WorkingDirectory::Set(const std::string& target,
                           const std::filesystem::path& home) const
{
    if (target.empty()) {
        // Возвращаем CWD как было.
        spdlog::info("[WorkingDirectory] Set(\"\") — оставляем CWD = {}",
                     CurrentDir().string());
        return true;
    }

    // 1. Резолвим относительно «дома» (если путь относительный).
    std::filesystem::path abs = home / target;
    abs = abs.lexically_normal();

    // 2. Путь должен существовать и быть директорией.
    //    Граница безопасности (запрет выхода за пределы cwd) — это задача
    //    файловых инструментов, а не здесь. Здесь мы лишь позволяем переключиться
    //    на любую существующую директорию.
    std::error_code ec;
    std::filesystem::create_directories(abs, ec);
    if (ec) {
        spdlog::error("[WorkingDirectory] Cannot create dir {}: {}", abs.string(), ec.message());
        return false;
    }
    if (!std::filesystem::is_directory(abs, ec)) {
        spdlog::error("[WorkingDirectory] Not a directory: {}", abs.string());
        return false;
    }

    // 4. Меняем CWD процесса (конвертация UTF-8 -> UTF-16).
    std::wstring wpath;
    {
        int len = MultiByteToWideChar(CP_UTF8, 0, abs.string().c_str(), -1, nullptr, 0);
        if (len <= 0) len = MultiByteToWideChar(CP_ACP, 0, abs.string().c_str(), -1, nullptr, 0);
        wpath.resize(static_cast<std::size_t>(len > 0 ? len : 1));
        int written = MultiByteToWideChar(CP_UTF8, 0, abs.string().c_str(), -1, wpath.data(), static_cast<int>(wpath.size()));
        if (written <= 0) written = MultiByteToWideChar(CP_ACP, 0, abs.string().c_str(), -1, wpath.data(), static_cast<int>(wpath.size()));
        (void)written;
    }
    if (!SetCurrentDirectoryW(wpath.c_str())) {
        const DWORD err = GetLastError();
        spdlog::error("[WorkingDirectory] SetCurrentDirectoryW failed ({}): {}",
                      abs.string(), std::system_category().message(static_cast<int>(err)));
        return false;
    }

    spdlog::info("[WorkingDirectory] CWD -> {}", abs.string());
    return true;
}

bool WorkingDirectory::ApplyFromConfigJson(const nlohmann::json& config,
                                           const std::filesystem::path& home) const {
    if (config.contains("app") && config.at("app").contains("working_directory")
        && config.at("app").at("working_directory").is_string()) {
        return Set(config.at("app").at("working_directory").get<std::string>(), home);
    }
    return false;
}

std::string WorkingDirectory::ToUtf8() const
{
    return std::filesystem::path(CurrentDir()).string();
}

} // namespace Core
