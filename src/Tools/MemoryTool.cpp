#include "Tools/MemoryTool.h"
#include "Tools/ITool.h"

#include "Memory/IMemory.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <ctime>
#include <sstream>

namespace SHam::Systems {

// Локальный Preview: LlmClient.cpp держит свою копию в анонимном namespace,
// до которой из других .cpp добраться нельзя. MemoryTool.cpp — единственный
// потребитель Preview вне этих .cpp, поэтому дубликатим здесь.
static std::string Preview(const std::string& s, std::size_t n) {
    return s.size() <= n ? s : s.substr(0, n) + "...";
}

// === DEBUG: отладочный ввод для поиска deadlock'а в памяти ===
static void DBGEnter(const char* who) {
    SPDLOG_TRACE("[DBG:memory] ENTER {}", who);
}
static void DBGText(const char* who, const std::string& t) {
    SPDLOG_TRACE("[DBG:memory] {} text len={} | preview='{}'",
                 who, t.size(), Preview(t, 120));
}
static void DBGExit(const char* who, const std::string& res) {
    SPDLOG_TRACE("[DBG:memory] EXIT {} res len={} | preview='{}'",
                 who, res.size(), Preview(res, 120));
}
// === Конец DEBUG ===

std::string MemoryTool::getName() const { return "memory"; }

std::string MemoryTool::getDescription() const {
    return
        "Долговременная память агента: запоминает короткие заметки и потом "
        "находит их по смыслу (векторный поиск по эмбеддингам + гибридно по "
        "ключевым словам). Для разовых фактов, настроек, наблюдений, которые "
        "нужно вспомнить позже — не для поиска кода в проекте (это rag_search).\n"
        "\n"
        "Параметры:\n"
        "  text: заметка для запоминания (обязательна, не пустая). Ограничение "
        "по размеру (обычно до 4096 символов).\n"
        "  category: опционально — категория заметки (todo, refactor, hint, "
        "general и т.д.). Если не задана — используется default_category.\n"
        "  is_recall: опционально — явный переключатель режима. Если не задан — "
        "по умолчанию recall.\n"
        "\n"
        "Как пользоваться:\n"
        "  - remember: запомнить что-то важное (решение, настройку, TODO, "
        "вывод команды). Явно включить: {\"text\":..., \"is_recall\": false}.\n"
        "  - recall: вспомнить релевантные заметки по запросу (query). Можно "
        "передать category, чтобы искать только по одной категории.\n"
        "\n"
        "Приоритет dispatch (без is_recall):\n"
        "  - category задан  -> recall с фильтром по этой категории;\n"
        "  - category пуст   -> recall (чистый семантический поиск).\n"
        "\n"
        "Когда использовать:\n"
        "  - Нужно запомнить факт или решение и вернуться к нему позже.\n"
        "  - Есть набор связанных заметок, которые стоит пересмотреть.\n"
        "\n"
        "Если память недоступна (LongTermMemory не инициализирована) или ответ "
        "содержит {\"error\": ...} — проверь, что memory.enabled=true в "
        "config.json и embedder доступен.";
}

nlohmann::json MemoryTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"text", {
                {"type", "string"},
                {"description", "Текст заметки для запоминания или запрос для поиска (не пустой)."}
            }},
            {"category", {
                {"type", "string"},
                {"description", "Категория заметки (todo, refactor, hint, general и т.д.). "
                 "Если пустой — используется default_category. При recall без is_recall "
                 "служит как фильтр по категории (только заметки этой категории)."}
            }},
            {"top_k", {
                {"type", "integer"},
                {"description", "Сколько заметок вернуть из поиска (1-" + std::to_string(kMaxResults) + ")."},
                {"default", kMaxResults}
            }}
        }},
        {"required", {"text"}}
    };
}

