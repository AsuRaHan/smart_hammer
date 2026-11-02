#include "Llm/SseParser.h"

#include <spdlog/spdlog.h>

namespace SHam::Llm {

// Склейка фрагмента аргументов в строку (как в эталоне ConsumeSse:
// string → как есть; object/array → dump).
namespace {
std::string AppendArg(const nlohmann::json& argVal)
{
    if (argVal.is_string()) return argVal.get<std::string>();
    if (argVal.is_object() || argVal.is_array()) return argVal.dump();
    return std::string();
}
} // namespace

// Разбор одного JSON-чанка из SSE-потока в Chunk.
Chunk ParseChunk(const nlohmann::json& j)
{
    Chunk chunk;

    if (j.contains("error") && j["error"].is_string()) {
        chunk.kind = ChunkKind::Error;
        chunk.error = j["error"].get<std::string>();
    }

    if (j.contains("reasoning") && j["reasoning"].is_object() &&
        j["reasoning"].contains("text") && j["reasoning"]["text"].is_string()) {
        chunk.kind = ChunkKind::Reasoning;
        chunk.text = j["reasoning"]["text"].get<std::string>();
    }

    if (j.contains("delta") && j["delta"].is_object()) {
        const auto& d = j["delta"];
        if (d.contains("content") && d["content"].is_string()) {
            chunk.kind = ChunkKind::Content;
            chunk.text = d["content"].get<std::string>();
        }
        if (d.contains("tool_call") && d["tool_call"].is_object()) {
            chunk.kind = ChunkKind::ToolCall;
            chunk.toolCall.id       = d["tool_call"].value("id", "");
            chunk.toolCall.name     = d["tool_call"].value("name", "");
            chunk.toolCall.arguments = d["tool_call"].value("arguments", "");
            chunk.toolCall.index    = d["tool_call"].value("index", 0);
        }
    }

    if (j.contains("usage") && j["usage"].is_object()) {
        chunk.kind = ChunkKind::Usage;
        chunk.usage = j["usage"];
    }

    if (j.contains("finish_reason") && j["finish_reason"].is_string()) {
        chunk.kind = ChunkKind::Done;
    }

    return chunk;
}

// Скормить очередной кусок буфера. Вызывает emit для каждого Chunk.
// Возвращает false, если поток повреждён (нельзя продолжить) ИЛИ если в
// буфере осталась неполная строка (ждём больше данных).
bool SseParser::Feed(const std::string& buffer, const StreamCallback& emit)
{
    // Рабочий буфер — локальная копия, потому что входной `buffer` const.
    // httplib и дальше пишет в исходный responseBody; здесь мы склеиваем
    // уже-доставленные строки, не трогая его.
    std::string buf = buffer;

    std::size_t pos;
    while ((pos = buf.find('\n')) != std::string::npos) {
        std::string line = buf.substr(0, pos);
        buf = buf.substr(pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.rfind("data:", 0) != 0) continue;

        std::string payload = line.substr(5);
        if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);
        if (payload == "[DONE]") continue;

        try {
            const auto j = nlohmann::json::parse(payload);

            if (j.contains("usage") && j["usage"].is_object()) {
                spdlog::info("[SseParser] USAGE: prompt={} completion={} total={}",
                             j["usage"].value("prompt_tokens", 0),
                             j["usage"].value("completion_tokens", 0),
                             j["usage"].value("total_tokens", 0));
            }

            if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty())
                continue;

            const auto& delta = j["choices"][0].value("delta", nlohmann::json::object());
            if (!delta.is_object()) continue;

            if (delta.contains("content") && delta["content"].is_string()) {
                emit(ParseChunk(j));
            } else if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string()) {
                emit(ParseChunk(j));
            } else if (delta.contains("reasoning") && delta["reasoning"].is_string()) {
                emit(ParseChunk(j));
            }

            if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                for (const auto& tc : delta["tool_calls"]) {
                    const int idx = tc.value("index", 0);
                    auto it = m_toolCalls.calls.find(idx);
                    if (it == m_toolCalls.calls.end())
                        m_toolCalls.calls[idx] = ToolCallDelta{};
                    auto& a = m_toolCalls.calls[idx];

                    if (tc.contains("id") && tc["id"].is_string())
                        a.id = tc["id"].get<std::string>();

                    if (!tc.contains("function") || !tc["function"].is_object()) continue;
                    const auto& fn = tc["function"];
                    if (fn.contains("name") && fn["name"].is_string())
                        a.name = fn["name"].get<std::string>();
                    if (fn.contains("arguments"))
                        a.arguments += AppendArg(fn["arguments"]);
                }
            }

            if (j.contains("finish_reason") && j["finish_reason"].is_string()) {
                emit(ParseChunk(j));
                m_done = true;   // поток завершился
            }
        } catch (const std::exception& e) {
            spdlog::warn("[SseParser] parse error: {} | payload='{}'",
                         e.what(), payload.substr(0, 200));
            return false;   // повреждённый поток — прекратить.
        }
    }

    // Непоглощённая строка без '\n' — ждём больше данных (httplib доставит
    // следующий чанк в следующем вызове Feed). Поток не повреждён.
    return true;
}

// Финальный flush: закрыть SSE-событие.
void SseParser::Finish(const StreamCallback& emit)
{
    if (m_done) return;
    m_done = true;
    emit(Chunk{ChunkKind::Done});
}

} // namespace SHam::Llm
