#pragma once

#include "ITool.h"

namespace SHam::Systems {

// Ждёт указанное время в секундах.
//
// Полезно, когда агент запустил долгую операцию (например, компиляцию через
// run_command) и ему нужно «подождать» перед следующим шагом — например, дать
// системе время отработать, или просто синхронизироваться по времени.
class WaitTool : public ITool {
public:
    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;
};

} // namespace SHam::Systems
