#include "Tools/RagTool.h"

#include "Rag/RagSystem.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <sstream>

namespace SHam::Systems {

std::string RagTool::getName() const { return "rag_search"; }

std::string RagTool::getDescription() const {
    return
        "RAG-поиск по корпусу проекта (файлы, которые уже были добавлены через "
        "ingestion). Ищет по смыслу с помощью векторного (HNSW) индекса и "
        "гибридно с ключевыми словами.\n"
        "\n"
        "Параметры:\n"
        "  query: строковый поисковый запрос (обязателен).\n"
        "  top_k: сколько фрагментов вернуть (по умолчанию 5, макс 20).\n"
        "\n"
        "Когда использовать:\n"
        "  - Нужно найти, где в проекте реализована та или иная логика.\n"
        "  - Ищется объяснение поведения кода, который уже есть в проекте.\n"
        "  - Нужно сопоставить вопрос с документацией/комментариями в коде.\n"
        "\n"
        "Не для этого:\n"
        "  - Поиск по интернету или GitHub — используй web_search / github.\n"
        "  - Просмотр содержимого конкретного файла — читай его через read_file.\n"
        "\n"
        "Если индекс пуст (RagSystem не инициализирован) или ответ содержит "
        "{\"error\": ...} — проверь, что rag.enabled=true в config.json и "
        "корпус был проиндексирован (RagSystem::index_directory).";
}

nlohmann::json RagTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"query", {
                {"type", "string"},
                {"description", "Поисковый запрос по смыслу (что найти в коде/документации проекта)."}
            }},
            {"top_k", {
                {"type", "integer"},
                {"description", "Количество фрагментов вернуть (1-20)."},
                {"default", 5}
            }}
        }},
        {"required", {"query"}}
    };
}

std::string RagTool::execute(const nlohmann::json& args) const {
    if (!m_rag) {
        nlohmann::json j;
        j["error"] = "RagSystem недоступен. Убедитесь, что rag.enabled=true в "
                     "config.json и корпус был проиндексирован "
                     "(RagSystem::index_directory).";
        return j.dump();
    }

    if (!args.contains("query") || !args["query"].is_string() ||
        args["query"].get<std::string>().empty()) {
        nlohmann::json j;
        j["error"] = "Отсутствует обязательный аргумент 'query' (непустая строка).";
        return j.dump();
    }
    std::string query = args["query"].get<std::string>();

    int top_k = 5;
    if (args.contains("top_k") && args["top_k"].is_number_integer()) {
        top_k = args["top_k"].get<int>();
        if (top_k < 1) top_k = 1;
        if (top_k > 20) top_k = 20;
    }

    SPDLOG_INFO("[Tool:rag_search] query='{}' top_k={}", query, top_k);

    std::vector<RagSystem::SearchResult> results = m_rag->search(query, top_k, /*with_meta=*/true);

    std::ostringstream out;
    out << "RAG-поиск по корпусу проекта по запросу '" << query << "' (найдено "
        << results.size() << " фрагментов):\n\n";

    if (results.empty()) {
        out << "По запросу ничего не найдено в проиндексированном корпусе. "
            << "Попробуйте сформулировать иначе или проверьте, что файлы "
            << "добавлены в индекс.";
        return out.str();
    }

    for (size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        out << (i + 1) << ". [score=" << r.score << "] " << r.chunk_text << "\n";
        out << "    Источник: " << r.filename;
        if (r.line_start > 0) {
            out << " (строки " << r.line_start << "-" << r.line_end << ")";
        }
        out << "\n\n";
    }

    return out.str();
}

} // namespace SHam::Systems
