#pragma once

// ============================================================================
// GenericHttpBackend.h — бэкенд для произвольного HTTP-API.
//
// Открывает путь к «подключать другие модели по API с другими эндпоинтами»:
// путь чата, путь списка моделей, имя/префикс авторизации и доп. заголовки
// задаются в Endpoint. Формат тела — OpenAI-совместимый (как сейчас),
// но точки для расширения помечены TODO.
//
// TODO(impl): поддержать alternaтивный формат тела (template в конфиге).
// TODO(impl): поддержать маппинг ответа (какое поле → content, какое →
//             tool_calls). На старте — как OpenAI.
// TODO(impl): ListModels — GET modelsPath, разбор data[].id.
// ============================================================================

#include "Llm/HttpTransport.h"
#include "Llm/LlmBackend.h"

#include <memory>

namespace SHam::Llm::Backends {

class GenericHttpBackend final : public LlmBackend {
public:
    explicit GenericHttpBackend(std::shared_ptr<HttpTransport> transport);

    std::string_view Name() const override { return "generic"; }
    bool StreamChat(const Request& req, const StreamCallback& cb,
                    std::string& outError) override;
    TokenCount CountTokens(const Request& req) override;
    std::vector<std::string> ListModels() override;

private:
    std::shared_ptr<HttpTransport> m_transport;
};

} // namespace SHam::Llm::Backends
