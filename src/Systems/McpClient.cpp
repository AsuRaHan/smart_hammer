// // src/Systems/McpClient.cpp
// #include "Systems/McpClient.h"
// #include <httplib.h>
// #include <spdlog/spdlog.h>

// namespace SHam::Systems {

// bool McpClient::Connect(const std::string& base_url) {
//     m_base_url = base_url;
    
//     // Отправляем JSON-RPC запрос tools/list
//     nlohmann::json request = {
//         {"jsonrpc", "2.0"},
//         {"id", 1},
//         {"method", "tools/list"},
//         {"params", nlohmann::json::object()}
//     };

//     httplib::Client cli(m_base_url);
//     auto res = cli.Post("/rpc", request.dump(), "application/json");

//     if (!res || res->status != 200) {
//         spdlog::error("[McpClient] Failed to connect to MCP server at {}", m_base_url);
//         return false;
//     }

//     try {
//         auto response = nlohmann::json::parse(res->body);
//         if (response.contains("result") && response["result"].contains("tools")) {
//             m_tools.clear();
//             for (const auto& tool : response["result"]["tools"]) {
//                 McpTool mcp_tool;
//                 mcp_tool.name = tool["name"];
//                 mcp_tool.description = tool.value("description", "");
//                 if (tool.contains("inputSchema")) {
//                     mcp_tool.input_schema = tool["inputSchema"];
//                 }
//                 m_tools.push_back(mcp_tool);
//             }
//             spdlog::info("[McpClient] Discovered {} tools from {}", m_tools.size(), m_base_url);
//             return true;
//         }
//     } catch (const std::exception& e) {
//         spdlog::error("[McpClient] Failed to parse tools/list response: {}", e.what());
//     }
//     return false;
// }

// std::string McpClient::CallTool(const std::string& name, const nlohmann::json& arguments) {
//     nlohmann::json request = {
//         {"jsonrpc", "2.0"},
//         {"id", 2},
//         {"method", "tools/call"},
//         {"params", {
//             {"name", name},
//             {"arguments", arguments}
//         }}
//     };

//     httplib::Client cli(m_base_url);
//     auto res = cli.Post("/rpc", request.dump(), "application/json");

//     if (!res || res->status != 200) {
//         return "Error: MCP server communication failed";
//     }

//     try {
//         auto response = nlohmann::json::parse(res->body);
//         if (response.contains("result") && response["result"].contains("content")) {
//             // MCP возвращает массив content, обычно с текстом
//             for (const auto& item : response["result"]["content"]) {
//                 if (item["type"] == "text") {
//                     return item["text"];
//                 }
//             }
//         }
//         return "Error: Unexpected response format from MCP server";
//     } catch (const std::exception& e) {
//         return std::string("Error: ") + e.what();
//     }
// }

// } // namespace SHam::Systems

#include "Systems/McpClient.h"

#include <httplib.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <stdexcept>

