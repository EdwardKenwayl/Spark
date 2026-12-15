#pragma once

#include "core/tools.h"
#include "platform/computer_control.h"

namespace spark {

Result<std::vector<ComputerAction>> ParseComputerActions(const std::string& arguments_json);
ToolExecutionResult ExecuteComputerUse(const std::string& arguments_json, const ToolContext& context);

}  // namespace spark
