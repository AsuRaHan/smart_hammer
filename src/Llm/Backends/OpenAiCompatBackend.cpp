#include "Llm/Backends/OpenAiCompatBackend.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Llm/SseParser.h"

namespace SHam::Llm::Backends {

namespace {

// Как в эталоне LlmClient::BuildContent — multimodal для картинок.
nlohmann::json BuildContent(const std::string& text,
                            const std::vector<std::string>& urls)
{
    if (urls.empty()) return text;

    nlohmann::json arr = nlohmann::json::array();
    if (!text.empty()) arr.push_back({{"type", "text"}, {"text", text}});
    for (const auto& url : urls) {
        arr.push_back({
            {"type", "image_url"},
            {"image_url", {{"url", url}}}
        });
    }
    return arr;
}

// Собрать body из Request (порядок полей как в эталоне LlmClient::Chat).
nlohmann::json BuildBody(const Request& req)
{
    nlohmann::json body = {
        {"model",       req.model},
        {"messages",    req.messages},
        {"temperature", req.temperature},
        {"top_k",       req.topK},
        {"top_p",       req.topP},
        {"min_p",       req.minP},
        {"repeat_penalty", req.repeatPenalty},
        {"presence_penalty", req.presencePenalty},
        {"frequency_penalty", req.frequencyPenalty},
        {"seed",        req.seed},
        {"repeat_last_n", req.repeatLastN},
        {"max_tokens",  req.maxTokens},
        {"stream",      req.stream},
        {"stream_options", {
            {"include_usage", true}
        }},
    };
    if (!req.tools.empty()) {
        nlohmann::json tools = nlohmann::json::array();
        for (const auto& t : req.tools) {
            // ИСПРАВЛЕНИЕ: Добавлена обертка "type": "function"
            tools.push_back({
                {"type", "function"},
                {"function", {
                    {"name", t.name}, 
                    {"description", t.description}, 
                    {"parameters", t.parameters}
                }}
            });
        }
        body["tools"] = tools;
    }
    return body;
}

} // namespace

OpenAiCompatBackend::OpenAiCompatBackend(std::shared_ptr<HttpTransport> transport)
    : m_transport(std::move(transport)) {}

bool OpenAiCompatBackend::StreamChat(const Request&     req,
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
        spdlog::error("[OpenAiCompatBackend] HTTP {} (request={}B) — {}",
                      status, body_str.size(),
                      body_str.substr(0, 500));
        return false;
    }

    SseParser parser;
    bool done = false;
    while (!buffer.empty() && !done) {
        if (!parser.Feed(buffer, cb)) {
            spdlog::warn("[OpenAiCompatBackend] SSE parse aborted");
            return false;
        }
        // Feed не удаляет частичную строку без '\n'. httplib доставляет ВЕСЬ
        // поток синхронно до возврата PostJsonStream, так что больше данных
        // не придёт — оставляем хвост и закрываем поток.
        if (!buffer.empty()) {
            done = true;
            break;
        }
    }
    parser.Finish(cb);

    outError.clear();
    return true;
}

TokenCount OpenAiCompatBackend::CountTokens(const Request& req)
{
    if (!m_transport) {
        TokenCount rc;
        rc.error = "no transport";
        return rc;
    }

    const Endpoint& ep = m_transport->GetEndpoint();

    nlohmann::json body = BuildBody(req);
    body["max_tokens"]  = 1;
    body["stream"]      = false;
    const std::string body_str = body.dump();

    std::string responseBody;
    std::string outError;
    const HttpResponse res = m_transport->PostJson(ep.tokenCountPath.empty() ? ep.chatPath : ep.tokenCountPath, body);
    if (!res.ok) {
        spdlog::warn("[OpenAiCompatBackend] CountTokens: HTTP {} ({}B)", res.status, res.body.size());
        TokenCount rc;
        rc.ok     = false;
        rc.error  = res.error;
        return rc;
    }

    try {
        auto j = nlohmann::json::parse(res.body);
        if (j.contains("usage") && j["usage"].contains("prompt_tokens")) {
            TokenCount rc;
            rc.ok           = true;
            rc.promptTokens = j["usage"]["prompt_tokens"].get<int>();
            return rc;
        }
    } catch (const std::exception& e) {
        spdlog::warn("[OpenAiCompatBackend] CountTokens: parse error: {}", e.what());
    }
    return TokenCount{};
}

std::vector<std::string> OpenAiCompatBackend::ListModels()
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
        spdlog::warn("[OpenAiCompatBackend] ListModels: parse error: {}", e.what());
    }
    return out;
}

} // namespace SHam::Llm::Backends
