#pragma once

#include "ITool.h"

namespace SHam::Systems {

// Поиск файлов по glob-паттерну (например "*.cpp", "src/*Tool.h").
// Рекурсивно перебирает файлы от корня проекта, сопоставляет путь с
// glob через преобразование в регулярное выражение.
class FileGlobSearchTool : public ITool {
public:
    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;

private:
    static std::string globToRegex(const std::string& glob);
};

} // namespace SHam::Systems
