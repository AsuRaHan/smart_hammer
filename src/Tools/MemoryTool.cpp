#include "Tools/MemoryTool.h"
#include "Tools/ITool.h"

#include "Memory/IMemory.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <ctime>
#include <sstream>
#include <string>

namespace SHam::Systems {

namespace {

const char* kToolName = "memory";

std::string Preview(const std::string& s, std::size_t n) {
    return s.size() <= n ? s : s.substr(0, n) + "...";
}

void DBGEnter(const char* who) {
    SPDLOG_TRACE("[DBG:memory] ENTER {}", who);
}
void DBGText(const char* who, const std::string& t) {
    SPDLOG_TRACE("[DBG:memory] {} text len={} | preview='{}'",
                 who, t.size(), Preview(t, 120));
}
void DBGExit(const char* who, const std::string& res) {
    SPDLOG_TRACE("[DBG:memory] EXIT {} res len={} | preview='{}'",
                 who, res.size(), Preview(res, 120));
}

nlohmann::json error_json(const std::string& msg) {
    nlohmann::json j;
    j["error"] = msg;
    return j;
}

std::string dump_safe(const nlohmann::json& j) {
    return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

// Формат времени для ответа recall.
std::string format_time(std::time_t t) {
    if (t == 0) return {};
    std::tm tm_buf{};
#if defined(_WIN32)
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_buf);
    return buf;
}

} // namespace

std::string MemoryTool::getName() const { return kToolName; }

// ---------------------------------------------------------------------------
// Описание для LLM. Модель читает это перед каждым вызовом — поэтому здесь
// должно быть явно: что делает тул, в каком режиме по умолчанию, как
// переключать режимы и как формулировать text.
// ---------------------------------------------------------------------------
std::string MemoryTool::getDescription() const {
    return
        "Долговременная память агента. Сохраняет короткие заметки (факты, "
        "решения, настройки, TODO, наблюдения) и находит их позже по смыслу "
        "(векторный поиск по эмбеддингам + гибридно по ключевым словам).\n"
        "\n"
        "Два режима — remember (запись) и recall (поиск), плюс режим "
        "удаления forget.\n"
        "Режим по умолчанию — remember. Это главное отличие от rag_search: "
        "memory — про «запомни это и верни позже», rag_search — про «найди в "
        "файлах проекта».\n"
        "\n"
        "=== КОГДА REMEMBER ===\n"
        "  • Пользователь сказал «запомни», «не забудь», «учти на будущее».\n"
        "  • Принято решение, которое пригодится в следующих сессиях.\n"
        "  • Зафиксирована настройка, путь, конфиг, который легко забыть.\n"
        "  • Создан TODO/баг/идея, которые нужно не потерять.\n"
        "Формулируй text как самостоятельную заметку: без местоимений вроде "
        "«это», «тут», «там». Пиши так, чтобы через месяц было понятно без "
        "контекста разговора.\n"
        "\n"
        "=== КОГДА RECALL ===\n"
        "  • Перед действием проверить, не решали ли это раньше.\n"
        "  • Пользователь ссылается на прошлое («как мы тогда…», «что я "
        "говорил про…»).\n"
        "  • Нужен контекст по теме — сначала recall, потом спрашивать.\n"
        "Формулируй text как поисковый запрос: ключевые слова темы, а не "
        "целое предложение.\n"
        "\n"
        "=== КОГДА FORGET (удаление) ===\n"
        "  • Задача/TODO выполнена, баг исправлен, заметка устарела.\n"
        "  • Удаление устаревших, ошибочных или выполненных заметок/TODO.\n"
        "  • По числу id (или по category).\n"
        "Правило: НИКОГДА не угадывай id. Сначала вызови tool в режиме recall "
        "по теме, найди нужную заметку (в выводе у каждой строки есть [id=N]), "
        "затем вызови tool с mode=\"forget\" и id=N.\n"
        "\n"
        "=== ПАРАМЕТРЫ ===\n"
        "  text     (string, обязательно) — заметка для remember или запрос "
        "для recall. Непустая строка. Для remember — до 4096 символов UTF-8.\n"
        "  mode     (string, опционально) — \"remember\", \"recall\" или "
        "\"forget\". Если не задан — remember.\n"
        "  category (string, опционально) — тематическая метка заметки: "
        "todo, bugfix, refactor, hint, feature, general и т.п. При remember "
        "сохраняется вместе с заметкой; при recall — фильтр (искать только "
        "в этой категории). Если не задан при remember — категория "
        "определяется автоматически по тексту.\n"
        "  top_k    (integer, опционально) — сколько заметок вернуть при "
        "recall (1–5, по умолчанию 5). При remember игнорируется.\n"
        "  is_recall (boolean, устаревший) — алиас режима. Используй mode, "
        "а не is_recall.\n"
        "\n"
        "=== ПРИМЕРЫ ===\n"
        "  Запомнить решение:\n"
        "    {\"text\": \"Память агента хранится в data/ltm/memory.bin, "
        "формат — JSON-строки с base64-эмбеддингами.\", "
        "\"category\": \"architecture\"}\n"
        "  Вспомнить по теме:\n"
        "    {\"mode\": \"recall\", \"text\": \"где хранится память агента\"}\n"
        "  Вспомнить только TODO:\n"
        "    {\"mode\": \"recall\", \"text\": \"незакрытые задачи\", "
        "\"category\": \"todo\", \"top_k\": 3}\n"
        "  Удалить заметку по id:\n"
        "    {\"mode\": \"forget\", \"id\": 5}\n"
        "  Удалить все заметки категории:\n"
        "    {\"mode\": \"forget\", \"category\": \"todo\"}\n"
        "\n"
        "=== ЧТО ВОЗВРАЩАЕТ ===\n"
        "  remember → строка «Сохранено: заметка id=N…» или {\"error\": ...}.\n"
        "  recall   → пронумерованный список заметок с score, категорией, датой и "
        "[id=N]. Если ничего не найдено — явно об этом сообщает.\n"
        "  forget   → строка «Удалено: заметка id=N стёрта из памяти.» или "
        "количество удалённых записей. Если id не найден — JSON-ошибка.\n"
        "\n"
        "=== ЕСЛИ НЕ РАБОТАЕТ ===\n"
        "  {\"error\": \"MemorySystem недоступен…\"} — проверь memory.enabled "
        "в config.json и что embedder-сервис запущен. При недоступном "
        "embedder remember сохраняет заметку только для keyword-поиска.";
}

// ---------------------------------------------------------------------------
// JSON Schema параметров.
// ---------------------------------------------------------------------------
nlohmann::json MemoryTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"text", {
                {"type", "string"},
                {"description",
                 "Текст заметки (для remember) или поисковый запрос (для "
                 "recall). Непустая строка. Для remember формулируй как "
                 "самостоятельную заметку без местоимений."}
            }},
            {"mode", {
                {"type", "string"},
                {"enum", nlohmann::json::array({"remember", "recall", "forget"})},
                {"description",
                 "Режим работы. remember — сохранить text в память; recall — "
                 "найти релевантные заметки. По умолчанию remember."}
            }},
            {"category", {
                {"type", "string"},
                {"description",
                 "Тематическая метка: todo, bugfix, refactor, hint, feature, "
                 "general и т.п. При remember сохраняется с заметкой (если не "
                 "задана — определяется автоматически). При recall — фильтр "
                 "по категории."}
            }},
            {"id", {
                {"type", "integer"},
                {"description",
                 "ID заметки для удаления (используется только при mode=\"forget\"). "
                 "Получить id можно через recall: в ответе каждая заметка имеет [id=N]."}
            }},
            {"top_k", {
                {"type", "integer"},
                {"minimum", 1},
                {"maximum", kMaxResults},
                {"default", kMaxResults},
                {"description",
                 "Сколько заметок вернуть при recall (1–" +
                 std::to_string(kMaxResults) + "). При remember игнорируется."}
            }},
            {"is_recall", {
                {"type", "boolean"},
                {"description",
                 "[устаревший] Алиас mode: true = recall, false = remember. "
                 "Используй mode."}
            }}
        }},
        {"required", nlohmann::json::array()}
    };
}

