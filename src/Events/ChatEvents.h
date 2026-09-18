#pragma once

#include <string>

namespace SHam::Events {

// WebSocketServer эмитит, когда клиент прислал сообщение в чат.
struct ChatMessage {
    std::string clientId;
    std::string text;
};

// AgentSystem эмитит на каждый чанк стрима.
// Первый чанк может быть с пустым text — это сигнал «начал думать».
struct ChatDelta {
    std::string clientId;
    std::string text;
};

// Финальное сообщение (или ошибка).
// Если шёл стриминг — text пустой, клиент просто «закрывает» живой пузырь.
// Если стриминга не было (echo-режим, ошибка) — text содержит полный ответ.
struct ChatResponse {
    std::string clientId;
    std::string text;
    bool        isError = false;
};

} // namespace SHam::Events