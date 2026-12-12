// // src/Systems/McpClient.h
// #pragma once

// #include <nlohmann/json.hpp>
// #include <string>
// #include <vector>

// namespace SHam::Systems {

// struct McpTool {
//     std::string name;
//     std::string description;
//     nlohmann::json input_schema;
// };

// class McpClient {
// public:
//     McpClient() = default;
//     ~McpClient() = default;

//     // Подключается к серверу и получает список инструментов
//     bool Connect(const std::string& base_url);

//     // Возвращает список доступных инструментов
//     const std::vector<McpTool>& GetTools() const { return m_tools; }

//     // Вызывает инструмент и возвращает результат
//     std::string CallTool(const std::string& name, const nlohmann::json& arguments);

// private:
//     std::string m_base_url;
//     std::vector<McpTool> m_tools;
// };

// } // namespace SHam::Systems

#pragma once

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace httplib { class Client; }

namespace SHam::Systems {

struct McpTool {
    std::string     name;
    std::string     description;
    nlohmann::json  input_schema;
};

// Клиент MCP через SSE-транспорт.
//   - Connect(sse_url) — открывает SSE-поток, ждёт endpoint,
//     делает initialize + tools/list.
//   - CallTool() — синхронный вызов инструмента.
//   - Disconnect() — закрывает поток.
// Все публичные методы потокобезопасны.
class McpClient {
public:
    McpClient() = default;
    ~McpClient();

    McpClient(const McpClient&) = delete;
    McpClient& operator=(const McpClient&) = delete;

    bool Connect(const std::string& sse_url, const std::string& serverId);
    void Disconnect();

    const std::vector<McpTool>& GetTools() const { return m_tools; }

    void SetServerId(const std::string& serverId) { m_serverId = serverId; }
    std::string GetServerId() const { return m_serverId; }

    std::string CallTool(const std::string& name, const nlohmann::json& arguments);

private:
    void SseReaderLoop(std::stop_token st);
    void HandleSseEvent(const std::string& type, const std::string& data);

    nlohmann::json SendRequest(const std::string& method, const nlohmann::json& params);
    void           SendNotification(const std::string& method, const nlohmann::json& params);

private:
    std::string m_base_url;   // http://host:port
    std::string m_sse_path;   // /sse/<uuid> — путь к SSE-эндпоинту
    std::string m_post_url;   // /messages?sessionId=...
    std::atomic<bool> m_endpointReady{false};

    std::shared_ptr<httplib::Client> m_sseClient;   // для stop() при shutdown
    std::jthread                     m_reader;

    std::mutex               m_mtx;
    std::condition_variable  m_cv;
    std::map<int, nlohmann::json> m_responses;      // id -> response
    std::atomic<int>         m_nextId{1};

    std::vector<McpTool> m_tools;

    std::string m_serverId = "default_mcp";   // уникальный id этого сервера
};

} // namespace SHam::Systems