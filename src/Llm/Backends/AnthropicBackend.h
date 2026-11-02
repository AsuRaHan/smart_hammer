#pragma once

// ============================================================================
// AnthropicBackend.h — бэкенд для Anthropic Messages API.
//
// Отличия от OpenAI-совместимого:
//   • эндпоинт  POST /v1/messages
//   • авторизация  x-api-key: <key>  (+ anthropic-version: 2023-06-01)
//   • system передаётся отдельным полем, а не сообщением role=system
//   • формат ответа: content[] с блоками {type:"text"} / {type:"tool_use"}
//   • SSE: события event: content_block_start / content_block_delta /
//           message_delta / message_stop
//   • max_tokens ОБЯЗАТЕЛЕН (без него 400)
//
// TODO(impl): реализовать маппинг tool_calls ⇄ content-block tool_use.
// TODO(impl): реализовать парсер SSE-событий Anthropic.
// TODO(impl): usage: input_tokens / output_tokens (не prompt_tokens).
// TODO(impl): проверить, нужен ли anthropic-beta для streaming-инструментов.
// ============================================================================

#include "Llm/HttpTransport.h"
#include "Llm/LlmBackend.h"

#include <memory>

namespace SHam::Llm::Backends {

class AnthropicBackend final : public LlmBackend {
public:
    explicit AnthropicBackend(std::shared_ptr<HttpTransport> transport);

    std::string_view Name() const override { return "anthropic"; }
    bool StreamChat(const Request& req, const StreamCallback& cb,
                    std::string& outError) override;
    TokenCount CountTokens(const Request& req) override;
    std::vector<std::string> ListModels() override;

private:
    std::shared_ptr<HttpTransport> m_transport;
};

} // namespace SHam::Llm::Backends
