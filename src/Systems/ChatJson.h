#pragma once

#include "Systems/ChatStore.h"

#include <nlohmann/json.hpp>

#include <string_view>

namespace SHam::Systems {

// Единая JSON-сериализация StoredMessage для HTTP GET /api/chats/:id и WS chat_history.
// Так reasoning/tools отдаются во всех каналах одинаково — без рассинхрона между двумя копипастами.
// uploadsPrefix — то, что приклеивается к путям вложений для URL клиента (обычно "/uploads/").
nlohmann::json MessageToJson(const StoredMessage& m,
                             std::string_view    uploadsPrefix = "/uploads/");

} // namespace SHam::Systems
