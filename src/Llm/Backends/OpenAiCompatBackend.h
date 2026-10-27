#pragma once

// ============================================================================
// OpenAiCompatBackend.h — бэкенд для OpenAI-совместимых API.
//
// Покрывает: llama.cpp server, vLLM, Ollama (OpenAI-режим), OpenRouter,
// Together, Groq и т.п. — всё, что говорит /v1/chat/completions с Bearer.
//
// Это ПОРТ текущей логики LlmClient::Chat + CountPromptTokens, без
// изменения формата запроса и ответа.
//
// TODO(impl): перенести тело запроса 1:1 (model, messages, tools, stream,
//             max_tokens, temperature, top_k, top_p, min_p, repeat_penalty,
//             presence_penalty, frequency_penalty, seed).
// TODO(impl): SSE: "data: {json}\n\n" + "data: [DONE]".
// TODO(impl): usage.prompt_tokens из финального чанка.
// TODO(impl): CountTokens → POST chatPath с max_tokens=1, stream=false.
// ============================================================================

#include "Llm/HttpTransport.h"
#include "Llm/LlmBackend.h"

#include <memory>

namespace SHam::Llm::Backends {

class OpenAiCompatBackend final : public LlmBackend {
public:
    explicit OpenAiCompatBackend(std::shared_ptr<HttpTransport> transport);

    std::string_view Name() const override { return "openai"; }
    bool StreamChat(const Request& req, const StreamCallback& cb,
                    std::string& outError) override;
    TokenCount CountTokens(const Request& req) override;
    std::vector<std::string> ListModels() override;

private:
    std::shared_ptr<HttpTransport> m_transport;
};

} // namespace SHam::Llm::Backends
