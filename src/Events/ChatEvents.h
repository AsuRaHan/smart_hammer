#pragma once

#include <string>

namespace SHam::Events {

struct ChatMessage {
    std::string clientId;
    std::string chatId;
    std::string text;
};

struct ChatDelta {
    std::string clientId;
    std::string chatId;
    std::string text;
};

struct ChatResponse {
    std::string clientId;
    std::string chatId;
    std::string text;
    bool        isError = false;
};

// Список чатов изменился — WebSocketServer рассылает свежий список всем клиентам.
struct ChatListChanged {};

} // namespace SHam::Events