#include "Core/Config.h"
#include "Core/Platform.h"

#include <fstream>

namespace Core {

Config::Config(std::filesystem::path path)
    : m_path(std::move(path))
{
    // «Дом» = папка со SHam.exe, независимо от CWD запуска.
    // Используется как база для конфига/чатов/логов/веб-интерфейса.
    m_home = Platform::ExecutableDir();
    spdlog::debug("[Config] Home (exe dir) = {}", m_home.string());

    ApplyDefaults();
}

void Config::ApplyDefaults()
{
    m_data = {
        {"app", {
            {"name",    "Smart Hammer"},
            {"version", "0.1.0"},
            // Рабочая директория агента (относительно «дома»). Пусто = CWD
            // процесса (обычно папка с exe = свой проект).
            {"working_directory", ""}
        }},
        {"log", {
            {"level", "trace"},
            {"file",  "log.txt"}
        }},
        {"realtime", {
            {"tick_hz",      60},
            {"max_frame_ms", 250}
        }},
        {"mcp", {
            {"enabled",    true},
            {"server_url", "http://localhost:5050/sse"}   // URL твоего MCP-сервера
        }},
        {"storage", {
            {"chats_dir", "data/chats"}
        }},
        {"llm", {
            {"enabled",       true},
            {"base_url",      "http://localhost:8080"},  // llm по умолчанию
            {"api_key",       ""},
            {"model",         "Ornith-1.5-9B-Q8_0"},
            {"vision",        true},
            {"timeout_sec",   120},
            {"max_tokens",    262144},
            {"temperature",   0.7},
            {"max_tool_iterations", 1000},
            {"system_prompt", "Ты — Smart Hammer AI-ассистент. Отвечай кратко и по делу. [ВАЖНО] Всегда читай agent.md если его нет напомни пользователю его создать. shell здесь — PowerShell, поэтому && и двойные кавычки в -m не работают. Для сложных цепочек используй ; или одинарные кавычки."}
        }},
        {"core", {
            {"web_search_api_key", ""}
        }},
        {"ws", {
            {"enabled", true},
            {"host",    "0.0.0.0"},
            {"port",    8091},      // отдельный порт от HTTP
            {"path",    "/ws"}      // путь для WebSocket-эндпоинта
        }},
        {"http", {
            {"enabled", true},
            {"host",    "0.0.0.0"},
            {"port",    8090},
            {"root",    "web"}
        }}
    };
}

bool Config::Load()
{
    if (!std::filesystem::exists(m_path)) {
        spdlog::warn("[Config] File not found: {}. Creating with defaults.",
                     m_path.string());
        return Save();
    }

    std::ifstream in(m_path);
    if (!in.is_open()) {
        spdlog::error("[Config] Cannot open {}", m_path.string());
        return false;
    }

    nlohmann::json fileData;
    try {
        in >> fileData;
    } catch (const std::exception& e) {
        spdlog::error("[Config] Parse error in {}: {}", m_path.string(), e.what());
        return false;
    }

    // Файл перекрывает дефолты (RFC 7396 Merge Patch):
    // объекты мержатся рекурсивно, примитивы и массивы заменяются.
    m_data.merge_patch(fileData);

    // Пишем обратно — так в файл попадут новые дефолтные ключи,
    // добавленные в ApplyDefaults() после апдейта приложения.
    if (!Save()) {
        spdlog::warn("[Config] Loaded, but failed to save merged result");
    }

    spdlog::info("[Config] Loaded from {}", m_path.string());
    return true;
}

bool Config::Save() const
{
    if (m_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(m_path.parent_path(), ec);
        if (ec) {
            spdlog::error("[Config] Cannot create dir {}: {}",
                          m_path.parent_path().string(), ec.message());
            return false;
        }
    }

    std::ofstream out(m_path, std::ios::trunc);
    if (!out.is_open()) {
        spdlog::error("[Config] Cannot write {}", m_path.string());
        return false;
    }

    out << m_data.dump(4) << '\n';
    return out.good();
}

bool Config::Has(const std::string& key) const
{
    return Find(key) != nullptr;
}

const nlohmann::json* Config::Find(const std::string& key) const
{
    const nlohmann::json* node = &m_data;
    std::size_t start = 0;

    while (true) {
        const auto dot = key.find('.', start);
        const std::string part = (dot == std::string::npos)
            ? key.substr(start)
            : key.substr(start, dot - start);

        if (!node->is_object() || !node->contains(part)) return nullptr;
        node = &(*node)[part];

        if (dot == std::string::npos) return node;
        start = dot + 1;
    }
}

nlohmann::json& Config::Resolve(const std::string& key)
{
    nlohmann::json* node = &m_data;
    std::size_t start = 0;

    while (true) {
        const auto dot = key.find('.', start);
        const std::string part = (dot == std::string::npos)
            ? key.substr(start)
            : key.substr(start, dot - start);

        // Если текущий узел — не объект (например, кто-то в файле поставил null
        // или скаляр на место промежуточного ключа) — пересоздаём как объект.
        if (!node->is_object()) *node = nlohmann::json::object();

        if (dot == std::string::npos) {
            return (*node)[part];   // создаёт ключ со значением null, если его нет
        }

        if (!node->contains(part) || !(*node)[part].is_object()) {
            (*node)[part] = nlohmann::json::object();
        }
        node = &(*node)[part];
        start = dot + 1;
    }
}

} // namespace Core