// ---------------------------------------------------------------------------
// execute
// ---------------------------------------------------------------------------
std::string MemoryTool::execute(const nlohmann::json& args) const {
    DBGEnter("execute");
    DBGText("execute", args.value("text", std::string{}));

    if (!m_memory) {
        return dump_safe(error_json(
            "MemorySystem недоступен. Убедитесь, что memory.enabled=true "
            "в config.json и embedder доступен."));
    }

    const std::string text = args.value("text", std::string{});

    // --- Выбор режима -------------------------------------------------------
    // Приоритет: mode > is_recall > remember (дефолт).
    enum class Mode { kRemember, kRecall, kForget };
    Mode mode = Mode::kRemember;
    bool explicit_mode = false;

    if (args.contains("mode") && args["mode"].is_string()) {
        const std::string m = args["mode"].get<std::string>();
        if (m == "remember") { mode = Mode::kRemember; explicit_mode = true; }
        else if (m == "recall") { mode = Mode::kRecall; explicit_mode = true; }
        else if (m == "forget") { mode = Mode::kForget; explicit_mode = true; }
        else {
            return dump_safe(error_json(
                "Неизвестное значение mode='" + m +
                "'. Допустимо: \"remember\", \"recall\" или \"forget\"."));
        }
    } else if (args.contains("is_recall") && args["is_recall"].is_boolean()) {
        mode = args["is_recall"].get<bool>() ? Mode::kRecall : Mode::kRemember;
        explicit_mode = true;
        SPDLOG_DEBUG("[Tool:memory] is_recall указан — используй mode вместо него");
    }

    const bool has_category = args.contains("category")
        && args["category"].is_string()
        && !args["category"].get<std::string>().empty();
    const std::string category = args.value("category", std::string{});

    SPDLOG_INFO("[Tool:memory] dispatch mode={} explicit={} text_len={} "
                "category='{}'",
                mode == Mode::kRecall ? "recall"
                : mode == Mode::kForget ? "forget" : "remember",
                explicit_mode, text.size(), category);

    // --- FORGET (удаление) ---------------------------------------------------
    if (mode == Mode::kForget) {
        // Для forget text не обязателен.
        const int id = args.contains("id") && args["id"].is_number_integer()
            ? args["id"].get<int>() : 0;

        if (id > 0) {
            SPDLOG_INFO("[Tool:memory] forget id={}", id);
            DBGEnter("forget");
            bool ok = m_memory->forget(static_cast<SHam::Memory::MemoryId>(id));
            DBGExit("forget", "ok=" + std::to_string(ok));
            if (ok) {
                return "Удалено: заметка id=" + std::to_string(id)
                    + " стёрта из памяти.";
            }
            return dump_safe(error_json(
                "Заметка id=" + std::to_string(id)
                + " не найдена. Убедитесь, что id верный — получи его через recall."));
        }
        if (has_category) {
            SPDLOG_INFO("[Tool:memory] forget_category='{}'", category);
            const std::size_t removed = m_memory->forget_category(category);
            return "Удалено записей категории '" + category + "': "
                + std::to_string(removed);
        }
        return dump_safe(error_json(
            "Режим forget: укажите либо id (число), либо category."));
    }

    // --- RECALL -------------------------------------------------------------
    if (mode == Mode::kRecall) {
        if (text.empty()) {
            return dump_safe(error_json(
                "Режим recall: требуется непустой текст (поисковый запрос)."));
        }
        int top_k = kMaxResults;
        if (args.contains("top_k") && args["top_k"].is_number_integer()) {
            top_k = args["top_k"].get<int>();
            if (top_k < 1) top_k = 1;
            if (top_k > kMaxResults) top_k = kMaxResults;
        }

        SPDLOG_INFO("[Tool:memory] recall text='{}' category='{}' top_k={}",
                    text, category, top_k);
        DBGEnter("recall");
        auto hits = m_memory->recall(text, top_k,
                                     has_category ? category : std::string{});
        DBGExit("recall", "hits=" + std::to_string(hits.size()));

        std::ostringstream out;
        out << "Память по запросу '" << text << "' (найдено "
            << hits.size() << " заметок):\n\n";

        if (hits.empty()) {
            out << "По запросу ничего не найдено в долговременной памяти.\n"
                << "• Если ты хотел ЗАПОМНИТЬ этот текст — вызови tool в "
                << "режиме remember (mode: \"remember\" или без mode).\n"
                << "• Если это действительно поиск — сформулируй иначе "
                << "(ключевые слова темы вместо целого предложения).";
            return out.str();
        }

        for (std::size_t i = 0; i < hits.size(); ++i) {
            const auto& e = hits[i];
            out << (i + 1) << ". [id=" << e.id << " | score=" << e.score << "] " << e.text << "\n";
            if (!e.category.empty()) {
                out << "    Категория: " << e.category << "\n";
            }
            const auto ts = format_time(e.created_at);
            if (!ts.empty()) {
                out << "    Дата: " << ts << "\n";
            }
            out << "\n";
        }
        return out.str();
    }

    // --- REMEMBER -----------------------------------------------------------
    SPDLOG_INFO("[Tool:memory] remember text='{}' category='{}'",
                text, category);
    DBGEnter("remember");

    // UTF-8-аудит входного текста — чтобы поймать обрыв многобайтового
    // символа здесь, а не глубоко в json::dump.
    std::size_t textBad = 0;
    if (!IsValidUtf8(text, textBad)) {
        SPDLOG_WARN("[Tool:memory] input text NOT utf8 (bad@{} len={}) "
                    "| first160='{}'",
                    textBad, text.size(), Preview(text, 160));
    }

    const auto id = m_memory->remember(text, category);
    DBGExit("remember", "id=" + std::to_string(id));

    if (id == 0) {
        return dump_safe(error_json(
            "Заметка не сохранена. Возможные причины: текст длиннее "
            "max_memory_bytes (4096 символов UTF-8), не удалось записать "
            "файл памяти, или память отключена в конфиге."));
    }

    std::ostringstream ok;
    ok << "Сохранено: заметка id=" << id;
    if (!category.empty()) {
        ok << " в категории '" << category << "'";
    }
    ok << ". Вспомнить можно через recall (mode: \"recall\").";
    return ok.str();
}

} // namespace SHam::Systems