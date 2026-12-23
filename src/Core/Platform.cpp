#include "Core/Platform.h"

#include <vector>

#if defined(_WIN32)
// #  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#else
#  include <unistd.h>
#  include <climits>       // PATH_MAX
#  include <cerrno>
#endif

namespace Core::Platform {

std::filesystem::path ExecutablePath()
{
#if defined(_WIN32)
    // Буфер растёт, пока не вместит путь. MAX_PATH (260) мал,
    // при длинных путях с префиксом \\?\ лимит до 32767.
    std::wstring buf(512, L'\0');
    for (;;) {
        const DWORD n = ::GetModuleFileNameW(
            nullptr, buf.data(), static_cast<DWORD>(buf.size()));

        if (n == 0) return {};                    // ошибка
        if (n < buf.size()) {                     // влезло
            buf.resize(n);
            break;
        }
        if (buf.size() >= 32768) return {};       // упёрлись в лимит ОС
        buf.resize(buf.size() * 2);
    }
    return std::filesystem::path(buf);

#elif defined(__APPLE__)
    // Сначала узнаём нужный размер, потом читаем.
    uint32_t size = 0;
    ::_NSGetExecutablePath(nullptr, &size);
    std::vector<char> buf(size + 1, '\0');
    if (::_NSGetExecutablePath(buf.data(), &size) != 0) return {};

    // _NSGetExecutablePath может вернуть путь с симлинками —
    // канонизируем мягко (weakly), чтобы не падать, если что-то не резолвится.
    std::error_code ec;
    auto p = std::filesystem::weakly_canonical(buf.data(), ec);
    return ec ? std::filesystem::path(buf.data()) : p;

#else
    // Linux и прочие Unix: /proc/self/exe — симлинк на бинарь.
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return p;

    // Фолбэк, если /proc не смонтирован (например, в контейнере без procfs).
    std::vector<char> buf(PATH_MAX, '\0');
    const ssize_t n = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (n <= 0) return {};
    return std::filesystem::path(std::string(buf.data(), static_cast<std::size_t>(n)));
#endif
}

std::filesystem::path ExecutableDir()
{
    const auto p = ExecutablePath();
    if (p.empty()) return std::filesystem::current_path();
    return p.parent_path().lexically_normal();
}

} // namespace Core::Platform