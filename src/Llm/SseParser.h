#pragma once

// ============================================================================
// SseParser.h — разбор SSE-потока в Chunk'и.
//
// Вынесено из LlmClient::ConsumeSse + внутренней структуры SseAccumulator:
// разбор "data: {...}" блоков, склейка дельт контента, накопление
// tool_calls по index, извлечение usage.
//
// TODO(impl): перенести 1:1, сохранив формат дельт.
// TODO(impl): отдельный парсер для Anthropic-событий (event: content_block_delta).
// ============================================================================

#include "Llm/LlmTypes.h"

#include <map>
#include <string>

namespace SHam::Llm {

// Накопленные части вызова инструмента (индекс → id/name/arguments).
struct ToolCallAccumulator {
    std::map<int, ToolCallDelta> calls;

    // Собрать готовые вызовы в том же виде, что ждёт LlmClient:
    // OpenAI-формат [{"id","type":"function","function":{"name","arguments"}}].
    nlohmann::json ToOpenAiArray() const;
};

class SseParser {
public:
    // Скормить очередной кусок буфера. Вызывает emit для каждого Chunk.
    // Возвращает false, если поток повреждён (нельзя продолжить).
    bool Feed(const std::string& buffer,
              const StreamCallback& emit);

    // Финальный flush: закрыть SSE-событие [DONE].
    void Finish(const StreamCallback& emit);

    // Готовые tool_call'ы одной итерации (в порядке индекса), для ExecuteToolCallsForIteration.
    std::vector<ToolCallDelta> ToolCalls() const {
        std::vector<ToolCallDelta> out;
        for (const auto& [idx, call] : calls())
            out.push_back(call);
        return out;
    }

    // Доступ к накопленным вызовам по индексу (для внутренней логики).
    const std::map<int, ToolCallDelta>& calls() const {
        return m_toolCalls.calls;
    }

private:
    ToolCallAccumulator m_toolCalls;
    bool m_done = false;
    std::string m_buffer; // <--- ДОБАВИТЬ ЭТО ПОЛЕ
};

} // namespace SHam::Llm
