#pragma once

#include "ITool.h"

namespace SHam::Systems {

class DeleteFileTool : public ITool {
public:
    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;
};

} // namespace SHam::Systems
