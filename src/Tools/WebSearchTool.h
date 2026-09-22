#pragma once

#include "ITool.h"

#include <string>

namespace SHam::Systems {

// Поиск информации в интернете (Serper.dev, «Google Search API»).
//
// Зачем: агенту нужен доступ к свежим знаниям и документации, которой
// нет в кодовой базе проекта. Используй для общих вопросов по программированию,
// поиска документации, разбора ошибок или информации о внешних сервисах.
//
// Не для этого: для чтения файлов/директорий проекта — читай их через
// read_file / list_directory / glob_search. Для репозиториев на GitHub —
// используй github.
class WebSearchTool final : public ITool {
public:
    // API-ключ берётся из конфига (core.web_search_api_key). Пустой ключ =
    // инструмент недоступен, модель его просто не получит в спецификации.
    explicit WebSearchTool(std::string apiKey = {});

    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;

private:
    std::string m_apiKey;
};

} // namespace SHam::Systems
