#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace SHam::Systems {

// Абстрактный инструмент, доступный агенту.
//
// Конкретные тулы живут в отдельных файлах по одному на класс
// (src/Systems/Tools/*Tool.{h,cpp}) — так каждый инструмент легко читать,
// тестировать и править независимо от остальных.
class ITool {
public:
    virtual ~ITool() = default;

    // Имя инструмента в вызовах модели (например, "read_file").
    virtual std::string getName() const = 0;

    // Описание «когда и зачем использовать» для модели.
    virtual std::string getDescription() const = 0;

    // JSON-схема параметров (OpenAI function-tools format).
    virtual nlohmann::json getParameters() const = 0;

    // Самище: аргументы (JSON) → строка результата.
    // TODO: снять const — у тулов в будущем может появиться кэш/состояние.
    virtual std::string execute(const nlohmann::json& args) const = 0;
};

} // namespace SHam::Systems
