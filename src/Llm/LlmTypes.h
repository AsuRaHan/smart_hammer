#pragma once

// ============================================================================
// LlmTypes.h — общие типы нового LLM-слоя.
//
// Цель: вынести из LlmClient всё, что НЕ зависит от конкретного API.
// Только структуры данных и чистые интерфейсы — без httplib.
//
// Ветка: feature/llm-engine-decomposition
// Старый src/Systems/LlmClient.* НЕ трогаем — он остаётся рабочим.
// ============================================================================

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace SHam::Llm {

// ── Описание инструмента для модели (OpenAI function-calling формат) ────────
struct ToolSpec {
    std::string   name;
    std::string   description;
    nlohmann::json parameters;
};

// ── Один кусок стримируемого ответа ───────────────────────────────────────
enum class ChunkKind {
    Content,      // обычный текст ответа
    Reasoning,    // reasoning/thinking-канал
    ToolCall,     // начало/продолжение вызова инструмента
    Usage,        // метрики токенов
    Done,         // поток завершён
    Error         // ошибка (после неё поток закрывается)
};

struct ToolCallDelta {
    std::string id;
    std::string name;        // может прийти пустым в продолжении
    std::string arguments;   // JSON-фрагмент
    int         index = 0;   // для параллельных вызовов
};

struct Chunk {
    ChunkKind      kind = ChunkKind::Content;
    std::string    text;
    ToolCallDelta  toolCall;
    nlohmann::json usage;   // для ChunkKind::Usage
    std::string    error;   // для ChunkKind::Error
};

// ── Запрос к модели (независим от формата API) ────────────────────────────
struct Request {
    std::string           model;
    std::string           systemPrompt;
    nlohmann::json        messages;   // канонический OpenAI-формат
    std::vector<ToolSpec> tools;
    int                   maxTokens   = 0;
    double                temperature = 0.7;
    int                   topK        = 40;
    double                topP        = 0.95;
    double                minP        = 0.05;
    double                repeatPenalty     = 1.0;
    double                presencePenalty  = 0.0;
    double                frequencyPenalty = 0.0;
    int                   seed        = -1;
    int                   repeatLastN = 64;
    bool                  stream      = true;
    bool                  cachePrompt = true;   // LLM-совместимый флаг cache_prompt
    int                   idSlot      = -1;     // слот KV-кэша (-1 = не передавать)
};

// ── Результат подсчёта токенов ─────────────────────────────────────────────
struct TokenCount {
    int         promptTokens = 0;
    bool        ok           = false;
    std::string error;
    int         n_ctx        = 0;   // размер окна модели (нормализовано к токенам)
    int         used         = 0;   // токенов в промпте (prompt tokens)
    int         pct          = 0;   // 0..100, (used / n_ctx) * 100
};

// ── Конфигурация транспорта (HTTP-слой) ───────────────────────────────────
struct Endpoint {
    std::string scheme            = "http";
    std::string host;
    int         port              = 80;
    std::string pathPrefix;                        // "/api/v1" и т.п.
    std::string chatPath          = "/v1/chat/completions";
    std::string modelsPath        = "/v1/models";
    std::string tokenCountPath;                   // пусто → используется chatPath
    std::string authHeader        = "Authorization";
    std::string authPrefix        = "Bearer ";
    std::string apiKey            = "";
    std::vector<std::pair<std::string, std::string>> extraHeaders;
    int         timeoutSec        = 120;
    int         connectTimeoutSec = 10;
};

// ── Callback-потоки (аналог DeltaHandler/ToolCallHandler в LlmClient) ─────
// StreamCallback возвращает false, когда приёмчик должен оборвать HTTP-поток
// (кнопка «Стоп» / stop_token / loop / повреждённый SSE). false → обрыв.
using StreamCallback = std::function<bool(const Chunk&)>;
using ErrorCallback  = std::function<void(const std::string&)>;

} // namespace SHam::Llm
