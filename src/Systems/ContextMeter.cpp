#include "Systems/ContextMeter.h"

#include <algorithm>
#include <string>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

ContextMeter::ContextMeter(int n_ctx_tokens, std::string model,
                           const std::string& base_url,
                           const std::string& api_key)
    : m_n_ctx_tokens(n_ctx_tokens > 0 ? n_ctx_tokens : 262144),
      m_base_url(base_url),
      m_api_key(api_key),
      m_model(model),
      m_usage(0, 0, 0, model, false)
{}

int ContextMeter::ApproxTokens(const std::vector<StoredMessage>& history,
                               const std::string& system,
                               const std::string& input)
{
    // Фолбэк без HTTP: 1 латинский/кирилльный символ ≈ 4 байта ≈ 1 токен.
    // Грубо, но лучше, чем «байтов в diag». system + история + input.
    std::size_t bytes = system.size();
    for (const auto& m : history)
        bytes += m.content.size() + m.reasoning.size();
    bytes += input.size();
    return static_cast<int>(bytes / 4);
}

bool ContextMeter::ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
                                int& port, std::string& pathPrefix) const
{
    // Shared с LlmClient::ParseBaseUrl — тот же парсинг host:port[:path] из URL.
    scheme = "http";
    host.clear();
    port = 80;
    pathPrefix.clear();

    std::string u = url;
    if (auto p = u.find("://"); p != std::string::npos) {
        scheme = u.substr(0, p);
        u = u.substr(p + 3);
    }
    if (auto s = u.find('/'); s != std::string::npos) {
        pathPrefix = u.substr(s);
        u = u.substr(0, s);
    }
    if (auto c = u.find(':'); c != std::string::npos) {
        host = u.substr(0, c);
        try { port = std::stoi(u.substr(c + 1)); }
        catch (...) { return false; }
    } else {
        host = u;
        port = (scheme == "https") ? 443 : 80;
    }
    return !host.empty();
}

} // namespace SHam::Systems
