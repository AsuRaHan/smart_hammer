#include "Llm/HttpTransport.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Llm {

std::map<std::string, std::string> HttpTransport::BuildHeaders() const
{
    std::map<std::string, std::string> headers;
    if (!m_endpoint.authHeader.empty())
        headers[m_endpoint.authHeader] = m_endpoint.authPrefix;
    for (const auto& kv : m_endpoint.extraHeaders)
        headers[kv.first] = kv.second;
    return headers;
}

// Конвертирует std::map<string,string> в httplib::Headers (в т.ч. с игнором
// дублей по имени и приведением ключей к canonical-форме).
static httplib::Headers ToHeaders(const std::map<std::string, std::string>& in)
{
    httplib::Headers out;
    out.reserve(in.size());
    for (const auto& kv : in)
        out.emplace(kv.first, kv.second);
    return out;
}

HttpTransport::HttpTransport(Endpoint endpoint)
    : m_endpoint(std::move(endpoint)) {}

const Endpoint& HttpTransport::GetEndpoint() const { return m_endpoint; }
{
    std::map<std::string, std::string> headers;
    if (!m_endpoint.authHeader.empty())
        headers[m_endpoint.authHeader] = m_endpoint.authPrefix;
    for (const auto& kv : m_endpoint.extraHeaders)
        headers[kv.first] = kv.second;
    return headers;
}

HttpResponse HttpTransport::PostJson(const std::string& path,
                                     const nlohmann::json& body) const
{
    const std::string url = m_endpoint.scheme + "://" + m_endpoint.host + ":" + std::to_string(m_endpoint.port);
    httplib::Client cli(url);
    cli.set_connection_timeout(m_endpoint.connectTimeoutSec, 0);
    cli.set_read_timeout(m_endpoint.timeoutSec, 0);

    const httplib::Headers headers = ToHeaders(BuildHeaders());
    auto res = cli.Post(path, headers, body.dump(), "application/json");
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
    auto res = cli.Post(path, headers, body.dump(), "application/json");
    if (!res) {
        spdlog::warn("[HttpTransport] POST {} failed: {}", path, httplib::to_string(res.error()));
        outError = "transport error: " + httplib::to_string(res.error());
    } else if (res->status != 200) {
        spdlog::warn("[HttpTransport] POST {} -> HTTP {}", path, res->status);
        outError = "HTTP " + std::to_string(res->status);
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
    auto res = cli.Get(path, headers);
    HttpResponse out;
    out.status = res ? res->status : 0;
    out.body   = res ? std::move(res->body) : std::string();
    out.ok     = (res && res->status == 200);
    if (!out.ok)
        out.error = "HTTP " + std::to_string(out.status);
    return out;
}

} // namespace SHam::Llm
