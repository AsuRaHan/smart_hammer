#pragma once

#include <string_view>

#include "Core/WorkingDirectory.h"

namespace Core {

class Config;
class EventBus;
class SystemManager;

// То, что система получает на Init.
// Позже сюда можно добавить Logger, TaskScheduler и т.п.
struct SystemContext {
    Config&   config;
    EventBus& events;
    SystemManager& systems;
    WorkingDirectory& workingDirectory;
};

class System {
public:
    virtual ~System() = default;

    System(const System&) = delete;
    System& operator=(const System&) = delete;

    // Короткое имя для логов.
    virtual std::string_view Name() const = 0;

    // Инициализация ресурсов. false = провал — приложение не стартует.
    virtual bool Init(SystemContext& /*ctx*/) { return true; }

    // Остановка. Гарантированно вызывается из ShutdownAll().
    virtual void Shutdown() {}

    // Realtime-логика. Вызывается с фиксированным шагом.
    // Не-реалтайм системы могут игнорировать.
    virtual void Tick(double /*dt*/) {}

protected:
    System() = default;
};

} // namespace Core
