#include "Tools/WebSearchTool.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Systems {

WebSearchTool::WebSearchTool(std::string apiKey)
    : m_apiKey(std::move(apiKey)) {}

std::string WebSearchTool::getName() const {
    return "web_search";
}

std::string WebSearchTool::getDescription() const {
    return
        "Ищет информацию в интернете через поисковую систему (Serper.dev, "
        "\"Google Search API\"). Используй для общих вопросов по программированию, "
        "поиска документации, разбора ошибок или информации, которой нет в кодовой "
        "базе проекта.\n"
        "\n"
        "Параметры:\n"
        "  query: строковый поисковый запрос.\n"
        "\n"
        "Когда использовать:\n"
        "  - Нужно узнать, как работает какой-то API/библиотека из интернета.\n"
        "  - Ищется синтаксис или документация.\n"
        "  - Нужно разобраться с ошибкой, которую не видно в проекте.\n"
        "  - Ищется свежая информация (новости, релизы).\n"
        "\n"
        "Не для этого:\n"
        "  - Чтение файлов/директорий проекта — читай их через read_file, "
        "list_directory, glob_search.\n"
        "  - Поиск репозиториев на GitHub — используй github.\n"
        "\n"
        "Если возвращается {\"error\": ...} — проверь, что web_search_api_key "
        "установлен в config.json (раздел core).";
}

nlohmann::json WebSearchTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"query", {
                {"type", "string"},
                {"description", "Поисковый запрос, который нужно отправить в интернет."}
            }}
        }},
        {"required", {"query"}}
    };
}

namespace {
// Единый хелпер: собирает {"error": "..."} через nlohmann, чтобы кавычки
// и переводы строк в тексте не ломали JSON.
std::string MakeError(const std::string& msg) {
    nlohmann::json j;
    j["error"] = msg;
    return j.dump();
}
} // namespace

std::string WebSearchTool::execute(const nlohmann::json& args) const {
    if (m_apiKey.empty()) {
        const std::string msg =
            "API ключ для веб-поиска не настроен. "
            "Установи core.web_search_api_key в config.json.";
        SPDLOG_ERROR("[Tool:web_search] {}", msg);
        return MakeError(msg);
    }

    if (!args.contains("query") || !args["query"].is_string() ||
        args["query"].get<std::string>().empty()) {
        return MakeError("Отсутствует обязательный аргумент 'query' (непустая строка).");
    }
    std::string query = args["query"].get<std::string>();
    SPDLOG_INFO("[Tool:web_search] Поиск в интернете: '{}'", query);

    // Serper.dev требует HTTPS — httplib сам поднимет TLS.
    httplib::SSLClient cli("google.serper.dev");
    cli.set_connection_timeout(10);
    cli.set_read_timeout(20);

    nlohmann::json body = {
        {"q", query},
        {"num", 5}
    };
    std::string body_str = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

    // ВАЖНО: Content-Type НЕ кладём в headers вручную.
    // cpp-httplib добавляет его сам из параметра content_type в Post(...).
    // Если задать и там, и там — на провод уйдут два заголовка Content-Type,
    // Node/body-parser на стороне Serper их не распарсит, и вернётся
    // 400 {"message":"Missing query parameter"}.
    httplib::Headers headers = {
        {"X-API-KEY", m_apiKey}
    };

    SPDLOG_DEBUG("[Tool:web_search] POST /search body='{}'", body_str);

    auto res = cli.Post("/search", headers, body_str, "application/json");

    if (!res) {
        const std::string error_msg =
            std::string("Ошибка соединения с сервисом веб-поиска: ") +
            httplib::to_string(res.error());
        SPDLOG_ERROR("[Tool:web_search] {}", error_msg);
        return MakeError(error_msg);
    }

    if (res->status != 200) {
        const std::string error_msg =
            "Сервис веб-поиска вернул ошибку. Статус: " +
            std::to_string(res->status) + ". Ответ: " + res->body;
        SPDLOG_ERROR("[Tool:web_search] {}", error_msg);
        return MakeError(error_msg);
    }

    try {
        nlohmann::json response_json = nlohmann::json::parse(res->body);
        std::ostringstream result_ss;
        result_ss << "Результаты веб-поиска по запросу '" << query << "':\n\n";

        if (response_json.contains("organic") &&
            response_json["organic"].is_array()) {
            int count = 0;
            for (const auto& item : response_json["organic"]) {
                if (count >= 5) break;
                result_ss << (count + 1) << ". "
                          << item.value("title", "Без заголовка") << "\n";
                result_ss << "   Ссылка: " << item.value("link", "Нет ссылки") << "\n";
                result_ss << "   Фрагмент: " << item.value("snippet", "Нет описания") << "\n\n";
                ++count;
            }
            if (count == 0) {
                result_ss << "Органические результаты не найдены.";
            }
        } else {
            result_ss << "В ответе API не найдены органические результаты. "
                         "Ответ: " << res->body;
        }
        return result_ss.str();
    } catch (const nlohmann::json::exception& e) {
        const std::string error_msg =
            std::string("Не удалось разобрать JSON-ответ от сервиса веб-поиска: ") +
            e.what();
        SPDLOG_ERROR("[Tool:web_search] {}", error_msg);
        return MakeError(error_msg);
    }
}

} // namespace SHam::Systems