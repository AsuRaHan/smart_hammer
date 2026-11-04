#pragma once

#include "Core/Config.h"
#include "Core/System.h"

#include "Memory/MemoryConfig.h"

#include <memory>
#include <string_view>

namespace SHam::Memory {
class IMemory;
}

// Долговременная память агента как отдельная система фреймворка.
// Теперь built on new SHam::Memory subsystem (IMemory / MemoryFacade).
namespace SHam::Systems {

class MemorySystem final : public Core::System {
public:
    explicit MemorySystem(SHam::Memory::MemoryConfig cfg);
    ~MemorySystem() override;

    MemorySystem(const MemorySystem&) = delete;
    MemorySystem& operator=(const MemorySystem&) = delete;

    std::string_view Name() const override { return "memory"; }

    bool Init(Core::SystemContext& /*ctx*/) override { return m_memory != nullptr; }
    void Shutdown() override;

    // Доступ к новой подсистеме памяти. nullptr, если memory.enabled=false.
    SHam::Memory::IMemory* Get() { return m_memory.get(); }

private:
    std::unique_ptr<SHam::Memory::IMemory> m_memory;
    SHam::Memory::MemoryConfig m_cfg;
};

} // namespace SHam::Systems
