#pragma once

#include "ITool.h"
#include "Core/Config.h"
#include "Core/WorkingDirectory.h"
#include "../RepoMap/RepoMap.h"

#include <string>

namespace SHam::Systems {

// Строит/рендерит Aider-style карту C++-структуры проекта (через tree-sitter)
// и вставляет её как статический контекст в промпт модели.
//
// path — подпуть относительно текущей рабочей директории (WorkingDirectory).
// По умолчанию "." = весь рабочий проект.
class RepoMapTool final : public ITool {
public:
    explicit RepoMapTool(Core::WorkingDirectory& wd, Core::Config* cfg);

    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;

private:
    Core::WorkingDirectory& m_wd;
    Core::Config*     m_config;
};

} // namespace SHam::Systems
