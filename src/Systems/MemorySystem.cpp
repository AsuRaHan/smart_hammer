#include "Systems/MemorySystem.h"

#include "Rag/LongTermMemory.h"
#include "Core/Log.h"

#include <memory>

namespace SHam::Systems {

MemorySystem::MemorySystem(SHam::LongTermMemory::Config cfg)
    : m_memory(cfg.enabled ? std::make_unique<SHam::LongTermMemory>(cfg) : nullptr)
{
    if (!m_memory) {
        spdlog::info("[MemorySystem] memory.enabled=false — LongTermMemory не создана.");
    } else {
        spdlog::info("[MemorySystem] init (dir={})", cfg.dir);
    }
}

MemorySystem::~MemorySystem() = default;

void MemorySystem::Shutdown()
{
    // unique_ptr уже принадлежит SystemManager (Add<T>), так что ownership
    // берёт на себя дефолтный destructor. Метод оставили пустым — порядок
    // ShutdownAll не влияет на автоматическое освобождение.
}

} // namespace SHam::Systems
