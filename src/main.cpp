#include "Core/Application.h"
#include "Core/Log.h"
#include <spdlog/spdlog.h>

#include <csignal>
#include <functional>
#include <exception>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

// --- Глобальные обработчики падения (требуются для точной диагностики аварийного завершения) ---

// Логируем terminate, текущий поток и что-то о исключении.
static void OnTerminate() {
    try {
        spdlog::info("[TRACE] terminate called. thread_id={}", static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id())));
        if (auto ep = std::current_exception()) {
            spdlog::info("[TRACE] terminate called. exception current=true");
        } else {
            spdlog::info("[TRACE] terminate called. exception current=false");
        }
        Core::Log::Flush();
    } catch (...) {
        // Никогда не позволяем логгеру помешать завершению.
    }
    std::terminate();
}

#ifdef _WIN32
// SetUnhandledExceptionFilter — логирует код исключения, адрес и имя потока/модуля.
static LONG WINAPI OnUnhandledExceptionFilterHandler(EXCEPTION_POINTERS* info) {
    spdlog::info("[TRACE] UnhandledExceptionFilter. thread_id={}", static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id())));
    if (info && info->ExceptionRecord) {
        spdlog::info("[TRACE] UnhandledExceptionFilter. ExceptionCode=0x{:08X}",
                     info->ExceptionRecord->ExceptionCode);
        if (info->ContextRecord) {
            spdlog::info("[TRACE] UnhandledExceptionFilter. Address=0x{:016X}",
                         info->ContextRecord->Rip);
        }
    }
    Core::Log::Flush();
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

int main(int argc, char** argv)
{
    setlocale(LC_ALL, ".UTF8");
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8); // Устанавливаем кодовую страницу для ВВОДА
#endif

    // --- Глобальные обработчики ---
    std::set_terminate(OnTerminate);
#ifdef _WIN32
    SetUnhandledExceptionFilter(OnUnhandledExceptionFilterHandler);
#else
    struct sigaction sa{};
    sa.sa_handler = [](int signum) {
        spdlog::info("[TRACE] signal handler: signum={}", signum);
        spdlog::info("[TRACE] signal handler: thread_id={}", static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id())));
        Core::Log::Flush();
        struct sigaction* old = new struct sigaction;
        *old = sa;
        sigaction(signum, old, nullptr);
        _exit(128 + signum);
    };
    sa.sa_flags = SA_RESTART;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
#endif

    try
    {
        std::vector<std::string> args;
        args.reserve(static_cast<size_t>(argc) - 1);
        for (int i = 1; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }
        spdlog::info("[TRACE] main() entered. argc={}, thread_id={}", argc, static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id())));
        Core::Log::Flush();

        Core::Application app(std::move(args));
        if (!app.Init()) {
            spdlog::critical("Failed to initialize");
            Core::Log::Flush();
            return 1;
        }
        spdlog::info("Smart Hammer started");
        Core::Log::Flush();
        int code = app.Run();
        Core::Log::Flush();
        spdlog::info("[TRACE] main() exiting with code={}", code);
        return code;
    } catch (const std::exception& e) {
        spdlog::critical("Unhandled exception: {}", e.what());
        Core::Log::Flush();
        return 2;
    } catch (...) {
        spdlog::critical("Unhandled unknown exception");
        Core::Log::Flush();
        return 3;
    }
}
