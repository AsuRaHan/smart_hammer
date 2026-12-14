#include "Core/WorkingDirectory.h"

#include <nlohmann/json.hpp>

#include <windows.h>
#include <errhandlingapi.h>

#include <spdlog/spdlog.h>

#include <fstream>

#include <codecvt>
#include <locale>

namespace Core {

namespace {

std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        len = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    }
    if (len <= 0) return {};

    std::wstring out(static_cast<std::size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string PathToUtf8(const std::filesystem::path& p)
{
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

} // namespace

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
                std::filesystem::create_directories((home / Utf8ToWide(wd)), ec);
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
    // Пустой target = «дом» — сбрасываем CWD в home.
    if (target.empty()) {
        const std::wstring wHome = home.wstring();
        if (!SetCurrentDirectoryW(wHome.c_str())) {
            spdlog::error("[WorkingDirectory] Failed to reset CWD to Home: {}", PathToUtf8(home));
            return false;
        }
        spdlog::info("[WorkingDirectory] Set(\"\") — сбросили CWD в Home = {}", PathToUtf8(home));
        return true;
    }

    // 1. Конвертируем UTF-8 строку в wstring до создания std::filesystem::path,
    //    чтобы кириллица из target не прошла через системную ANSI-кодировку Windows.
    const std::filesystem::path targetPath(Utf8ToWide(target));
    std::filesystem::path abs = (home / targetPath).lexically_normal();

    // 2. Путь должен существовать и быть директорией.
    std::error_code ec;
    std::filesystem::create_directories(abs, ec);
    if (ec) {
        spdlog::error("[WorkingDirectory] Cannot create dir {}: {}", PathToUtf8(abs), ec.message());
        return false;
    }
    if (!std::filesystem::is_directory(abs, ec)) {
        spdlog::error("[WorkingDirectory] Not a directory: {}", PathToUtf8(abs));
        return false;
    }

    // 3. Меняем CWD напрямую через abs.wstring().
    if (!SetCurrentDirectoryW(abs.wstring().c_str())) {
        const DWORD err = GetLastError();
        spdlog::error("[WorkingDirectory] SetCurrentDirectoryW failed ({}): {}",
                      PathToUtf8(abs), std::system_category().message(static_cast<int>(err)));
        return false;
    }

    spdlog::info("[WorkingDirectory] CWD -> {}", PathToUtf8(abs));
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
    return PathToUtf8(CurrentDir());
}

} // namespace Core
