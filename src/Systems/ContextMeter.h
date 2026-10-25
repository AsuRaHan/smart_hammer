#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include "Systems/ChatStore.h"

// ── ContextMeter ────────────────────────────────────────────────────────────
//
// Аналог счётчика «заполнения KV-cache» из llama.cpp (Usage widget).
//
// В llama.cpp процент = used_cells / kv_size = current_position / n_ctx,
// где kv_size == n_ctx — размер окна модели. То же самое здесь:
//   used   = число токенов в текущем промпте (system + история + input + tools)
//   n_ctx  = размер окна модели
//   pct    = used / n_ctx
//
// Точный подсчёт токенов (used) делается в LlmClient::CountPromptTokens через
// /v1/chat/completions (llama.cpp не реализовал /v1/tokenize → 404).
// ContextMeter здесь — это: окно модели (n_ctx), запас (safety_margin),
// лимит тримминга истории (MaxTokens) и грубый ApproxTokens как запасной вариант
// для diag, когда точный подсчёт недоступен.
//
// Конструктор получает n_ctx/model — с ними же работает LlmClient.
// ParseBaseUrl — shared с LlmClient (friend), чтобы не дублировать парсинг URL.
//
// Публичный API — только чтение (thread-safe через atomic), чтобы UI мог
// опрашивать его между ходами без блокировок.
//
namespace SHam::Systems {

struct ContextUsage {
    int    n_ctx = 0;           // размер окна модели (нормализовано к токенам)
    int    used  = 0;           // токенов в текущем промпте (prompt tokens)
    int    pct   = 0;           // 0..100, (used / n_ctx) * 100
    std::string model;          // имя модели
    bool   ok    = false;       // true, если данные актуальны (был успешный запрос)
};

class ContextMeter final {
public:
    // По умолчанию: неизвестное окно (n_ctx=0), данные недоступны.
    ContextMeter() = default;

    explicit ContextMeter(int n_ctx_tokens, std::string model,
                          const std::string& base_url = "",
                          const std::string& api_key = "");

    // Лимит тримминга истории (n_ctx - safety_margin). 0 = тримминг выключен.
    int MaxTokens() const { return m_n_ctx_tokens - m_safety_margin; }

    // Прогрессивное приближение без HTTP: 1 латинский/кирилльный символ ≈ 4 байта ≈ 1 токен.
    // Используется как запасной вариант для diag, когда точный подсчёт недоступен.
    static int ApproxTokens(const std::vector<StoredMessage>& history,
                            const std::string& system,
                            const std::string& input);

    // Для UI-виджета: snapshot последнего расчёта.
    ContextUsage Snapshot() const { return m_usage; }

    int GetNCtx() const { return m_n_ctx_tokens; }

private:
    friend class LlmClient;

    int m_n_ctx_tokens;
    int m_safety_margin = 0;
    mutable ContextUsage m_usage;

    // Конфигурация окна модели.
    std::string m_base_url;
    std::string m_api_key;
    std::string m_model;

    bool ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
                      int& port, std::string& pathPrefix) const;
};

} // namespace SHam::Systems
