#include "Llm/HttpTransport.h"

#include <httplib.h>
#include <spdlog/spdlog.h>

namespace SHam::Llm {

HttpTransport::HttpTransport(Endpoint endpoint)
    : m_endpoint(std::move(endpoint)) {}

const Endpoint& HttpTransport::GetEndpoint() const { return m_endpoint; }

std::map<std::string, std::string> HttpTransport::BuildHeaders() const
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
    httplib::Client cli(m_endpoint.scheme, m_endpoint.host, m_endpoint.port);
    cli.set_connection_timeout(m_endpoint.connectTimeoutSec, 0);
    cli.set_read_timeout(m_endpoint.timeoutSec, 0);

    auto res = cli.Post(path, BuildHeaders(), body.dump(),
                        "application/json",
                        [](const char*, std::size_t) -> bool { return true; });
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
    httplib::Client cli(m_endpoint.scheme, m_endpoint.host, m_endpoint.port);
    cli.set_connection_timeout(m_endpoint.connectTimeoutSec, 0);
    cli.set_read_timeout(m_endpoint.timeoutSec, 0);
    cli.set_write_timeout(30, 0);

    auto res = cli.Post(path, BuildHeaders(), body.dump(),
                        "application/json", onChunk);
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
    httplib::Client cli(m_endpoint.scheme, m_endpoint.host, m_endpoint.port);
    cli.set_connection_timeout(m_endpoint.connectTimeoutSec, 0);
    cli.set_read_timeout(m_endpoint.timeoutSec, 0);

    auto res = cli.Get(path, BuildHeaders(), [](const char*, std::size_t) -> bool { return true; });
    HttpResponse out;
    out.status = res ? res->status : 0;
    out.body   = res ? std::move(res->body) : std::string();
    out.ok     = (res && res->status == 200);
    if (!out.ok)
        out.error = "HTTP " + std::to_string(out.status);
    return out;
}

} // namespace SHam::Llm
