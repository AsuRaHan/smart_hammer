#include "Tools/GetTimeTool.h"

#include <ctime>
#include <iomanip>
#include <sstream>
#include <string>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string GetTimeTool::getName() const { return "get_time"; }

std::string GetTimeTool::getDescription() const {
    return "Возвращает текущее локальное время и/или дату.\n"
           "По умолчанию (без аргументов) возвращает только текущее время в формате ЧЧ:ММ:СС.\n"
           "Чтобы получить дату, передай параметр format: \"date\" или \"datetime\".";
}

nlohmann::json GetTimeTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"format", {
                {"type", "string"},
                {"enum", nlohmann::json::array({"time", "date", "datetime"})},
                {"description", "Формат вывода: 'time' — только время (по умолчанию), "
                                "'date' — только дата (ГГГГ-ММ-ДД), 'datetime' — дата и время."}
            }}
        }},
        {"required", nlohmann::json::array()}
    };
}

std::string GetTimeTool::execute(const nlohmann::json& args) const {
    std::string fmt = "time";
    if (args.is_object() && args.contains("format") && args.at("format").is_string()) {
        fmt = args.at("format").get<std::string>();
    }

    const auto t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif

    std::ostringstream o;
    if (fmt == "date") {
        o << std::put_time(&tm, "%Y-%m-%d");
    } else if (fmt == "datetime") {
        o << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");
    } else {
        o << std::put_time(&tm, "%H:%M:%S");
    }
    return o.str();
}

} // namespace SHam::Systems
