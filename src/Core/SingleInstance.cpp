#include "Core/SingleInstance.h"

#include <spdlog/spdlog.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <sys/file.h>
#  include <unistd.h>
#  include <fcntl.h>
#  include <cerrno>
#endif

namespace Core {

// Имя мьютекса/файла зависит от пути к exe (уникально для процесса).
// Windows: "Local\\SmartHamSingleInstance" — именованный мьютекс.
// POSIX: <exe_dir>/.sham.lock — блокировочный файл.

std::string SingleInstanceName()
{
#ifdef _WIN32
    return std::string("Local\\SmartHamSingleInstance");
#else
    const auto exeDir = Platform::ExecutableDir();
    return (exeDir / ".sham.lock").string();
#endif
}

// --- Windows ---
#ifdef _WIN32
static HANDLE g_singleMutex = nullptr;

bool AcquireSingleInstance()
{
    const std::string nameUtf8 = SingleInstanceName();
    // Convert UTF-8 to UTF-16 for Windows API.
    int wlen = ::MultiByteToWideChar(CP_UTF8, 0, nameUtf8.c_str(), -1, nullptr, 0);
    if (wlen <= 0) {
        spdlog::critical("[SingleInstance] MultiByteToWideChar failed");
        return false;
    }
    std::wstring nameW(static_cast<size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, nameUtf8.c_str(), -1, &nameW[0], wlen);
    nameW.pop_back(); // убрать null terminator

    // Сначала пробуем открыть существующий мьютекс.
    // Если succeeds — другой экземпляр уже запущен.
    g_singleMutex = OpenMutexW(SYNCHRONIZE, FALSE, nameW.c_str());
    if (g_singleMutex != nullptr) {
        spdlog::info("[SingleInstance] Another instance is already running (mutex exists): {}", nameUtf8);
        return false;
    }
    // Создаём новый мьютекс с именем.
    g_singleMutex = CreateMutexW(nullptr, FALSE, nameW.c_str());
    if (g_singleMutex == nullptr) {
        spdlog::critical("[SingleInstance] CreateMutex failed, err={}", ::GetLastError());
        return false;
    }
    return true;
}

void ReleaseSingleInstance()
{
    if (g_singleMutex) {
        ::CloseHandle(g_singleMutex);
        g_singleMutex = nullptr;
    }
}
#endif

// --- POSIX ---
#ifndef _WIN32
static int g_singleLockFd = -1;
static std::string g_singleLockPath;

bool AcquireSingleInstance()
{
    const std::string path = SingleInstanceName();
    g_singleLockPath = path;
    // O_EXCL — создаём только если нет. Если файл существует — другой экземпляр.
    g_singleLockFd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (g_singleLockFd < 0) {
        if (errno == EEXIST) {
            spdlog::info("[SingleInstance] Another instance is already running (lock file exists): {}", path);
            return false;
        }
        spdlog::critical("[SingleInstance] open lock file failed: {}", ::strerror(errno));
        return false;
    }
    // Записываем own pid — для диагностики.
    ::dprintf(g_singleLockFd, "%.8lu\n", static_cast<unsigned long>(::getpid()));
    return true;
}

void ReleaseSingleInstance()
{
    if (g_singleLockFd >= 0) {
        ::close(g_singleLockFd);
        g_singleLockFd = -1;
    }
    const std::string path = g_singleLockPath;
    if (!path.empty()) {
        ::unlink(path.c_str());
        g_singleLockPath.clear();
    }
}
#endif

} // namespace Core
