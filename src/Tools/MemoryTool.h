#pragma once

#include "ITool.h"

namespace SHam::Memory {
class IMemory;
}

namespace SHam::Systems {

// Инструмент долговременной памяти агента.
//
// Агент вызывает этот тул, когда нужно запомнить факт/настройку/наблюдение
// разово (чтобы потом вспомнить по смыслу), а не искать код в корпусе проекта.
// Отличается от rag_search: работает с короткими заметками (user memories),
// не с файлами проекта, поддерживает категории и timestamp.
//
// IMemory* передаётся в конструкторе. nullptr означает "память недоступна" — тул
// сам это обрабатывает.
class MemoryTool : public ITool {
public:
    explicit MemoryTool(SHam::Memory::IMemory* memory) : m_memory(memory) {}

    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;

private:
    SHam::Memory::IMemory* m_memory = nullptr;

    // Максимум заметок в ответе recall.
    static constexpr int kMaxResults = 5;
};

} // namespace SHam::Systems
