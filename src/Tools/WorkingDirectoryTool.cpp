#include "Tools/WorkingDirectoryTool.h"

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string WorkingDirectoryTool::getName() const { return "working_directory"; }

std::string WorkingDirectoryTool::getDescription() const {
    return "Переключает рабочую директорию агента (все относительные пути "
           "чтение/запись/перечисление файлов пойдут из неё). Аргументы: "
           "{\"path\": \"D:/work/proj\"} (относительно home или абсолютный).";
}

nlohmann::json WorkingDirectoryTool::getParameters() const {
    nlohmann::json pathProp = {
        {"type", "string"},
        {"description", "Путь папки относительно home или абсолютный"}
    };
    nlohmann::json props = {{"properties", pathProp}};
    nlohmann::json required = {{"required", {"path"}}};
    return {
        {"type", "object"},
        {"properties", props},
        {"required", required}
    };
}

std::string WorkingDirectoryTool::execute(const nlohmann::json& args) const {
    std::string target;
    if (args.contains("path") && args.at("path").is_string()) {
        target = args.at("path").get<std::string>();
    }

    const auto home = m_wd.ExeDir();
    if (!m_wd.Set(target, home)) {
        spdlog::warn("[working_directory] Отклонено переключение на '{}'", target);
        return "Error: cannot switch to '" + target + "' (path is empty, does not exist, escapes the "
               "home directory, or is not a directory)";
    }
    spdlog::info("[working_directory] Переключено на '{}'", m_wd.ToUtf8());
    return "OK: switched to '" + m_wd.ToUtf8() + "'";
}

} // namespace SHam::Systems
