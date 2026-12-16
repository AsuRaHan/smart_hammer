// ============================================================================
// LlmEngineFactory.cpp — сборка LlmEngine по конфигу.
//
// Backend выбирается по EngineConfig::backend:
//   "openai"    → OpenAiCompatBackend  (дефолт, /v1/chat/completions + Bearer)
//   "anthropic" → AnthropicBackend     (/v1/messages, x-api-key)
//   "generic"   → GenericHttpBackend   (всё из Endpoint: путь, заголовки, auth)
// Неизвестный backend → fallback на "openai" + warn в лог.
// ============================================================================

#include "Llm/LlmEngineFactory.h"

#include <memory>
#include <string>

#include "Llm/Backends/AnthropicBackend.h"
#include "Llm/Backends/GenericHttpBackend.h"
#include "Llm/Backends/OpenAiCompatBackend.h"
#include "Systems/McpClient.h"

namespace SHam::Llm {

std::unique_ptr<LlmBackend> LlmEngineFactory::CreateBackend(const EngineConfig& cfg)
{
    if (cfg.backend == "anthropic")
        return std::make_unique<Backends::AnthropicBackend>(std::make_shared<HttpTransport>(cfg.endpoint));
    if (cfg.backend == "generic")
        return std::make_unique<Backends::GenericHttpBackend>(std::make_shared<HttpTransport>(cfg.endpoint));
    // "openai" (дефолт) — OpenAI-совместимый.
    return std::make_unique<Backends::OpenAiCompatBackend>(std::make_shared<HttpTransport>(cfg.endpoint));
}

std::unique_ptr<LlmEngine> LlmEngineFactory::Create(const EngineConfig&                    cfg,
                                                    std::vector<std::shared_ptr<class ITool>>&& tools,
                                                    std::vector<std::unique_ptr<class McpClient>> mcpClients,
                                                    std::stop_token                         stop,
                                                    std::vector<std::string>                 requireApproval)
{
    return std::make_unique<LlmEngine>(cfg, CreateBackend(cfg), std::move(tools), std::move(mcpClients), stop,
                                       std::move(requireApproval));
}

} // namespace SHam::Llm
