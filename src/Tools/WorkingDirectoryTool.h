#pragma once

#include "ITool.h"
#include "Core/WorkingDirectory.h"

namespace SHam::Systems {

using Core::WorkingDirectory;

// Переключает рабочую директорию агента. Все относительные пути
// (чтение/запись/перечисление файлов) пойдут из неё.
// Аргументы: {"path": "D:/work/proj"} (относительно «дома» или абсолютный).
class WorkingDirectoryTool : public ITool {
public:
    explicit WorkingDirectoryTool(WorkingDirectory& wd) : m_wd(wd) {}

    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;

private:
    WorkingDirectory& m_wd;
};

} // namespace SHam::Systems