std::string MemoryTool::execute(const nlohmann::json& args) const {

        DBGEnter("execute");
        DBGText("execute", args.value("text", std::string{}));
        if (!m_memory) {
            nlohmann::json j;
            j["error"] = "MemorySystem недоступен. Убедитесь, что memory.enabled=true "
                         "в config.json и embedder доступен.";
            return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        }

        // TODO(UTF-8): j.dump() здесь по-прежнему в strict mode — при тексте с
        // повреждённым UTF-8 (например, обрывом многобайтового символа, 0xD1 без
        // лидирующего 0xD0) nlohmann/json 3.12 кидает type_error.316
        // ("incomplete UTF-8 string; last byte: 0xD1") из serializer.hpp.
        // Пока маскируем replace-mode в остальном коде (LlmClient/HttpServer/ChatStore
        // уже используют ::replace). Но это скрывает реальный обрыв строки где-то выше:
        // надо найти, где русская строка обрезается на 1 байт, а не только молча её режем.

        const std::string text = args.value("text", std::string{});
        if (text.empty()) {
            nlohmann::json j;
            j["error"] = "Отсутствует обязательный аргумент 'text' (непустая строка).";
            return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        }

        // Определяем, remember или recall.
        //
        // Приоритет:
        //   1) Явный флаг is_recall=true  -> recall (category, если передан, = фильтр).
        //   2) Явный флаг is_recall=false -> remember.
        //   3) Без флага:
        //        - есть category -> recall с фильтром по этой категории;
        //        - category пуст  -> recall (чистый семантический поиск).
        //
        // Раньше: presence category => remember (recall только без категории).
        // Так «recall с категорией» работал как remember — исправляем.
        const bool has_category = args.contains("category")
            && args["category"].is_string()
            && !args["category"].get<std::string>().empty();
        const bool is_recall = args.contains("is_recall")
            ? args["is_recall"].is_boolean() && args["is_recall"].get<bool>()
            : true;  // без флага — всегда recall (с фильтром по category, если задан)

        //DBGEnter("dispatch", is_recall ? "recall" : "remember");
        SPDLOG_INFO("[Tool:memory] dispatch text_len={} recall={} has_category={}",
                    text.size(), is_recall, has_category);

        if (is_recall) {
            int top_k = kMaxResults;
            if (args.contains("top_k") && args["top_k"].is_number_integer()) {
                top_k = args["top_k"].get<int>();
                if (top_k < 1) top_k = 1;
                if (top_k > kMaxResults) top_k = kMaxResults;
            }
            const std::string category = args.value("category", std::string{});
            if (category.empty() && !has_category) {
                SPDLOG_INFO("[Tool:memory] recall no-category text='{}' top_k={}", text, top_k);
            } else {
                SPDLOG_INFO("[Tool:memory] recall category='%s' text='{}' top_k={}",
                            category.c_str(), text, top_k);
            }
            DBGEnter("recall");
            auto hits = m_memory->recall(text, top_k, category);
            DBGExit("recall", "hits=" + std::to_string(hits.size()));

            std::ostringstream out;
            out << "Память по запросу '" << text << "' (найдено " << hits.size()
                << " заметок):\n\n";

            if (hits.empty()) {
                out << "По запросу ничего не найдено в долговременной памяти. "
                    << "Попробуйте сформулировать иначе или проверьте, что заметки "
                    << "были добавлены через remember.";
                return out.str();
            }

            for (size_t i = 0; i < hits.size(); ++i) {
                const auto& e = hits[i];
                out << (i + 1) << ". [score=" << e.score << "] " << e.text << "\n";
                if (!e.category.empty()) {
                    out << "    Категория: " << e.category;
                }
                if (e.created_at != 0) {
                    const char* ts = std::asctime(localtime(&e.created_at));
                    out << "    (" << (ts ? ts : "?") << ")";
                }
                out << "\n\n";
            }

            return out.str();
        }

        const std::string category = args.value("category", std::string{});

        SPDLOG_INFO("[Tool:memory] remember text='{}' category='{}'", text, category);
        DBGEnter("remember");

        // UTF-8-аудит входного текста из ответа LLM: если в нём есть обрыв
        // многобайтового символа — поймём здесь, а не в json::dump.
        std::size_t textBad = 0;
        if (!text.empty() && !IsValidUtf8(text, textBad)) {
            SPDLOG_WARN("[Tool:memory] input text NOT utf8 (bad@{} len={}) | text_first160='{}'",
                        textBad, text.size(), Preview(text, 160));
        }

        const auto id = m_memory->remember(text, category);
        DBGExit("remember", "id=" + std::to_string(id));
        if (id == 0) {
            nlohmann::json j;
            j["error"] = "Заметка не сохранена (слишком длинная или сбой эмбеддинга).";
            return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        }
        return "Сохранено: заметка с id=" + std::to_string(id) + " в категории '" + category + "'. "
            "Вспомнить можно через recall.";
    
}

} // namespace SHam::Systems
