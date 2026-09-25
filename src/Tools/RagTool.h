#pragma once

#include "ITool.h"
#include "Rag/RagSystem.h"

namespace SHam::Systems {

// RAG-поиск по уже загруженному в RagSystem корпусу (файлы + HNSW-индекс).
//
// Агент вызывает этот тул, когда нужно найти фрагменты кода/документации из
// проекта по смыслу, а не по тексту файла. Возвращает топ-N найденных чанков
// с цитатами, источниками и score.
//
// RagSystem* передаётся в конструкторе (как WebSearchTool — apiKey). Это
// позволяет тулу не держать глобального SystemManager и не зависеть от порядка
// регистрации. nullptr означает "RagSystem недоступен" — тул сам это обрабатывает.
class RagTool : public ITool {
public:
    explicit RagTool(RagSystem* rag) : m_rag(rag) {}

    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;

private:
    RagSystem* m_rag = nullptr;

    // Максимум фрагментов в ответе.
    static constexpr int kMaxResults = 5;
};

} // namespace SHam::Systems
