#include "Tools/GitHubTool.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Systems {

namespace {

// ============================================================================
// Утилиты
// ============================================================================

// GitHub API требует User-Agent, иначе 403.
constexpr const char* kUserAgent = "SHam/1.0";

// API-версия — фиксируем, чтобы поведение не менялось.
constexpr const char* kApiVersion = "2022-11-28";

// Лимиты ответа.
constexpr std::size_t kMaxFileBytes  = 64 * 1024;
constexpr int         kMaxDirEntries = 200;
constexpr int         kMaxSearchHits = 10;

// URL-кодирование (для search q=).
std::string UrlEncode(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out.append(buf);
        }
    }
    return out;
}

// Санитизация: невалидный UTF-8 → '?'. Без неё dump() бросает на ответе.
std::string SanitizeUtf8(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    std::size_t i = 0, n = in.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        std::size_t len = 0;
        if      (c < 0x80)              len = 1;
        else if ((c & 0xE0) == 0xC0)    len = 2;
        else if ((c & 0xF0) == 0xE0)    len = 3;
        else if ((c & 0xF8) == 0xF0)    len = 4;
        else { out.push_back('?'); ++i; continue; }

        if (i + len > n) { out.push_back('?'); ++i; continue; }
        bool ok = true;
        for (std::size_t k = 1; k < len; ++k)
            if ((static_cast<unsigned char>(in[i + k]) & 0xC0) != 0x80) { ok = false; break; }
        if (!ok) { out.push_back('?'); ++i; continue; }
        out.append(in, i, len);
        i += len;
    }
    return out;
}

// Человеческий размер.
std::string HumanSize(std::size_t bytes) {
    char buf[32];
    if (bytes < 1024)        std::snprintf(buf, sizeof(buf), "%zu B", bytes);
    else if (bytes < 1024 * 1024) std::snprintf(buf, sizeof(buf), "%.1f KB", bytes / 1024.0);
    else                     std::snprintf(buf, sizeof(buf), "%.1f MB", bytes / (1024.0 * 1024.0));
    return buf;
}

// Разбор ответа: возвращает true если ок, иначе заполняет err текстом.
bool ParseHttp(const httplib::Result& res, const std::string& ctx, std::string& err) {
    if (!res) {
        err = "Error: сеть недоступна (" + ctx + "): " + httplib::to_string(res.error());
        return false;
    }
    if (res->status == 200) return true;

    if (res->status == 404) { err = "Error: не найдено (" + ctx + ")"; return false; }
    if (res->status == 401) { err = "Error: неверный github.token"; return false; }
    if (res->status == 403) {
        // Может быть rate limit
        const std::string remaining = res->get_header_value("X-RateLimit-Remaining");
        if (remaining == "0") {
            const std::string reset = res->get_header_value("X-RateLimit-Reset");
            err = "Error: rate limit GitHub исчерпан (reset at " + reset + "). "
                  "Установи github.token в config.json (5000 req/h вместо 60).";
        } else {
            err = "Error: GitHub вернул 403 (" + ctx + ")";
        }
        return false;
    }
    err = "Error: HTTP " + std::to_string(res->status) + " (" + ctx + "): "
        + res->body.substr(0, 200);
    return false;
}

} // namespace

// ============================================================================
// Конструктор / метаданные
// ============================================================================

GitHubTool::GitHubTool(std::string token, std::string baseUrl)
    : m_token(std::move(token)), m_baseUrl(std::move(baseUrl))
{
    // Если base_url пустой — берём публичный GitHub.
    if (m_baseUrl.empty()) m_baseUrl = "https://api.github.com";
}

std::string GitHubTool::getName() const { return "github"; }

