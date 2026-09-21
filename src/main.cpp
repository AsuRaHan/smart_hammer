#include "Core/Application.h"
#include "Core/Log.h"
#include <spdlog/spdlog.h>
#include <vector>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

int main(int argc, char** argv)
{
    setlocale(LC_ALL, ".UTF8");
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8); // Устанавливаем кодовую страницу для ВВОДА
#endif
    try
    {
        std::vector<std::string> args;
        args.reserve(static_cast<size_t>(argc) - 1);
        for (int i = 1; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }
        Core::Application app(std::move(args));
        if (!app.Init()) {
            spdlog::critical("Failed to initialize");
            Core::Log::Flush();
            return 1;
        }
        spdlog::info("Smart Hammer started");
        int code = app.Run();
        Core::Log::Flush();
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
