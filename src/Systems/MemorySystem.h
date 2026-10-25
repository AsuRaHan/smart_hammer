#pragma once

#include "Core/Config.h"
#include "Core/System.h"

// Нужен полный тип LongTermMemory для unique_ptr и Get().
#include "Rag/LongTermMemory.h"

#include <memory>
#include <string_view>

// Долговременная память агента (LongTermMemory) как отдельная система фреймворка.
//
// Независима от RagSystem: не читает файлы проекта, не парсит код, не чанкует.
// Это самостоятельный компонент — короткие заметки с timestamp, категориями и
// автокомпактификацией. Хранение — свой файл data/ltm/memory.bin, свой HNSW.
//
// Обёртка-система существует для того, чтобы:
//   - гарантировать гарантированное освобождение (Shutdown → ~LongTermMemory());
//   - быть регистрируемой/нерегистрируемой вместе с RAG (memory.enabled).
//
// Конфиг передается в конструкторе (как RagSystem — RagConfig), а не строится в
// Init: SystemManager::Add<T>(args...) сам создаёт инстанс и вызывает Init.
namespace SHam::Systems {

class MemorySystem final : public Core::System {
public:
    explicit MemorySystem(SHam::LongTermMemory::Config cfg);
    ~MemorySystem() override;

    MemorySystem(const MemorySystem&) = delete;
    MemorySystem& operator=(const MemorySystem&) = delete;

    std::string_view Name() const override { return "memory"; }

    bool Init(Core::SystemContext& /*ctx*/) override { return m_memory != nullptr; }
    void Shutdown() override;

    // Доступ к underlying-памяти (для тулов агента). nullptr, если memory.enabled=false.
    SHam::LongTermMemory* Get() { return m_memory.get(); }

private:
    // unique_ptr — LongTermMemory не-копируемый (unique_ptr + mutex), как и всё
    // остальное в проекте. nullptr, если memory.enabled=false.
    std::unique_ptr<SHam::LongTermMemory> m_memory;
};

} // namespace SHam::Systems
