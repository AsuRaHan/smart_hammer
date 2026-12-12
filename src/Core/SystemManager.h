#pragma once

#include "Core/System.h"
#include "Core/WorkingDirectory.h"

#include <memory>
#include <type_traits>
#include <vector>

namespace Core {

class Config;
class EventBus;

class SystemManager {
public:
    SystemManager(Config& config, EventBus& events, WorkingDirectory& workingDirectory);
    ~SystemManager();

    // Аксессор к конфигурации процесса.
    Config& GetConfig() { return m_config; }

    SystemManager(const SystemManager&) = delete;
    SystemManager& operator=(const SystemManager&) = delete;

    // Регистрирует систему. Порядок регистрации = порядок Init/Tick,
    // Shutdown вызывается в обратном порядке.
    template<typename T, typename... Args>
    T& Add(Args&&... args)
    {
        static_assert(std::is_base_of_v<System, T>, "T must derive from Core::System");
        auto ptr = std::make_unique<T>(std::forward<Args>(args)...);
        T& ref = *ptr;
        m_systems.push_back(std::move(ptr));
        return ref;
    }

    // Доступ по типу. nullptr, если не зарегистрирована.
    template<typename T>
    T* Get()
    {
        for (auto& s : m_systems) {
            if (auto* p = dynamic_cast<T*>(s.get())) return p;
        }
        return nullptr;
    }

    bool InitAll();
    void TickAll(double dt);
    void ShutdownAll();

    std::size_t Count() const { return m_systems.size(); }

    // Доступ к рабочему директории процесса (не система — через SystemContext
    // взять бы не удалось; системный ctx — локальная переменная в InitAll()).
    WorkingDirectory& WorkingDir() { return m_workingDir; }

private:
    Config&  m_config;
    EventBus& m_events;
    WorkingDirectory& m_workingDir;
    std::vector<std::unique_ptr<System>> m_systems;
};

} // namespace Core