std::string GitHubTool::getDescription() const {
    return
        "Read-only доступ к GitHub REST API. Ищет репозитории, читает README "
        "и исходники чужих проектов, чтобы не выдумывать API по памяти.\n"
        "\n"
        "Действия (параметр 'action'):\n"
        "  repo_info    — описание репо: звёзды, язык, лицензия, default branch\n"
        "  list_dir     — содержимое директории в репо\n"
        "  read_file    — прочитать файл (README.md, исходник, docs/*.md)\n"
        "  search_repos — найти библиотеку/проект по ключевым словам\n"
        "\n"
        "Когда использовать:\n"
        "  - Нужна библиотека — search_repos (\"c++ http client\", \"json parser\").\n"
        "  - Знакомишься с репо — repo_info, потом read_file \"README.md\".\n"
        "  - Нужен пример использования API чужой библиотеки — list_dir + read_file.\n"
        "  - Пользователь дал URL github.com/owner/repo — сразу repo_info.\n"
        "\n"
        "Только чтение. Изменять репозитории, создавать issues/PR нельзя.\n"
        "\n"
        "Параметры:\n"
        "  action: \"repo_info\" | \"list_dir\" | \"read_file\" | \"search_repos\"\n"
        "  owner, repo: имя репозитория (для repo_info/list_dir/read_file)\n"
        "  path: путь внутри репо для list_dir/read_file (пусто = корень)\n"
        "  ref: ветка/тег/коммит (по умолчанию default branch)\n"
        "  query: строка поиска для search_repos\n"
        "  sort: \"stars\" | \"updated\" (для search_repos, по умолчанию stars)";
}

nlohmann::json GitHubTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"action", {
                {"type", "string"},
                {"description", "repo_info | list_dir | read_file | search_repos"},
                {"enum", {"repo_info", "list_dir", "read_file", "search_repos"}}
            }},
            {"owner", {
                {"type", "string"},
                {"description", "Владелец репо (пользователь/организация). Пример: \"nlohmann\"."}
            }},
            {"repo", {
                {"type", "string"},
                {"description", "Имя репозитория. Пример: \"json\"."}
            }},
            {"path", {
                {"type", "string"},
                {"description", "Путь внутри репо для list_dir/read_file. "
                                "Пусто или \".\" = корень. Пример: \"include/nlohmann\"."}
            }},
            {"ref", {
                {"type", "string"},
                {"description", "Ветка, тег или commit SHA. По умолчанию — default branch репо. "
                                "Пример: \"v3.11.3\" или \"develop\"."}
            }},
            {"query", {
                {"type", "string"},
                {"description", "Поисковая строка для search_repos. Пример: \"c++ http client\"."}
            }},
            {"sort", {
                {"type", "string"},
                {"description", "Сортировка search_repos: \"stars\" (по умолчанию) или \"updated\"."},
                {"enum", {"stars", "updated"}}
            }}
        }},
        {"required", nlohmann::json::array({"action"})}
    };
}

// ============================================================================
// execute
// ============================================================================

