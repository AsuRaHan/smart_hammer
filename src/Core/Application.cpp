#include "Core/Application.h"

#include "Systems/ChatStore.h"
#include "Systems/HttpServer.h"
#include "Systems/WebSocketServer.h"
#include "Systems/AgentSystem.h"
#include "Core/Log.h"

#include <spdlog/spdlog.h>

#include <thread>

namespace Core {

Application::Application()  = default;
Application::~Application() = default;

bool Application::Init()
{
    if (m_initialized) return true;

    // --- Config ---
    // Путь к конфиг-файлу всегда относительно «дома», а не CWD, иначе при
    // смене рабочей директории агента конфиг мог бы исчезнуть.
    m_config = std::make_unique<Config>(m_workingDir.ExeDir() / "config.json");
    if (!m_config->Load()) {
        spdlog::critical("[Core] Config load failed");
        return false;
    }
    spdlog::info("[Core] Home = {}", m_config->Home().string());

    // --- Log level ---
    try {
        const auto level = m_config->Get<std::string>("log.level", "info");
        const auto file  = m_config->Get<std::string>("log.file",  "logs/sham.log");
        Core::Log::Init(file, level);
    } catch (const std::exception& e) {
        spdlog::warn("[Core] Invalid log.level: {}", e.what());
    }

    // --- Рабочая директория агента ---
    // По умолчанию (app.working_directory пуст) рабочая директория = CWD
    // процесса (обычно папка с exe = свой проект). Так агент «видит себя».
    if (!m_workingDir.ApplyFromConfig(m_config->Home())) {
        spdlog::info("[Core] Working directory = CWD = {}",
                     m_workingDir.CurrentDir().string());
    } else {
        spdlog::info("[Core] Working directory = {}", m_workingDir.CurrentDir().string());
    }

    // --- Realtime ---
    const int tickHz = m_config->Get<int>("realtime.tick_hz", 60);
    if (tickHz <= 0) {
        spdlog::error("[Core] Invalid realtime.tick_hz: {}", tickHz);
        return false;
    }
    kFixedDt = 1.0 / tickHz;

    const int maxFrameMs = m_config->Get<int>("realtime.max_frame_ms", 250);
    kMaxFrameTime = maxFrameMs / 1000.0;

    // --- Systems ---
    m_systems = std::make_unique<SystemManager>(*m_config, m_events, m_workingDir);

    m_systems->Add<SHam::Systems::ChatStore>();       // <-- первым
    m_systems->Add<SHam::Systems::HttpServer>();
    m_systems->Add<SHam::Systems::WebSocketServer>();
    m_systems->Add<SHam::Systems::AgentSystem>();
    // Здесь позже будут регистрироваться серверы и другие системы:
    //   m_systems->Add<HttpServer>();
    //   m_systems->Add<WebSocketServer>();

    if (!m_systems->InitAll()) {
        spdlog::critical("[Core] Systems init failed");
        return false;
    }

    m_startTime   = std::chrono::steady_clock::now();
    m_frameCount  = 0;
    m_initialized = true;
    m_running     = true;

    spdlog::info("[Core] Ready. tick_hz={} max_frame_ms={} systems={}",
                 tickHz, maxFrameMs, m_systems->Count());
    return true;
}

int Application::Run()
{
    if (!m_initialized) {
        spdlog::error("[Core] Run() called before Init()");
        return 1;
    }

    using clock = std::chrono::steady_clock;

    auto   prev        = clock::now();
    double accumulator = 0.0;

    while (m_running) {
        const auto now = clock::now();
        double frameTime = std::chrono::duration<double>(now - prev).count();
        prev = now;

        if (frameTime > kMaxFrameTime) frameTime = kMaxFrameTime;
        accumulator += frameTime;

        while (accumulator >= kFixedDt) {
            Tick(kFixedDt);
            accumulator -= kFixedDt;
            if (!m_running) break;
        }

        Render();
        ++m_frameCount;
    }

    Shutdown();
    return 0;
}

void Application::Tick(double dt)
{
    // 1. Сначала разгребаем события — возможно, какое-то из них уже просит
    //    систему выключиться, а мы ещё даже не тикнули.
    m_events.Dispatch();

    // 2. Тикаем системы с фиксированным шагом.
    m_systems->TickAll(dt);
}

void Application::Render()
{
    // if (m_frameCount % 6000 == 0) {
    //     const auto uptime = std::chrono::duration<double>(
    //         std::chrono::steady_clock::now() - m_startTime).count();
    //     spdlog::info("[Core] frame {}  uptime {:.2f} s", m_frameCount, uptime);
    // }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void Application::Shutdown()
{
    if (!m_initialized) return;
    if (m_systems) m_systems->ShutdownAll();
    spdlog::info("[Core] Shutdown. Frames: {}", m_frameCount);
    m_running     = false;
    m_initialized = false;
}

} // namespace Core
