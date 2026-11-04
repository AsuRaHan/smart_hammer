#include "Systems/MemorySystem.h"

#include "Memory/MemoryFacade.h"
#include "Memory/embedding/RemoteEmbeddingProvider.h"
#include "Memory/embedding/NullEmbeddingProvider.h"
#include "Memory/index/HnswIndex.h"
#include "Memory/linker/MemoryLinker.h"
#include "Memory/storage/AppendOnlyStorage.h"
#include "Memory/categorizer/AutoCategorizer.h"
#include "Memory/lifecycle/MemoryLifecycle.h"

#include "Core/Log.h"

#include <memory>

namespace SHam::Systems {

MemorySystem::MemorySystem(SHam::Memory::MemoryConfig cfg)
    : m_memory(cfg.enabled
        ? SHam::Memory::make_memory(cfg)
        : nullptr),
      m_cfg(std::move(cfg))
{
    if (!m_memory) {
        spdlog::info("[MemorySystem] memory.enabled=false — новая подсистема не создана.");
    } else {
        spdlog::info("[MemorySystem] init (dir={})", cfg.dir);
    }
}

MemorySystem::~MemorySystem() = default;

void MemorySystem::Shutdown()
{
    // unique_ptr уже принадлежит SystemManager (Add<T>), так что ownership
    // берёт на себя дефолтный destructor.

    if (m_memory) {
        // Критично: без save() всё, что запомнил агент за сессию, теряется при
        // рестарте. remember()/update()/link() не автосохраняются сами — единственный
        // надёжный момент для записи в файл — остановка системы.
        m_memory->save();
        spdlog::info("[MemorySystem] saved memory -> {}", m_cfg.dir);
    }
}

} // namespace SHam::Systems
