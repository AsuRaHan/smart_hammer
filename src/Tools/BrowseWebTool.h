#pragma once

#include "ITool.h"
#include <string>

namespace SHam::Systems {

class BrowseWebTool : public ITool {
public:
    std::string getName() const override;
    std::string getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string execute(const nlohmann::json& args) const override;
};

} // namespace SHam::Systems
