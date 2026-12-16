#pragma once

#include <string>
#include <vector>

namespace SHam::Events {

enum class DeltaKind { Content, Reasoning };

struct ChatMessage {
    std::string clientId;
    std::string chatId;
    std::string text;
    // Картинки из UI (Vision): массив data-URL, готовы к отправке в модель.
    std::vector<std::string> images;
};

struct ChatDelta {
    std::string clientId;
    std::string chatId;
    std::string text;
    DeltaKind   kind = DeltaKind::Content;
};

// Модель решила вызвать инструмент.
struct ChatToolCall {
    std::string clientId;
    std::string chatId;
    std::string callId;       // id от модели, нужен для ответа
    std::string name;
    std::string arguments;    // JSON-строка
};

// Результат выполнения инструмента.
struct ChatToolResult {
    std::string clientId;
    std::string chatId;
    std::string callId;
    std::string name;
    std::string result;
};

struct ChatResponse {
    std::string clientId;
    std::string chatId;
    std::string text;
    std::string reasoning;
    bool        isError = false;
};

struct ChatListChanged {};

// Заполнение окна модели (ContextMeter / Usage widget).
// Приходит один раз на новый ход агента — сколько токенов промпта (system +
// история + ввод) занимает из n_ctx (аналог KV-cache occupancy в llama.cpp).
// Поле pct — 0..100. ok=false и n_ctx=0 — метрика недоступна (прокси режет
// /v1/tokenize или n_ctx не задан); pct тогда 0.
struct ChatUsage {
    std::string clientId;
    std::string chatId;
    int    n_ctx  = 0;   // размер окна модели (нормализовано к токенам)
    int    used   = 0;   // токенов в промпте (prompt tokens)
    int    pct    = 0;   // 0..100, (used / n_ctx) * 100
    bool   ok     = false;  // данные актуальны (успешный расчёт)
};

// Событие от клиента "Стоп". Приходит по WebSocket (тип stop) — просит прервать
// текущее выполнение агента. Обработка: AgentSystem ставит atomic-флаг и разбуживает воркер,
// но НЕ выходит из цикла — агент продолжает ловить новые сообщения после этого.
struct ChatStop {
    std::string clientId;
    std::string chatId;
};

// Запрос HITL на подтверждение опасного инструмента. Эмитится AgentSystem, когда
// ApprovalManager блокирует воркер-поток (IsApprovedForTool → m_notify). WebSocketServer
// пробрасывает его в браузер; пользователь решает "разрешить / разрешить в чате / отклонить".
struct ChatToolApprovalRequest {
    std::string clientId;
    std::string chatId;
    std::string callId;
    std::string name;
    std::string arguments;
};

} // namespace SHam::Events