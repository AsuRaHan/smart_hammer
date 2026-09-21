#pragma once

#include "Core/Config.h"
#include "Core/EventBus.h"
#include "Core/SystemManager.h"
#include "Core/WorkingDirectory.h"

#include <chrono>
#include <cstdint>
#include <memory>

namespace Core {

class Application {
public:
    Application();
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

private:
    void Tick(double dt);
    void Render();

private:
    bool m_running     = false;
    bool m_initialized = false;

    double kFixedDt      = 1.0 / 60.0;
    double kMaxFrameTime = 0.25;

    std::chrono::steady_clock::time_point m_startTime{};
    std::uint64_t m_frameCount = 0;

    std::unique_ptr<Config>        m_config;
    EventBus                       m_events;
    std::unique_ptr<SystemManager> m_systems;
    WorkingDirectory               m_workingDir;
};

} // namespace Core
