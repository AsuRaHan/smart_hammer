#include "Core/SystemManager.h"

#include <spdlog/spdlog.h>

namespace Core {

SystemManager::SystemManager(Config& config, EventBus& events, WorkingDirectory& workingDirectory)
    : m_config(config), m_events(events), m_workingDir(workingDirectory) {}

SystemManager::~SystemManager() = default;

bool SystemManager::InitAll()
{
    SystemContext ctx{ m_config, m_events, *this, m_workingDir };

    for (auto& sys : m_systems) {
        spdlog::info("[SysMgr] Init '{}'", sys->Name());
        if (!sys->Init(ctx)) {
            spdlog::error("[SysMgr] Init failed for '{}'", sys->Name());
            // Откат: выключаем всё, что успели инициализировать до него.
            for (auto it = m_systems.rbegin(); it != m_systems.rend(); ++it) {
                if (it->get() == sys.get()) break;
                (*it)->Shutdown();
            }
            return false;
        }
    }
    return true;
}

void SystemManager::TickAll(double dt)
{
    for (auto& sys : m_systems) {
        sys->Tick(dt);
    }
}

void SystemManager::ShutdownAll()
{
    for (auto it = m_systems.rbegin(); it != m_systems.rend(); ++it) {
        spdlog::info("[SysMgr] Shutdown '{}'", (*it)->Name());
        (*it)->Shutdown();
    }
}

} // namespace Core