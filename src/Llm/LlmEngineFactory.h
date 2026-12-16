#pragma once

// ============================================================================
// LlmEngineFactory.h — сборка LlmEngine по конфигу.
//
// Backend выбирается по EngineConfig::backend:
//   "openai"    → OpenAiCompatBackend  (дефолт, /v1/chat/completions + Bearer)
//   "anthropic" → AnthropicBackend     (/v1/messages, x-api-key)
//   "generic"   → GenericHttpBackend   (всё из Endpoint: путь, заголовки, auth)
//
// TODO(impl): реализовать фабрику.
// TODO(impl): неизвестный backend → fallback на "openai" + warn в лог.
// ============================================================================

#include "Llm/LlmEngine.h"

#include <memory>

namespace SHam::Llm {

class LlmEngineFactory {
public:
    // Создаёт бэкенд по конфигу. nullptr — если неизвестный тип.
    static std::unique_ptr<LlmBackend> CreateBackend(const EngineConfig& cfg);

    // Собирает готовый движок.
    static std::unique_ptr<LlmEngine> Create(const EngineConfig&                    cfg,
                                             std::vector<std::shared_ptr<class ITool>>&& tools,
                                             std::vector<std::unique_ptr<class McpClient>> mcpClients = {},
                                             std::stop_token                         stop = std::stop_token(),
                                             std::vector<std::string>                 requireApproval = {});
};

} // namespace SHam::Llm
