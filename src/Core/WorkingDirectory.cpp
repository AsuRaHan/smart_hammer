#include "Core/WorkingDirectory.h"

#include <nlohmann/json.hpp>

#include <spdlog/spdlog.h>

#include <fstream>

#include <filesystem>

namespace Core {

// Путь в UTF-8. На Windows std::filesystem::path.u8string() даёт UTF-8;
// на POSIX std::filesystem::path уже несёт UTF-8. Универсально.
std::string PathToUtf8(const std::filesystem::path& p)
{
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

namespace {

#if defined(_WIN32)
#include <windows.h>
#include <errhandlingapi.h>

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

bool SetCwd(const std::wstring& path)
{
    return SetCurrentDirectoryW(path.c_str()) != 0;
}

int CwdError()
{
    return static_cast<int>(GetLastError());
}
#else
#include <cerrno>
#include <unistd.h>
// POSIX: пути std::filesystem уже UTF-8, chdir работает с char*.

bool SetCwd(const std::filesystem::path& path)
{
    errno = 0;
    return ::chdir(path.c_str()) == 0;
}

int CwdError()
{
    return errno;
}

std::wstring Utf8ToWide(const std::string& s)
{
    // На POSIX std::filesystem::path уже несёт UTF-8, поэтому достаточно
    // вернуть строку как есть — широкие строки здесь не нужны.
    return {};
}

#endif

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
    // Пустой target = «дом» — сбрасываем CWD в home.
    if (target.empty()) {
        if (!SetCwd(home)) {
            spdlog::error("[WorkingDirectory] Failed to reset CWD to Home: {}", PathToUtf8(home));
            return false;
        }
        spdlog::info("[WorkingDirectory] Set(\"\") — сбросили CWD в Home = {}", PathToUtf8(home));
        return true;
    }

    // 1. Нормализуем путь относительно «дома».
    std::filesystem::path targetPath(target);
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

    // 3. Меняем CWD.
    if (!SetCwd(abs)) {
        spdlog::error("[WorkingDirectory] chdir failed ({}): {}",
                      PathToUtf8(abs), std::system_category().message(CwdError()));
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
