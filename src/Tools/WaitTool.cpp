#include "Tools/WaitTool.h"

#include <chrono>
#include <thread>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string WaitTool::getName() const { return "wait_tool"; }

std::string WaitTool::getDescription() const {
    return "Засыпает на указанное число секунд (float). Не прерывается: ждёт целиком. "
           "Используется, чтобы подождать после запуска долгой операции (например, компиляции), "
           "или синхронизироваться по времени. Возвращает фактически отработанное время в секундах.";
}

nlohmann::json WaitTool::getParameters() const {
    return {
        {"type", "object"},
        {
            "properties",
                {
                    {"seconds",
                        {
                            {"type", "number"},
                            {"description", "Время сна в секундах (float). Должно быть > 0."}
                        }
                    }
                }
        },
        {"required", {std::string("seconds")}}
    };
}

std::string WaitTool::execute(const nlohmann::json& args) const {
    // Валидация аргументов.
    if (!args.contains("seconds") || !args.at("seconds").is_number()) {
        return "Ошибка: нужен параметр 'seconds' (число).";
    }
    const double seconds = args.at("seconds").get<double>();
    if (seconds <= 0.0) {
        return "Ошибка: 'seconds' должно быть больше 0.";
    }
    if (seconds > 86400.0) {
        spdlog::warn("[WaitTool] очень долгий сон {} сек", seconds);
    }

    const auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    const auto end = std::chrono::steady_clock::now();

    const auto ms = std::chrono::duration<double>(end - start).count();
    spdlog::info("[WaitTool] проспит {:.2f} сек (запрошено {:.2f} сек)", ms, seconds);
    return "Подошёл+" + std::to_string(ms);
}

} // namespace SHam::Systems
