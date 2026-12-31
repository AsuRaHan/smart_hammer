#include "Core/SystemManager.h"
#include "Core/Log.h"

#include <spdlog/spdlog.h>

#include <exception>

namespace Core {

SystemManager::SystemManager(Config& config, EventBus& events, WorkingDirectory& workingDirectory)
    : m_config(config), m_events(events), m_workingDir(workingDirectory) {}

SystemManager::~SystemManager() = default;

bool SystemManager::InitAll()
{
    SystemContext ctx{ m_config, m_events, *this, m_workingDir };

    spdlog::info("[TRACE] SystemManager::InitAll() entered");
    for (auto& sys : m_systems) {
        spdlog::info("[TRACE] SysMgr Init '<{}>' begin", sys->Name());
        try {
            if (!sys->Init(ctx)) {
                spdlog::critical("[TRACE] SysMgr Init failed for '{}'", sys->Name());
                // Откат: выключаем всё, что успели инициализировать до него.
                for (auto it = m_systems.rbegin(); it != m_systems.rend(); ++it) {
                    if (it->get() == sys.get()) break;
                    (*it)->Shutdown();
                }
                spdlog::info("[TRACE] SysMgr Init failed for '{}' — rolled back", sys->Name());
                return false;
            }
            spdlog::info("[TRACE] SysMgr Init '<{}>' end", sys->Name());
        } catch (const std::exception& e) {
            spdlog::critical("[TRACE] SysMgr Init '<{}>' threw: {}", sys->Name(), e.what());
            Core::Log::Flush();
            return false;
        } catch (...) {
            spdlog::critical("[TRACE] SysMgr Init '<{}>' threw unknown exception", sys->Name());
            Core::Log::Flush();
            return false;
        }
    }
    spdlog::info("[TRACE] SystemManager::InitAll() exited");
    return true;
}

void SystemManager::TickAll(double dt)
{
    spdlog::info("[TRACE] SystemManager::TickAll() entered dt={:.6f}", dt);
    for (auto& sys : m_systems) {
        try {
            sys->Tick(dt);
        } catch (const std::exception& e) {
            spdlog::critical("[TRACE] SystemManager::TickAll '<{}>' threw: {}", sys->Name(), e.what());
            Core::Log::Flush();
        } catch (...) {
            spdlog::critical("[TRACE] SystemManager::TickAll '<{}>' threw unknown", sys->Name());
            Core::Log::Flush();
        }
    }
    spdlog::info("[TRACE] SystemManager::TickAll() exited");
}

void SystemManager::ShutdownAll()
{
    spdlog::info("[TRACE] SystemManager::ShutdownAll() entered");
    for (auto it = m_systems.rbegin(); it != m_systems.rend(); ++it) {
        const auto& name = (*it)->Name();
        spdlog::info("[TRACE] SysMgr Shutdown '<{}>' begin", name);
        try {
            (*it)->Shutdown();
            spdlog::info("[TRACE] SysMgr Shutdown '<{}>' end", name);
        } catch (const std::exception& e) {
            spdlog::critical("[TRACE] SystemManager::ShutdownAll '<{}>' threw: {}", name, e.what());
            Core::Log::Flush();
        } catch (...) {
            spdlog::critical("[TRACE] SystemManager::ShutdownAll '<{}>' threw unknown", name);
            Core::Log::Flush();
        }
    }
    spdlog::info("[TRACE] SystemManager::ShutdownAll() exited");
}

} // namespace Core