#pragma once

#include "ITool.h"

#include <string>

namespace SHam::Systems {

// Read-only доступ к GitHub через REST API v3.
//
// Зачем: агент должен уметь сам искать библиотеки, читать README и исходники
// чужих репозиториев, чтобы не выдумывать API из головы.
//
// Что НЕ умеет (сознательно): push, создавать/комментировать issues и PR,
// менять что-либо. Только чтение. Токен нужен только для rate-limit'а
// (60 req/h анонимно vs 5000 req/h с токеном) и для приватных репозиториев.
class GitHubTool final : public ITool {
public:
    GitHubTool(std::string token   = {},
               std::string baseUrl = "https://api.github.com");

    std::string    getName() const override;
    std::string    getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string    execute(const nlohmann::json& args) const override;

private:
    std::string m_token;
    std::string m_baseUrl;
};

} // namespace SHam::Systems