std::string GitHubTool::execute(const nlohmann::json& args) const {
    if (!args.is_object())
        return "Error: arguments must be an object";

    const std::string action = args.value("action", "");
    if (action.empty())
        return "Error: 'action' is required";

    // --- HTTP-клиент ---
    httplib::Client cli(m_baseUrl);
    cli.set_connection_timeout(10, 0);
    cli.set_read_timeout(30, 0);
    cli.set_follow_location(true);

    httplib::Headers headers = {
        {"User-Agent",           kUserAgent},
        {"X-GitHub-Api-Version", kApiVersion},
        {"Accept",               "application/vnd.github+json"}
    };
    if (!m_token.empty())
        headers.emplace("Authorization", "Bearer " + m_token);

    // Логируем остаток rate limit после каждого запроса.
    auto logRate = [&](const httplib::Result& res) {
        if (!res) return;
        const std::string rem = res->get_header_value("X-RateLimit-Remaining");
        if (!rem.empty())
            spdlog::debug("[GitHubTool] rate limit remaining: {}", rem);
    };

    // ========================================================================
    // search_repos
    // ========================================================================
    if (action == "search_repos") {
        const std::string query = args.value("query", "");
        if (query.empty())
            return "Error: 'query' is required for search_repos";

        std::string sort = args.value("sort", "stars");
        if (sort != "stars" && sort != "updated") sort = "stars";

        const std::string url = "/search/repositories?q=" + UrlEncode(query)
                              + "&sort=" + sort + "&order=desc&per_page="
                              + std::to_string(kMaxSearchHits);

        auto res = cli.Get(url.c_str(), headers);
        logRate(res);
        std::string err;
        if (!ParseHttp(res, "search_repos", err)) return err;

        nlohmann::json j;
        try { j = nlohmann::json::parse(res->body); }
        catch (const std::exception& e) {
            return std::string("Error: не удалось распарсить ответ: ") + e.what();
        }

        const auto& items = j.value("items", nlohmann::json::array());
        if (items.empty()) return "Не найдено: " + query;

        std::string out = "Top " + std::to_string(items.size())
                        + " repos for \"" + query + "\" (sort=" + sort + "):\n";
        int i = 1;
        for (const auto& it : items) {
            const std::string full     = it.value("full_name", "?");
            const int         stars    = it.value("stargazers_count", 0);
            const std::string lang     = it.value("language", "?");
            const std::string desc     = it.value("description", "");
            const std::string html_url = it.value("html_url", "");

            char buf[64];
            std::snprintf(buf, sizeof(buf), "%2d. %-40s ★%-6d %s",
                          i++, full.c_str(), stars, lang.c_str());
            out += buf;
            if (!desc.empty()) { out += " — "; out += desc; }
            out += "\n    ";
            out += html_url;
            out += "\n";
        }
        return out;
    }

    // ========================================================================
    // Все остальные действия требуют owner + repo
    // ========================================================================
    const std::string owner = args.value("owner", "");
    const std::string repo  = args.value("repo", "");
    if (owner.empty() || repo.empty())
        return "Error: 'owner' and 'repo' are required";

    const std::string base = "/repos/" + owner + "/" + repo;
    const std::string ref  = args.value("ref", "");

    // ========================================================================
    // repo_info
    // ========================================================================
    if (action == "repo_info") {
        auto res = cli.Get(base.c_str(), headers);
        logRate(res);
        std::string err;
        if (!ParseHttp(res, owner + "/" + repo, err)) return err;

        nlohmann::json j;
        try { j = nlohmann::json::parse(res->body); }
        catch (const std::exception& e) {
            return std::string("Error: не удалось распарсить: ") + e.what();
        }

        std::string out;
        out += owner + "/" + repo + "\n";
        out += "  Description: " + j.value("description", "(нет)") + "\n";
        out += "  Stars: " + std::to_string(j.value("stargazers_count", 0))
             + "  Forks: " + std::to_string(j.value("forks_count", 0))
             + "  Issues (open): " + std::to_string(j.value("open_issues_count", 0)) + "\n";
        out += "  Language: " + j.value("language", "?") + "\n";
        out += "  Default branch: " + j.value("default_branch", "main") + "\n";
        out += "  License: " + (j.contains("license") && !j["license"].is_null()
                                 ? j["license"].value("spdx_id", "?")
                                 : std::string("(нет)")) + "\n";
        if (j.contains("topics") && j["topics"].is_array()) {
            out += "  Topics: ";
            bool first = true;
            for (const auto& t : j["topics"]) {
                if (!first) out += ", ";
                out += t.get<std::string>();
                first = false;
            }
            out += "\n";
        }
        out += "  Updated: " + j.value("updated_at", "?") + "\n";
        out += "  URL: " + j.value("html_url", "") + "\n";
        out += "  Clone: " + j.value("clone_url", "") + "\n";
        return out;
    }

    // ========================================================================
    // read_file
    // ========================================================================
    if (action == "read_file") {
        const std::string filePath = args.value("path", "");
        if (filePath.empty())
            return "Error: 'path' is required for read_file";

        std::string url = base + "/contents/" + filePath;
        if (!ref.empty()) url += "?ref=" + UrlEncode(ref);

        httplib::Headers rawHeaders = headers;
        rawHeaders.erase("Accept");
        rawHeaders.emplace("Accept", "application/vnd.github.raw");

        auto res = cli.Get(url.c_str(), rawHeaders);
        logRate(res);
        std::string err;
        if (!ParseHttp(res, owner + "/" + repo + "/" + filePath, err)) return err;

        std::string content = res->body;
        bool truncated = false;
        if (content.size() > kMaxFileBytes) {
            content.resize(kMaxFileBytes);
            truncated = true;
        }
        content = SanitizeUtf8(content);

        std::string label = owner + "/" + repo + "/" + filePath;
        if (!ref.empty()) label += "@" + ref;
        label += " (" + HumanSize(res->body.size()) + ")";

        std::string out = label + ":\n";
        out += content;
        if (truncated) {
            out += "\n[... truncated at ";
            out += HumanSize(kMaxFileBytes);
            out += "; read smaller path or use a specific ref]\n";
        }
        if (!out.empty() && out.back() != '\n') out += "\n";
        return out;
    }

    // ========================================================================
    // list_dir
    // ========================================================================
    if (action == "list_dir") {
        std::string dirPath = args.value("path", "");
        if (dirPath == "." || dirPath == "/") dirPath.clear();
        // Убираем ведущий слэш — GitHub его не любит в contents/.
        while (!dirPath.empty() && dirPath.front() == '/') dirPath.erase(dirPath.begin());

        std::string url = base + "/contents/";
        url += dirPath;
        if (!ref.empty()) url += "?ref=" + UrlEncode(ref);

        auto res = cli.Get(url.c_str(), headers);
        logRate(res);
        std::string err;
        if (!ParseHttp(res, owner + "/" + repo + "/" + dirPath, err)) return err;

        nlohmann::json j;
        try { j = nlohmann::json::parse(res->body); }
        catch (const std::exception& e) {
            return std::string("Error: не удалось распарсить: ") + e.what();
        }

        std::string label = owner + "/" + repo;
        label += dirPath.empty() ? "/" : "/" + dirPath;
        if (!ref.empty()) label += "@" + ref;

        // Если path — это файл, GitHub вернёт объект вместо массива.
        if (j.is_object()) {
            const std::string type = j.value("type", "");
            if (type == "file" || type == "symlink") {
                return "Error: путь '" + dirPath + "' — файл, а не папка. "
                       "Используй read_file для чтения содержимого.";
            }
            return "Error: неожиданный ответ для list_dir (объект вместо массива)";
        }
        if (!j.is_array())
            return "Error: неожиданный ответ для list_dir";

        std::vector<std::pair<std::string, std::pair<bool, std::size_t>>> items;
        items.reserve(j.size());
        for (const auto& it : j) {
            const std::string name = it.value("name", "?");
            const std::string type = it.value("type", "");
            const std::size_t size = static_cast<std::size_t>(it.value("size", 0));
            const bool isDir = (type == "dir");
            items.push_back({name, {isDir, size}});
        }
        std::sort(items.begin(), items.end(),
                  [](const auto& a, const auto& b) {
                      if (a.second.first != b.second.first) return a.second.first > b.second.first;
                      return a.first < b.first;
                  });

        const bool capped = items.size() > static_cast<std::size_t>(kMaxDirEntries);
        if (capped) items.resize(kMaxDirEntries);

        std::string out = label + ":\n";
        for (const auto& [name, info] : items) {
            const bool isDir = info.first;
            out += "  [";
            out += (isDir ? 'd' : 'f');
            out += "] ";
            out += name;
            if (!isDir) {
                out += "  (" + HumanSize(info.second) + ")";
            }
            out += "\n";
        }
        out += "Всего: " + std::to_string(j.size()) + " записей";
        if (capped) out += " (показаны первые " + std::to_string(kMaxDirEntries) + ")";
        out += ".\n";
        return out;
    }

    return "Error: неизвестное действие '" + action + "'";
}

} // namespace SHam::Systems