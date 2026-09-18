#include "Core/Application.h"

#include <iostream>
#include <thread>

namespace Core {

Application::Application()  = default;
Application::~Application() = default;

bool Application::Init()
{
    if (m_initialized) return true;

    std::cout << "[Cere] Init...\n";

    // Здесь позже: загрузка конфигов, открытие портов, ресурсы и т.п.

    m_startTime   = std::chrono::steady_clock::now();
    m_frameCount  = 0;
    m_initialized = true;
    m_running     = true;

    std::cout << "[Cere] Ready. Fixed step = " << kFixedDt << " s\n";
    return true;
}

int Application::Run()
{
    if (!m_initialized) {
        std::cerr << "[Cere] Run() called before Init()\n";
        return 1;
    }

    using clock = std::chrono::steady_clock;

    auto prev       = clock::now();
    double accumulator = 0.0;

    while (m_running) {
        const auto now = clock::now();
        double frameTime = std::chrono::duration<double>(now - prev).count();
        prev = now;

        // Защита от больших пауз (breakpoint, своп и т.п.)
        if (frameTime > kMaxFrameTime) frameTime = kMaxFrameTime;
        accumulator += frameTime;

        // Фиксированный шаг логики — стабильная симуляция независимо от FPS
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

void Application::Tick(double /*dt*/)
{
    // Пока пусто — здесь будет логика realtime-приложения.
    // Пример: опрос ввода/сети, обновление состояния.
}

void Application::Render()
{
    // Заглушка. В реальном приложении — отрисовка/вывод.
    if (m_frameCount % 60 == 0) {
        const auto uptime = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - m_startTime).count();
        std::cout << "[Cere] frame " << m_frameCount
                  << "  uptime " << uptime << " s\n";
    }

    // Не жжём CPU на 100%: спим до следующего кадра.
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void Application::Shutdown()
{
    if (!m_initialized) return;
    std::cout << "[Cere] Shutdown. Frames: " << m_frameCount << "\n";
    m_running     = false;
    m_initialized = false;
}

} // namespace Cere