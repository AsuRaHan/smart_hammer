#include "Llm/SseParser.h"
#include <spdlog/spdlog.h>

namespace SHam::Llm {

namespace {
std::string AppendArg(const nlohmann::json& argVal) {
    if (argVal.is_string()) return argVal.get<std::string>();
    if (argVal.is_object() || argVal.is_array()) return argVal.dump();
    return std::string();
}
} // namespace

bool SseParser::Feed(const std::string& buffer, const StreamCallback& emit) {
    m_buffer += buffer;
    std::size_t pos;
    
    while ((pos = m_buffer.find('\n')) != std::string::npos) {
        std::string line = m_buffer.substr(0, pos);
        m_buffer.erase(0, pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.rfind("data:", 0) != 0) continue;

        std::string payload = line.substr(5);
        if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);
        if (payload == "[DONE]") continue;

        try {
            const auto j = nlohmann::json::parse(payload);

            if (j.contains("usage") && j["usage"].is_object()) {
                Chunk chunk;
                chunk.kind = ChunkKind::Usage;
                chunk.usage = j["usage"];
                if (!emit(chunk)) return false;
            }

            if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty()) continue;
            const auto& choice = j["choices"][0];
            const auto& delta = choice.value("delta", nlohmann::json::object());
            
            if (delta.is_object()) {
                if (delta.contains("content") && delta["content"].is_string()) {
                    Chunk c; c.kind = ChunkKind::Content; c.text = delta["content"].get<std::string>();
                    if (!emit(c)) return false;
                } else if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string()) {
                    Chunk c; c.kind = ChunkKind::Reasoning; c.text = delta["reasoning_content"].get<std::string>();
                    if (!emit(c)) return false;
                } else if (delta.contains("reasoning") && delta["reasoning"].is_string()) {
                    Chunk c; c.kind = ChunkKind::Reasoning; c.text = delta["reasoning"].get<std::string>();
                    if (!emit(c)) return false;
                }

                if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                    for (const auto& tc : delta["tool_calls"]) {
                        const int idx = tc.value("index", 0);
                        auto& a = m_toolCalls.calls[idx];
                        if (tc.contains("id") && tc["id"].is_string()) a.id = tc["id"].get<std::string>();
                        if (tc.contains("function") && tc["function"].is_object()) {
                            const auto& fn = tc["function"];
                            if (fn.contains("name") && fn["name"].is_string()) a.name = fn["name"].get<std::string>();
                            if (fn.contains("arguments")) a.arguments += AppendArg(fn["arguments"]);
                        }
                        // ИСПРАВЛЕНИЕ: Отправляем Chunk с обновленным ToolCall
                        Chunk c; c.kind = ChunkKind::ToolCall; c.toolCall = a;
                        if (!emit(c)) return false;
                    }
                }
            }

            if (choice.contains("finish_reason") && choice["finish_reason"].is_string()) {
                if (!m_done) { Chunk c; c.kind = ChunkKind::Done; emit(c); m_done = true; }
            }
        } catch (const std::exception& e) {
            spdlog::warn("[SseParser] parse error: {} | payload='{}'", e.what(), payload.substr(0, 200));
            return false;
        }
    }
    return true;
}

void SseParser::Finish(const StreamCallback& emit) {
    if (m_done) return;
    m_done = true;
    Chunk c; c.kind = ChunkKind::Done;
    if (!emit(c)) return;  // false → обрыв потока (например, «Стоп» до [DONE])
}

} // namespace SHam::Llm