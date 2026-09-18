#pragma once

#include <chrono>
#include <cstdint>

namespace Core {

class Application {
public:
    Application();
    ~Application();

    // Инициализация ресурсов. false = провал, приложение не стартует.
    bool Init();

    // Главный цикл. Возвращает код выхода.
    int Run();

    // Аккуратное завершение (можно вызвать изнутри цикла).
    void Shutdown();

    // Запрет копирования — приложение в единственном экземпляре.
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

private:
    // Один "тик" логики. Фиксированный шаг.
    void Tick(double dt);

    // Отрисовка / вывод кадра.
    void Render();

private:
    bool m_running = false;
    bool m_initialized = false;

    // Реалтайм: фиксированный шаг логики.
    static constexpr double kFixedDt = 1.0 / 60.0;   // 60 Гц
    static constexpr double kMaxFrameTime = 0.25;    // защита от "спирали смерти"

    std::chrono::steady_clock::time_point m_startTime{};
    std::uint64_t m_frameCount = 0;
};

} // namespace Cere