#pragma once

#include <filesystem>
#include <string>

#include "Core/System.h"

namespace SHam::Server {

// Конфигурация HTTP-сервера. Читается из Core::Config (секция http.*).
struct HttpConfig {
    bool    enabled = true;
    std::string host = "0.0.0.0";
    int      port   = 8080;
    std::filesystem::path root;   // относительный путь из config ("web")
    std::filesystem::path uploadsRoot; // относительный путь из config ("data/chats")

    // Результат разрешённого пути. empty → ошибка.
    std::filesystem::path ResolveRoot(const std::filesystem::path& home) const;
    std::filesystem::path ResolveUploadsRoot(const std::filesystem::path& home) const;
};

// Проверяет и читает секцию http.* из Core::Config. Возвращает HttpConfig.
// Invalid port → логирует ошибку и возвращает пустой HttpConfig (port=0).
HttpConfig LoadHttpConfig(Core::Config& cfg);

} // namespace SHam::Server
