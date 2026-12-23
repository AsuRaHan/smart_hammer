#pragma once

#include "Core/Config.h"
#include "Core/EventBus.h"
#include "Core/SystemManager.h"
#include "Core/WorkingDirectory.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Core {

class Application {
public:
    // args — аргументы командной строки (argv + 1).
    // Пустой вектор = запуск без аргументов (например, из VS).
    explicit Application(std::vector<std::string> args = {});
    ~Application();

    bool Init();
    int  Run();
    void Shutdown();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    // Доступ для систем/плагинов, если нужно.
    Config&         GetConfig()    { return *m_config; }
    EventBus&       Events()       { return m_events; }
    SystemManager&  Systems()      { return *m_systems; }
    WorkingDirectory& WorkingDir() { return m_workingDir; }

    // Сигнальный обработчик OnInterrupt (Application.cpp) — друг класса,
    // поэтому из него можно обращаться к приватному полю m_running.
    friend void OnInterrupt(int);

#ifdef _WIN32
    friend int __stdcall OnConsoleCtrl(unsigned long);
#endif


private:
    void Tick(double dt);
    void Render();

    // Парсит args командной строки.
    // Поддерживает:
    //   - positional-папка:  sh.exe "D:\work\proj"
    //   - явная опция:       sh.exe -wd "D:\work\proj"  /  --working-directory "D:\work\proj"
    // Переустанавливает рабочую директорию процесса, если в аргументах указана папка.
    // Возвращает true, если рабочая директория была изменена из-за CLI.
    bool ParseCommandLine(const std::vector<std::string>& args);

private:
    std::atomic<bool> m_running{false};
    bool m_initialized = false;

    double kFixedDt      = 1.0 / 60.0;
    double kMaxFrameTime = 0.25;

    std::chrono::steady_clock::time_point m_startTime{};
    std::uint64_t m_frameCount = 0;

    std::vector<std::string> m_args;

    std::unique_ptr<Config>        m_config;
    EventBus                       m_events;
    std::unique_ptr<SystemManager> m_systems;
    WorkingDirectory               m_workingDir;
};

} // namespace Core