namespace SHam::Systems {

namespace {
// Разбор "http://host:port[/path]" → (scheme, host, port)
void ParseUrl(const std::string& url, std::string& scheme, std::string& host, int& port,
              std::string& path)
{
    scheme = "http";
    port   = 80;
    path.clear();

    std::string rest = url;
    if (auto p = rest.find("://"); p != std::string::npos) {
        scheme = rest.substr(0, p);
        rest   = rest.substr(p + 3);
    }
    auto slash = rest.find('/');
    if (slash != std::string::npos) {
        path = rest.substr(slash);
        rest = rest.substr(0, slash);
    }
    if (auto c = rest.find(':'); c != std::string::npos) {
        host = rest.substr(0, c);
        try { port = std::stoi(rest.substr(c + 1)); }
        catch (...) { port = (scheme == "https") ? 443 : 80; }
    } else {
        host = rest;
        port = (scheme == "https") ? 443 : 80;
    }
}
} // namespace

McpClient::~McpClient() { Disconnect(); }

void McpClient::Disconnect()
{
    if (m_reader.joinable()) {
        m_reader.request_stop();
        if (m_sseClient) m_sseClient->stop();   // разбудить блокирующий GET
        m_reader.join();
    }
    m_sseClient.reset();
    m_endpointReady = false;
}

bool McpClient::Connect(const std::string& sse_url, const std::string& serverId)
{
    m_serverId = serverId;
    std::string scheme, host, path;
    int port = 80;
    ParseUrl(sse_url, scheme, host, port, path);
    if (path.empty()) path = "/sse";
    m_base_url = scheme + "://" + host + ":" + std::to_string(port);

    spdlog::info("[McpClient] Connecting to SSE {} (base={}, id={})", sse_url, m_base_url, m_serverId);

    m_sseClient = std::make_shared<httplib::Client>(m_base_url);
    m_sseClient->set_read_timeout(3600, 0);     // долгое соединение
    m_sseClient->set_keep_alive(true);
    m_sseClient->set_follow_location(false);

    m_reader = std::jthread([this, path](std::stop_token st) {
        // Обёртка для читателя: нужен доступ к path.
        // Реализация внутри SseReaderLoop, а path передаём через лямбду-обёртку.
        (void)path;
        SseReaderLoop(st);
    });

    // Ждём первого event: endpoint
    {
        std::unique_lock lk(m_mtx);
        if (!m_cv.wait_for(lk, std::chrono::seconds(10),
                           [this] { return m_endpointReady.load(); }))
        {
            spdlog::error("[McpClient] Timeout waiting for SSE endpoint event");
            return false;
        }
    }
    spdlog::info("[McpClient] Endpoint received: {}", m_post_url);

    // --- initialize ---
    try {
        nlohmann::json params = {
            {"protocolVersion", "2024-11-05"},
            {"capabilities",    nlohmann::json::object()},
            {"clientInfo",      {{"name", "SHam"}, {"version", "0.1.0"}}}
        };
        auto initResp = SendRequest("initialize", params);
        if (initResp.contains("error")) {
            spdlog::error("[McpClient] initialize error: {}", initResp["error"].dump());
            return false;
        }
        // Уведомление о готовности (без id, ответа не ждём).
        SendNotification("notifications/initialized", nlohmann::json::object());
    } catch (const std::exception& e) {
        spdlog::error("[McpClient] initialize failed: {}", e.what());
        return false;
    }

    // --- tools/list ---
    try {
        auto resp = SendRequest("tools/list", nlohmann::json::object());
        if (resp.contains("result") && resp["result"].contains("tools")) {
            m_tools.clear();
            for (const auto& t : resp["result"]["tools"]) {
                McpTool tool;
                tool.name        = t.value("name", "");
                tool.description = t.value("description", "");
                if (t.contains("inputSchema")) tool.input_schema = t["inputSchema"];
                m_tools.push_back(std::move(tool));
            }
            spdlog::info("[McpClient] Discovered {} tools", m_tools.size());
        } else {
            spdlog::warn("[McpClient] tools/list returned no tools");
        }
    } catch (const std::exception& e) {
        spdlog::error("[McpClient] tools/list failed: {}", e.what());
        return false;
    }

    return true;
}

void McpClient::SseReaderLoop(std::stop_token st)
{
    // Путь берём из m_post_url — нет, он ещё не известен. Используем "/sse".
    // Если путь нестандартный — поменяй хардкод тут и в Connect выше.
    const std::string path = "/sse";

    std::string buffer;
    std::string currentEvent;

    auto receiver = [&](const char* data, std::size_t len) -> bool {
        if (st.stop_requested()) return false;
        buffer.append(data, len);

        std::size_t pos;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();

            if (line.empty()) {
                currentEvent.clear();
                continue;
            }
            if (line.rfind("event:", 0) == 0) {
                currentEvent = line.substr(6);
                if (!currentEvent.empty() && currentEvent.front() == ' ')
                    currentEvent.erase(0, 1);
                continue;
            }
            if (line.rfind("data:", 0) == 0) {
                std::string payload = line.substr(5);
                if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);
                // event: по умолчанию "message", если не задан явно.
                const std::string ev = currentEvent.empty() ? "message" : currentEvent;
                HandleSseEvent(ev, payload);
                // Не сбрасываем currentEvent — сервер может прислать
                // несколько data: подряд для одного event (многострочный).
            }
        }
        return true;
    };

    spdlog::debug("[McpClient] SSE reader started on {}", path);
    auto res = m_sseClient->Get(path, receiver);
    if (!res) {
        spdlog::warn("[McpClient] SSE GET ended with error: {}",
                     httplib::to_string(res.error()));
    }
    spdlog::debug("[McpClient] SSE reader stopped");
}

