// ============================================================================
// AnthropicBackend.cpp — бэкенд для Anthropic Messages API.
//
// Отличия от OpenAI-совместимого:
//   • эндпоинт   POST /v1/messages
//   • авторизация  x-api-key: <key>  (+ anthropic-version: 2023-06-01)
//   • system     отдельным полем, а не сообщением role=system
//   • SSE-события: event: content_block_delta / content_block_stop /
//                  message_delta / message_stop / usage
// ============================================================================

#include "Llm/Backends/AnthropicBackend.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Llm/SseParser.h"

namespace SHam::Llm::Backends {

namespace {

// Собрать body из Request (формат Anthropic Messages API).
//
// req.messages — канонический OpenAI-формат (см. MessageAssembler):
//   • user/system — {role, content} (content: строка или multimodal-массив);
//   • assistant   — {role, content, tool_calls[]};
//   • tool        — {role, tool_call_id, content}.
// Переводим в формат Anthropic: system отдельно, assistant с tool_use → tool_result.
nlohmann::json BuildBody(const Request& req)
{
    nlohmann::json messages = nlohmann::json::array();

    if (!req.systemPrompt.empty())
        messages.push_back({{"role", "system"}, {"content", req.systemPrompt}});

    for (const auto& m : req.messages) {
        const std::string& role = m.value("role", std::string("user"));

        // content: строка → текст; массив (multimodal) → как есть.
        const nlohmann::json& contentJson = m.value("content", nlohmann::json());
        nlohmann::json content = contentJson.is_string()
                                       ? nlohmann::json(contentJson)
                                       : contentJson;

        if (m.contains("tool_calls") && m["tool_calls"].is_array()) {
            // assistant с tool_calls → (assistant tool_use) + (tool_result) для каждого вызова.
            messages.push_back({{"role", "assistant"}, {"content", content}});
            for (const auto& tc : m["tool_calls"]) {
                const std::string id   = tc.value("id", "");
                const std::string name = tc.value("function", nlohmann::json::object())
                                           .value("name", "");
                const nlohmann::json input = tc.value("function", nlohmann::json::object())["arguments"];
                std::string text;
                if (input.is_string()) text = input.get<std::string>();
                else if (input.is_object() || input.is_array()) text = input.dump();

                messages.push_back({
                    {"type", "tool_result"},
                    {"tool_use_id", id},
                    {"content", text}
                });
            }
        } else {
            messages.push_back({{"role", role}, {"content", content}});
        }
    }

    nlohmann::json body = {
        {"model",       req.model},
        {"max_tokens",  req.maxTokens},
        {"messages",    messages},
        {"system",      req.systemPrompt},
        {"temperature", req.temperature},
        {"top_k",       req.topK},
        {"top_p",       req.topP},
        {"stream",      req.stream},
    };
    return body;
}

}  // namespace

AnthropicBackend::AnthropicBackend(std::shared_ptr<HttpTransport> transport)
    : m_transport(std::move(transport)) {}

bool AnthropicBackend::StreamChat(const Request&     req,
                                 const StreamCallback& cb,
                                 std::string&       outError)
{
    if (!m_transport) {
        outError = "no transport";
        return false;
    }

    const Endpoint& ep = m_transport->GetEndpoint();

    nlohmann::json body = BuildBody(req);
    const std::string body_str =
        body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

    std::string buffer;
    auto receiver = [&](const char* data, std::size_t len) -> bool {
        buffer.append(data, len);
        return true;
    };

    const int status = m_transport->PostJsonStream(ep.chatPath, body, receiver, outError);
    if (status != 200) {
        spdlog::error("[AnthropicBackend] HTTP {} (request={}B) — {}",
                      status, body_str.size(),
                      body_str.substr(0, 500));
        return false;
    }

    SseParser parser;
    bool done = false;
    while (!buffer.empty() && !done) {
        if (!parser.Feed(buffer, cb)) {
            spdlog::warn("[AnthropicBackend] SSE parse aborted");
            return false;
        }
        if (!buffer.empty()) {
            done = true;
            break;
        }
    }
    parser.Finish(cb);

    outError.clear();
    return true;
}

TokenCount AnthropicBackend::CountTokens(const Request& req)
{
    if (!m_transport) {
        TokenCount rc;
        rc.error = "no transport";
        return rc;
    }

    const Endpoint& ep = m_transport->GetEndpoint();

    nlohmann::json body = BuildBody(req);
    body["max_tokens"] = 1;
    const std::string body_str = body.dump();

    std::string responseBody;
    std::string outError;
    const HttpResponse res = m_transport->PostJson(ep.chatPath, body);
    if (!res.ok) {
        spdlog::warn("[AnthropicBackend] CountTokens: HTTP {} ({}B)", res.status, res.body.size());
        TokenCount rc;
        rc.ok     = false;
        rc.error  = res.error;
        return rc;
    }

    try {
        auto j = nlohmann::json::parse(res.body);
        if (j.contains("usage") && j["usage"].contains("input_tokens")) {
            TokenCount rc;
            rc.ok           = true;
            rc.promptTokens = j["usage"]["input_tokens"].get<int>();
            return rc;
        }
    } catch (const std::exception& e) {
        spdlog::warn("[AnthropicBackend] CountTokens: parse error: {}", e.what());
    }
    return TokenCount{};
}

std::vector<std::string> AnthropicBackend::ListModels()
{
    if (!m_transport) return {};

    const Endpoint& ep = m_transport->GetEndpoint();
    const HttpResponse res = m_transport->Get(ep.modelsPath.empty() ? "/v1/models" : ep.modelsPath);
    if (!res.ok)
        return {};

    std::vector<std::string> out;
    try {
        auto j = nlohmann::json::parse(res.body);
        if (j.contains("data") && j["data"].is_array()) {
            for (const auto& id : j["data"]) {
                if (id.contains("id") && id["id"].is_string())
                    out.push_back(id["id"].get<std::string>());
            }
        }
    } catch (const std::exception& e) {
        spdlog::warn("[AnthropicBackend] ListModels: parse error: {}", e.what());
    }
    return out;
}

} // namespace SHam::Llm::Backends
