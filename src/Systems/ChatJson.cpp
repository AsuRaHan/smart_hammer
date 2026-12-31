#include "Systems/ChatJson.h"

namespace SHam::Systems {
// ─── API serialization ──────────────────────────────────────────────────────
// Единая JSON-сериализация StoredMessage для HTTP GET и WS chat_history.
// Путь приклеивается к вложениям как URL клиента ("/uploads/<chatId>/<id>.txt").
nlohmann::json MessageToJson(const StoredMessage& m, std::string_view uploadsPrefix)
{
    nlohmann::json j = { {"role",    m.role}, {"content", m.content}, {"ts",      m.ts} };
    if (!m.attachments.empty()) {
        nlohmann::json att = nlohmann::json::array();
        for (const auto& p : m.attachments)
            att.push_back(std::string(uploadsPrefix) + p);
        j["attachments"] = std::move(att);
    }
    if (!m.reasoning.empty())   j["reasoning"] = m.reasoning;
    if (!m.toolCallId.empty())  j["tool_call_id"] = m.toolCallId;
    if (!m.toolCalls.empty())   j["tool_calls"] = m.toolCalls;
    if (!m.tools.empty()) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& t : m.tools)
            arr.push_back({ {"callId", t.callId}, {"name", t.name},
                            {"arguments", t.arguments}, {"result", t.result} });
        j["tools"] = std::move(arr);
    }
    return j;
}
} // namespace SHam::Systems