void McpClient::HandleSseEvent(const std::string& type, const std::string& data)
{
    if (type == "endpoint") {
        if (!data.empty() && data.front() == '/') {
            m_post_url = data;
            {
                std::lock_guard lk(m_mtx);
                m_endpointReady = true;
            }
            m_cv.notify_all();
        }
        return;
    }

    if (type == "message") {
        try {
            auto j = nlohmann::json::parse(data);
            if (j.contains("id") && j["id"].is_number_integer()) {
                const int id = j["id"].get<int>();
                {
                    std::lock_guard lk(m_mtx);
                    m_responses[id] = std::move(j);
                }
                m_cv.notify_all();
            }
            // Уведомления от сервера (без id) можно логировать:
            // else if (j.contains("method")) spdlog::debug(...);
        } catch (const std::exception& e) {
            spdlog::debug("[McpClient] SSE message parse skip: {}", e.what());
        }
    }
}

nlohmann::json McpClient::SendRequest(const std::string& method, const nlohmann::json& params)
{
    const int id = m_nextId.fetch_add(1);

    nlohmann::json req = {
        {"jsonrpc", "2.0"},
        {"id",      id},
        {"method",  method},
        {"params",  params}
    };

    // POST на endpoint
    httplib::Client postCli(m_base_url);
    postCli.set_connection_timeout(10, 0);
    postCli.set_read_timeout(30, 0);

    auto res = postCli.Post(m_post_url, req.dump(), "application/json");
    if (!res) {
        throw std::runtime_error(std::string("MCP POST failed: ")
                                 + httplib::to_string(res.error()));
    }
    if (res->status >= 400) {
        throw std::runtime_error("MCP POST HTTP " + std::to_string(res->status));
    }

    // Некоторые серверы отвечают прямо в теле POST'а — попробуем.
    if (!res->body.empty()) {
        try {
            auto j = nlohmann::json::parse(res->body);
            if (j.contains("id") && j["id"].is_number_integer()
                && j["id"].get<int>() == id)
            {
                return j;
            }
        } catch (...) {}
    }

    // Иначе ждём ответ в SSE-потоке.
    std::unique_lock lk(m_mtx);
    if (!m_cv.wait_for(lk, std::chrono::seconds(30), [&] {
            return m_responses.count(id) > 0;
        }))
    {
        throw std::runtime_error("MCP response timeout for id=" + std::to_string(id));
    }
    auto resp = std::move(m_responses[id]);
    m_responses.erase(id);
    return resp;
}

void McpClient::SendNotification(const std::string& method, const nlohmann::json& params)
{
    nlohmann::json req = {
        {"jsonrpc", "2.0"},
        {"method",  method}
    };
    if (!params.is_null()) req["params"] = params;

    httplib::Client postCli(m_base_url);
    postCli.set_connection_timeout(10, 0);
    postCli.set_read_timeout(10, 0);
    postCli.Post(m_post_url, req.dump(), "application/json");
}

std::string McpClient::CallTool(const std::string& name, const nlohmann::json& arguments)
{
    try {
        nlohmann::json params = {
            {"name",      name},
            {"arguments", arguments}
        };
        auto resp = SendRequest("tools/call", params);

        if (resp.contains("error")) {
            return "Error: " + resp["error"].dump();
        }
        if (resp.contains("result") && resp["result"].contains("content")) {
            std::string out;
            for (const auto& item : resp["result"]["content"]) {
                if (item.value("type", "") == "text") {
                    if (!out.empty()) out += "\n";
                    out += item.value("text", "");
                }
            }
            if (!out.empty()) return out;
        }
        return resp.dump(2);   // fallback — вернём как есть
    } catch (const std::exception& e) {
        return std::string("Error: ") + e.what();
    }
}

} // namespace SHam::Systems