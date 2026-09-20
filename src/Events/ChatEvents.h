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

} // namespace SHam::Events