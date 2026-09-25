#include "Tools/BrowseWebTool.h"
#include <spdlog/spdlog.h>
#include <regex>

// Включаем cpp-httplib (должен быть определен макрос CPPHTTPLIB_OPENSSL_SUPPORT для https)
// #define CPPHTTPLIB_OPENSSL_SUPPORT
#include <httplib.h>

namespace SHam::Systems {

namespace {

// Простейший, но эффективный парсер HTML в текст для ИИ
std::string HtmlToCleanText(const std::string& html) {
    if (html.empty()) return {};

    // 1. Удаляем блоки, которые не несут смысловой нагрузки для ИИ
    std::regex scriptRegex(R"(<script[^>]*>[\s\S]*?<\/script>)", std::regex::icase);
    std::regex styleRegex(R"(<style[^>]*>[\s\S]*?<\/style>)", std::regex::icase);
    std::regex commentsRegex(R"(<!--[\s\S]*?-->)");
    
    std::string clean = std::regex_replace(html, scriptRegex, "");
    clean = std::regex_replace(clean, styleRegex, "");
    clean = std::regex_replace(clean, commentsRegex, "");

    // 2. Форматируем базовые теги для лучшего понимания моделью
    std::regex headersRegex(R"(<h[1-6][^>]*>([\s\S]*?)<\/h[1-6]>)", std::regex::icase);
    clean = std::regex_replace(clean, headersRegex, "\n\n## $1\n");

    std::regex paragraphsRegex(R"(<p[^>]*>([\s\S]*?)<\/p>)", std::regex::icase);
    clean = std::regex_replace(clean, paragraphsRegex, "\n$1\n");

    std::regex brRegex(R"(<br[^>]*>)", std::regex::icase);
    clean = std::regex_replace(clean, brRegex, "\n");

    // 3. Вычищаем все оставшиеся HTML теги
    std::regex allTagsRegex(R"(<[^>]*>)");
    clean = std::regex_replace(clean, allTagsRegex, " ");

    // 4. Декодируем базовые HTML-сущности (Entities)
    clean = std::regex_replace(clean, std::regex("&nbsp;"), " ");
    clean = std::regex_replace(clean, std::regex("&lt;"), "<");
    clean = std::regex_replace(clean, std::regex("&gt;"), ">");
    clean = std::regex_replace(clean, std::regex("&amp;"), "&");
    clean = std::regex_replace(clean, std::regex("&quot;"), "\"");

    // 5. Схлопываем лишние пробелы и пустые строки
    std::regex extraSpaces(R"([ \t]+)");
    clean = std::regex_replace(clean, extraSpaces, " ");
    
    std::regex extraNewlines(R"(\n{3,})");
    clean = std::regex_replace(clean, extraNewlines, "\n\n");

    return clean;
}

// Хелпер для парсинга URL на хост и путь
bool ParseUrl(const std::string& url, std::string& scheme, std::string& host, std::string& path) {
    std::regex urlRegex(R"((http|https):\/\/([^\/\s]+)([^#\s]*))", std::regex::icase);
    std::smatch matches;
    if (std::regex_match(url, matches, urlRegex) && matches.size() >= 4) {
        scheme = matches[1].str();
        host = matches[2].str();
        path = matches[3].str();
        if (path.empty()) path = "/";
        return true;
    }
    return false;
}

} // namespace

std::string BrowseWebTool::getName() const { return "browse_web"; }

std::string BrowseWebTool::getDescription() const {
    return "Загружает веб-страницу по указанному URL, очищает её от HTML-тегов, "
           "скриптов и возвращает чистый текст для чтения.\n"
           "Используй этот инструмент, если пользователю нужно получить актуальную информацию из сети,\n"
           "почитать документацию или изучить содержимое статьи.\n"
           "Инструмент автоматически обрезает слишком длинные тексты.";
}

nlohmann::json BrowseWebTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"url", {
                {"type", "string"},
                {"description", "Полный URL страницы (включая http:// или https://). Пример: \"https://rrdev.ru\""}
            }}
        }},
        {"required", nlohmann::json::array({"url"})}
    };
}

std::string BrowseWebTool::execute(const nlohmann::json& args) const {
    if (!args.is_object() || !args.contains("url") || !args.at("url").is_string()) {
        return "Error: 'url' parameter is required and must be a string.";
    }

    std::string url = args.at("url").get<std::string>();
    std::string scheme, host, path;

    if (!ParseUrl(url, scheme, host, path)) {
        return "Error: Invalid URL format. Make sure it starts with http:// or https://";
    }

    spdlog::info("[BrowseWebTool] Fetching: {}://{}{}", scheme, host, path);

    // Инициализируем клиент (httplib автоматически переключается на SSL, если схема https)
    httplib::Client cli((scheme + "://" + host).c_str());
    
    // Настройки таймаутов (чтобы агент не завис намертво на плохом сайте)
    cli.set_connection_timeout(5, 0); // 5 секунд на коннект
    cli.set_read_timeout(10, 0);      // 10 секунд на чтение

    // Маскируемся под обычный браузер, чтобы сайты не отдавали 403 Forbidden
    httplib::Headers headers = {
        { "User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36" },
        { "Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8" },
        { "Accept-Language", "ru-RU,ru;q=0.9,en-US;q=0.8,en;q=0.7" }
    };

    // Включаем автоматический редирект (301/302), если сайт переезжает (макс 3 прыжка)
    cli.set_follow_location(true);

    try {
        auto res = cli.Get(path.c_str(), headers);

        if (!res) {
            auto err = res.error();
            spdlog::warn("[BrowseWebTool] Connection failed with error code: {}", static_cast<int>(err));
            return "Error: Failed to connect to host. Error code: " + std::to_string(static_cast<int>(err));
        }

        if (res->status != 200) {
            spdlog::warn("[BrowseWebTool] Server returned status code: {}", res->status);
            return "Error: Server returned HTTP status " + std::to_string(res->status);
        }

        // Очищаем полученный HTML от тегов
        std::string cleanText = HtmlToCleanText(res->body);

        // Защита контекста: ограничиваем выдачу (например, 48 КБ) [1]
        constexpr std::size_t kMaxOutputBytes = 48 * 1024;
        bool truncated = false;

        if (cleanText.size() > kMaxOutputBytes) {
            cleanText = cleanText.substr(0, kMaxOutputBytes);
            truncated = true;
        }

        std::string result = "[URL: " + url + "]\n";
        result += "--------------------------------------------------\n";
        result += cleanText;
        
        if (truncated) {
            result += "\n--------------------------------------------------\n";
            result += "[... Output truncated! Page is too long for context. Try to narrow down search if needed. ...]\n";
        }

        spdlog::info("[BrowseWebTool] Successfully read {} bytes", result.size());
        return result;

    } catch (const std::exception& e) {
        spdlog::error("[BrowseWebTool] Exception occurred: {}", e.what());
        return std::string("Error: Internal exception while parsing page: ") + e.what();
    }
}

} // namespace SHam::Systems
