#include "Llm/HttpTransport.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Llm {

// Склеивает pathPrefix + path без дублирования слэшей:
//   prefix="/v1", path="/chat/completions"  -> "/v1/chat/completions"
//   prefix="/v1", path="/v1/chat/completions" -> "/v1/chat/completions"
//   prefix="/v1/", path="/chat/completions"  -> "/v1/chat/completions"
std::string HttpTransport::ResolvePath(const std::string& path) const
{
    const std::string prefix = m_endpoint.pathPrefix;
    if (prefix.empty()) return path;

    // Нормализуем «хвостовой» слэш в префиксе.
    std::string pre = prefix;
    if (!pre.empty() && pre.back() == '/')
        pre.pop_back();

    if (path.empty()) return pre;

    const std::string rel = path;
    std::string out = pre;
    if (rel.front() == '/')
        out += rel;
    else
        out += '/' + rel;
    return out;
}

std::map<std::string, std::string> HttpTransport::BuildHeaders() const
{
    std::map<std::string, std::string> headers;
    
    // Отправляем заголовок ТОЛЬКО если есть непустой API-ключ!
    if (!m_endpoint.authHeader.empty() && !m_endpoint.apiKey.empty()) {
        headers[m_endpoint.authHeader] = m_endpoint.authPrefix + m_endpoint.apiKey;
    }
    
    for (const auto& kv : m_endpoint.extraHeaders)
        headers[kv.first] = kv.second;
        
    return headers;
}

// Конвертирует std::map<string,string> в httplib::Headers (в т.ч. с игнором
// дублей по имени и приведением ключей к canonical-форме).
static httplib::Headers ToHeaders(const std::map<std::string, std::string>& in)
{
    httplib::Headers out;
    for (const auto& kv : in)
        out.emplace(kv.first, kv.second);
    return out;
}

HttpTransport::HttpTransport(Endpoint endpoint)
    : m_endpoint(std::move(endpoint)) {}

HttpResponse HttpTransport::PostJson(const std::string& path,
                                     const nlohmann::json& body) const
{
    const std::string url = m_endpoint.scheme + "://" + m_endpoint.host + ":" + std::to_string(m_endpoint.port);
    httplib::Client cli(url);
    cli.set_connection_timeout(m_endpoint.connectTimeoutSec, 0);
    cli.set_read_timeout(m_endpoint.timeoutSec, 0);

    const httplib::Headers headers = ToHeaders(BuildHeaders());
    auto res = cli.Post(ResolvePath(path), headers, body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    HttpResponse out;
    out.status = res ? res->status : 0;
    out.body   = res ? std::move(res->body) : std::string();
    out.ok     = (res && res->status == 200);
    if (!out.ok)
        out.error = "HTTP " + std::to_string(out.status);
    return out;
}

int HttpTransport::PostJsonStream(const std::string&              path,
                                  const nlohmann::json&            body,
                                  const std::function<bool(const char*, std::size_t)>& onChunk,
                                  std::string&                    outError) const
{
    const std::string url = m_endpoint.scheme + "://" + m_endpoint.host + ":" + std::to_string(m_endpoint.port);
    httplib::Client cli(url);
    cli.set_connection_timeout(m_endpoint.connectTimeoutSec, 0);
    cli.set_read_timeout(m_endpoint.timeoutSec, 0);
    cli.set_write_timeout(30, 0);

    const httplib::Headers headers = ToHeaders(BuildHeaders());
    auto res = cli.Post(ResolvePath(path), headers, body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json",
        [&](const char* data, size_t data_length) -> bool {
            return onChunk(data, data_length);
        });
    if (!res) {
        spdlog::warn("[HttpTransport] POST {} failed: {}", path, httplib::to_string(res.error()));
        outError = "transport error: " + httplib::to_string(res.error());
    } else if (res->status != 200) {
        spdlog::warn("[HttpTransport] POST {} -> HTTP {}", path, res->status);
        // Тело ответа (если есть) — текст ошибки сервера, обрезаем до 512 байт.
        std::string body = res->body;
        if (body.size() > 512) body = body.substr(0, 512);
        outError = ("HTTP " + std::to_string(res->status) + ": " + body).substr(0, 512);
    }
    return res ? res->status : 0;
}

HttpResponse HttpTransport::Get(const std::string& path) const
{
    const std::string url = m_endpoint.scheme + "://" + m_endpoint.host + ":" + std::to_string(m_endpoint.port);
    httplib::Client cli(url);
    cli.set_connection_timeout(m_endpoint.connectTimeoutSec, 0);
    cli.set_read_timeout(m_endpoint.timeoutSec, 0);

    const httplib::Headers headers = ToHeaders(BuildHeaders());
    auto res = cli.Get(ResolvePath(path), headers);
    HttpResponse out;
    out.status = res ? res->status : 0;
    out.body   = res ? std::move(res->body) : std::string();
    out.ok     = (res && res->status == 200);
    if (!out.ok)
        out.error = "HTTP " + std::to_string(out.status);
    return out;
}

} // namespace SHam::Llm
