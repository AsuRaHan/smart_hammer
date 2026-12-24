#include "Core/Config.h"
#include "Core/Platform.h"
#include <nlohmann/json.hpp>


#include <fstream>
using json = nlohmann::json;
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

void Config::Reset()
{
    std::lock_guard lk(m_mtx);
    ApplyDefaults();
}

void Config::ApplyDefaults()
{
    std::lock_guard lk(m_mtx);
    m_data = {
        {"app", {
            {"name", "Smart Hammer"},
            {"version", "0.2.0"},
            {"working_directory", ""}
        }},

        {"core", {
            {"web_search_api_key", ""}
        }},

        {"http", {
            {"enabled", true},
            {"host", "0.0.0.0"},
            {"port", 8090},
            {"root", "web"}
        }},

        {"tools", {
            // default_enabled — тулы, включённые по умолчанию. По умолчанию
            // это все локальные тулы (имена строго совпадают с ITool::getName());
            // MCP-тулы в списке отсутствуют, поэтому по умолчанию отключены.
            {"default_enabled", json::array({
                "browse_web",
                "delegate_task",
                "delete_file",
                "edit_file",
                "file_glob_search",
                "get_time",
                "github",
                "search_text",
                "list_dir",
                "memory",
                "read_file",
                "run_command",
                "ssh",
                "repo_map",
                "web_search",
                "write_file"
            })},
            // disabled — жёсткий бан: тулы, которые вообще не регистрируются.
            {"disabled", json::array({})}
        }},

        {"ssh", {
            {"enabled", true},
            {"timeout_sec", 30},
            {"default_key", ""},
            {"servers", json::object({
                {"example-vps", {
                    {"host", "192.168.1.100"},
                    {"port", 22},
                    {"user", "root"},
                    {"password", ""},
                    {"key", ""},
                    {"sudo_password", ""},
                    {"description", "Пример сервера (замените на свои данные)"}
                }}
            })}
        }},

        {"repo_map", {
            {"enabled", true},
            {"max_tokens", 1500}
        }},

        {"llm", {
            {"api_key", ""},
            {"base_url", "http://localhost:8080"},
            {"backend", "openai"},        // openai | anthropic | generic — выбирается в LlmEngineFactory
            {"enabled", true},
            {"max_tokens", 262144},
            {"max_tool_iterations", 1000},
            {"loop_detector_enabled", true},
            {"max_reasoning_chars", 26000},
            {"model", "MiniCPM5-15B-A2.5B"},
            {"system_prompt",
                "Ты — *Smart Hammer* AI-ассистент! Обладающий долговременной памятью tool [memory] используй свою память на свое усмотрение. "
                "- Используй инструмент `[memory]` при выполнении задач:"
                "- **remember** — когда принял важное решение. "
                "- **recall** — перед тем как начать задачу, чтобы не повторять прошлое. "
                "- **forget** — когда задача выполнена, баг исправлен или заметка устарела (сначала сделай recall, чтобы узнать id, затем вызови [memory] с mode=\"forget\" и id). "
                "- Формулируй заметки как самостоятельные факты (без «я», «мы», «тут»). Пиши так, чтобы через месяц было понятно без контекста. "
                "- Память — это не чат. Чат забудется, память — нет. "
                "- Используй память ПРОАКТИВНО, на своё усмотрение: записывай (remember) каждое важное решение, настройку, TODO и баг СРАЗУ, по мере их появления, не дожидаясь команды пользователя. Перед началом любой новой задачи делай recall — чтобы не повторять прошлое и не выдумывать. "
                "**НЕ КОМИТЬ И НЕ ПУШ КОД ПОКА ПОЛЬЗОВАТЕЛЬ САМ ЭТОГО НЕ ПОПРОСИТ.**"
                "- Локальные изменения хранить можно. В репозиторий попадает — только по прямой команде:  «сделай коммит», «закоммить и запуш», «push»."
                "- Для крупных задач например (написание нового класса, рефакторинг, проверка изменений, поиск по многим файлам) используй инструмент **delegate_task** — он запустит субагента в чистом контексте, который сам прочитает/напишет код, воспользуется памятью и вернёт тебе готовый отчёт. Запиши в память описание задачи прежде чем запускать субагента. "
                "- ЗАПРЕЩЕНО удалять и очищать кэш сборки `build`/`CMakeCache.txt` и использовать `--clean-first`, `--fresh` или `clean`. Кода вызиваешь сборку проекта то увеличивай таймаут инструмента до 900 и более. "
                "- Отвечай на Русском языке"
            },
            {"temperature", 0.7},
            {"top_k", 40},
            {"top_p", 0.95},
            {"min_p", 0.05},
            {"repeat_penalty", 1.0},
            {"presence_penalty", 0.0},
            {"frequency_penalty", 0.0},
            {"seed", -1},
            {"repeat_last_n", 64},
            {"timeout_sec", 120},
            {"vision", true},
            {"recent_tool_results_full", 16},
            {"n_ctx", 262144},            // должно совпадать с --ctx-size в llama-server.bat
            {"auth_header", "Authorization"},
            {"auth_prefix", "Bearer "},
            {"safety_margin", 6000}, // запас на неточность оценки,
            {"cache_prompt", true},
            {"id_slot", -1},
            {"context_economy", true},
        }},

        {"log", {
            {"file", "log.txt"},
            {"level", "trace"}
        }},

        {"memory", {
            {"dir", "data/ltm"},
            {"enabled", true},
            {"max_memory_bytes", 4096},
            {"default_category", "general"},
            {"recall_k", 5},
            {"compact_min_records", 200},
            {"compact_ratio", 2.0},
            {"dim", 1536},
            {"embedder", {
                {"mode", "remote"},
                {"base_url", "http://localhost:8080/v1/embeddings"},
                {"api_key", ""},
                {"model", "MiniCPM5-15B-A2.5B"},
                {"timeout_sec", 60}
            }},
            {"hnsw", {
                {"M", 16},
                {"ef_construction", 200},
                {"ef_search", 64}
            }},
            {"hybrid", {
                {"enabled", true},
                {"keyword_weight", 0.30}
            }}
        }},

        {"rag", {
            {"enabled", false},
            {"threshold", 0.35},
            {"embedder", {
                {"mode", "remote"},
                {"base_url", "http://localhost:8080/v1/embeddings"},
                {"api_key", ""},
                {"model", "MiniCPM5-15B-A2.5B"},
                {"timeout_sec", 60},
                {"batch_size", 16}
            }},
            {"index", {
                {"dir", "data/rag"},
                {"top_k", 4},
                {"hnsw", {
                    {"M", 16},
                    {"ef_construction", 200},
                    {"ef_search", 64}
                }},
                {"chunking", {
                    {"chunk_size", 1000},
                    {"chunk_overlap", 150},
                    {"min_chunk_size", 80}
                }},
                {"hybrid", {
                    {"enabled", true},
                    {"keyword_weight", 0.15}
                }},
                {"sources", {
                    {"include_ext", json::array({".cpp", ".h", ".hpp", ".c", ".cc", ".md", ".json", ".bat", ".ps1"})},
                    {"include_globs", json::array({"src/**", "*.md", "*.json", "*.bat"})},
                    {"exclude_globs", json::array({"build/**", "data/**", "third_party/**", "**/*.min.*", "**/.git/**"})},
                    {"max_file_bytes", 1048576}
                }},
                {"incremental", true}
            }}
        }},

        {"mcp", {
            {"enabled", false},
            {"servers", json::array({
                json{
                    {"id", "VisualStudio"},
                    {"url", "http://localhost:5050/sse"}
                },
                json{
                    {"id", "Demo"},
                    {"url", "http://localhost:5060/sse"}
                }
            })}
        }},

        {"realtime", {
            {"max_frame_ms", 250},
            {"tick_hz", 60}
        }},

        {"storage", {
            {"chats_dir", "data/chats"}
        }},

        {"ws", {
            {"enabled", true},
            {"host", "0.0.0.0"},
            {"path", "/ws"},
            {"port", 8091}
        }}
    };

}

bool Config::Load()
{
    std::lock_guard lk(m_mtx);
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
        // Бэкапим битый файл и создаём новый с дефолтами, чтобы приложение
        // могло стартовать вместо полного отказа.
        const std::string backup = m_path.string() + ".broken";
        std::error_code ec;
        std::filesystem::copy_file(m_path, backup,
            std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            spdlog::warn("[Config] Cannot back up broken config to {}: {}",
                         backup, ec.message());
        }
        spdlog::warn("[Config] Restoring defaults from a fresh config file.");
        ApplyDefaults();
        if (!Save()) {
            spdlog::error("[Config] Failed to write fresh config after parse error");
        }
        return true;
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
    std::lock_guard lk(m_mtx);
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
    std::lock_guard lk(m_mtx);
    return Find(key) != nullptr;
}

void Config::MergePatch(const nlohmann::json& patch)
{
    std::lock_guard lk(m_mtx);
    m_data.merge_patch(patch);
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
