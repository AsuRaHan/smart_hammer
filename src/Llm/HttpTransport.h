#pragma once

// ============================================================================
// HttpTransport.h — единственное место, где живёт HTTP.
//
// Сейчас httplib-логика размазана между LlmClient::CountPromptTokens и
// LlmClient::Chat. Здесь — общий транспорт с таймаутами, retry и SSE-стримом.
//
// TODO(impl): вынести дубли из CountPromptTokens/Chat без изменения поведения.
// TODO(impl): retry с экспоненциальной паузой на 5xx/таймаутах.
// TODO(impl): поддержать https (сейчас ParseBaseUrl его разбирает, но httplib
//              без SSL-бэкенда его не обслужит).
// ============================================================================

#include "Llm/LlmTypes.h"

#include <functional>
#include <map>
#include <memory>
#include <string>

namespace SHam::Llm {

struct HttpResponse {
    int         status = 0;
    std::string body;
    bool        ok    = false;
    std::string error;
};

class HttpTransport {
public:
    explicit HttpTransport(Endpoint endpoint);

    // POST с JSON-телом. Не потоковый.
    HttpResponse PostJson(const std::string& path,
                          const nlohmann::json& body) const;

    // POST с JSON-телом, ответ приходит чанками (SSE).
    // onChunk вызывается для каждого куска; возвращает false → обрыв.
    // Возвращает HTTP-статус (0 — соединение не установлено).
    int PostJsonStream(const std::string&              path,
                       const nlohmann::json&            body,
                       const std::function<bool(const char*, std::size_t)>& onChunk,
                       std::string&                    outError) const;

    // GET для списка моделей.
    HttpResponse Get(const std::string& path) const;

    const Endpoint& GetEndpoint() const { return m_endpoint; }

    // Склеить pathPrefix и path без дублирования слэшей (избегать /v1/v1/...).
    std::string ResolvePath(const std::string& path) const;

    // Собрать заголовки (auth + extraHeaders).
    std::map<std::string, std::string> BuildHeaders() const;

private:
    Endpoint m_endpoint;
};

} // namespace SHam::Llm
