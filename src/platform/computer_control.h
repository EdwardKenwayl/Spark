#pragma once

#include "core/common.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace spark {

struct ComputerAction {
    std::string type;
    std::string button = "left";
    std::string text;
    std::vector<std::string> keys;
    std::vector<std::pair<int, int>> path;
    int x = 0;
    int y = 0;
    int scroll_x = 0;
    int scroll_y = 0;
    int wait_ms = 1000;
};

struct ComputerScreen {
    int pixel_width = 0;
    int pixel_height = 0;
    int coordinate_width = 0;
    int coordinate_height = 0;
    int origin_x = 0;
    int origin_y = 0;
    std::vector<uint8_t> rgb;
};

std::string ComputerUseAvailability();
Result<ComputerScreen> CaptureComputerScreen();
Result<void> ExecuteComputerAction(const ComputerAction& action, const ComputerScreen& screen);

}  // namespace spark
