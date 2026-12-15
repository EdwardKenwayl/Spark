#include "core/computer_use.h"

#include "platform/clock.h"
#include "platform/computer_control.h"
#include "platform/filesystem.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <thread>

namespace spark {
namespace {

constexpr size_t kMaxActions = 32;
constexpr uint64_t kMaxScreenshotPixels = 16000000;
constexpr int kMaxScreenshotDimension = 1600;

std::string StringValue(const nlohmann::json& value, const char* field, std::string fallback = {}) {
    const auto item = value.find(field);
    return item != value.end() && item->is_string() ? item->get<std::string>() : std::move(fallback);
}

bool ReadInteger(const nlohmann::json& value, const char* field, int* output) {
    const auto item = value.find(field);
    if (item == value.end() || !item->is_number_integer()) return false;
    const int64_t number = item->get<int64_t>();
    if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) return false;
    *output = static_cast<int>(number);
    return true;
}

Result<int> RequiredCoordinate(const nlohmann::json& value, const char* field) {
    int coordinate = 0;
    if (!ReadInteger(value, field, &coordinate) || coordinate < 0)
        return Result<int>::Failure(std::string(field) + " must be a nonnegative integer");
    return Result<int>::Success(coordinate);
}

std::pair<int, int> ScreenshotSize(int width, int height) {
    const double scale = std::min(1.0, static_cast<double>(kMaxScreenshotDimension) /
                                          std::max(width, height));
    return {std::max(1, static_cast<int>(width * scale)),
            std::max(1, static_cast<int>(height * scale))};
}

Result<std::vector<uint8_t>> EncodePng(const std::vector<uint8_t>& rgb, int width, int height) {
    if (width <= 0 || height <= 0 ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > kMaxScreenshotPixels ||
        rgb.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 3) {
        return Result<std::vector<uint8_t>>::Failure("invalid desktop screenshot pixel buffer");
    }
    const auto [output_width, output_height] = ScreenshotSize(width, height);
    std::vector<uint8_t> scanlines;
    scanlines.reserve((static_cast<size_t>(output_width) * 3 + 1) * output_height);
    for (int y = 0; y < output_height; ++y) {
        scanlines.push_back(0);
        const int source_y = static_cast<int>(static_cast<int64_t>(y) * height / output_height);
        for (int x = 0; x < output_width; ++x) {
            const int source_x = static_cast<int>(static_cast<int64_t>(x) * width / output_width);
            const size_t offset = (static_cast<size_t>(source_y) * width + source_x) * 3;
            scanlines.insert(scanlines.end(), rgb.begin() + offset, rgb.begin() + offset + 3);
        }
    }

    std::vector<uint8_t> zlib{0x78, 0x01};
    size_t offset = 0;
    uint32_t adler_a = 1, adler_b = 0;
    while (offset < scanlines.size()) {
        const size_t count = std::min<size_t>(65535, scanlines.size() - offset);
        const bool final = offset + count == scanlines.size();
        zlib.push_back(final ? 1 : 0);
        const uint16_t length = static_cast<uint16_t>(count);
        const uint16_t inverse = static_cast<uint16_t>(~length);
        zlib.push_back(static_cast<uint8_t>(length));
        zlib.push_back(static_cast<uint8_t>(length >> 8));
        zlib.push_back(static_cast<uint8_t>(inverse));
        zlib.push_back(static_cast<uint8_t>(inverse >> 8));
        zlib.insert(zlib.end(), scanlines.begin() + offset, scanlines.begin() + offset + count);
        for (size_t index = offset; index < offset + count; ++index) {
            adler_a += scanlines[index];
            if (adler_a >= 65521) adler_a -= 65521;
            adler_b += adler_a;
            if (adler_b >= 65521) adler_b %= 65521;
        }
        offset += count;
    }
    const uint32_t adler = (adler_b << 16) | adler_a;
    for (int shift : {24, 16, 8, 0}) zlib.push_back(static_cast<uint8_t>(adler >> shift));

    std::vector<uint8_t> png{137, 80, 78, 71, 13, 10, 26, 10};
    const auto append_u32 = [](std::vector<uint8_t>& bytes, uint32_t number) {
        for (int shift : {24, 16, 8, 0}) bytes.push_back(static_cast<uint8_t>(number >> shift));
    };
    const auto append_chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        append_u32(png, static_cast<uint32_t>(data.size()));
        const size_t crc_start = png.size();
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), data.begin(), data.end());
        uint32_t crc = 0xffffffffu;
        for (size_t index = crc_start; index < png.size(); ++index) {
            crc ^= png[index];
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
        append_u32(png, ~crc);
    };
    std::vector<uint8_t> header;
    append_u32(header, static_cast<uint32_t>(output_width));
    append_u32(header, static_cast<uint32_t>(output_height));
    header.insert(header.end(), {8, 2, 0, 0, 0});
    append_chunk("IHDR", header);
    append_chunk("IDAT", zlib);
    append_chunk("IEND", {});
    return Result<std::vector<uint8_t>>::Success(std::move(png));
}

Result<std::string> SaveScreenshot(const ComputerScreen& screen, const std::string& directory) {
    const auto encoded = EncodePng(screen.rgb, screen.pixel_width, screen.pixel_height);
    if (!encoded.ok) return Result<std::string>::Failure(encoded.error);
    std::error_code error;
    spark::fs::create_directories(NativePath(directory), error);
    if (error) return Result<std::string>::Failure("could not create the computer-use image directory");
    static std::atomic<uint64_t> sequence{0};
    const std::string filename = "computer-use-" + std::to_string(MonotonicMillis()) + "-" +
                                 std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)) + ".png";
    const std::string path = JoinPath(directory, filename);
    const std::string bytes(reinterpret_cast<const char*>(encoded.value.data()), encoded.value.size());
    std::string write_error;
    if (!WriteFileUtf8Atomic(path, bytes, &write_error))
        return Result<std::string>::Failure("could not save the desktop screenshot: " + write_error);
    return Result<std::string>::Success(path);
}

}  // namespace

Result<std::vector<ComputerAction>> ParseComputerActions(const std::string& arguments_json) {
    nlohmann::json arguments;
    try {
        arguments = nlohmann::json::parse(arguments_json.empty() ? "{}" : arguments_json);
    } catch (const nlohmann::json::exception& error) {
        return Result<std::vector<ComputerAction>>::Failure(std::string("invalid computer-use arguments: ") + error.what());
    }
    if (!arguments.is_object() || !arguments.contains("actions") || !arguments["actions"].is_array() ||
        arguments["actions"].size() > kMaxActions) {
        return Result<std::vector<ComputerAction>>::Failure("actions must be an array containing at most 32 items");
    }

    std::vector<ComputerAction> actions;
    for (const auto& item : arguments["actions"]) {
        if (!item.is_object()) return Result<std::vector<ComputerAction>>::Failure("each action must be an object");
        ComputerAction action;
        action.type = StringValue(item, "type");
        if (action.type == "screenshot") {
            action.type = "observe";
        } else if (action.type == "move" || action.type == "click" || action.type == "double_click" ||
                   action.type == "scroll") {
            const auto x = RequiredCoordinate(item, "x");
            const auto y = RequiredCoordinate(item, "y");
            if (!x.ok) return Result<std::vector<ComputerAction>>::Failure(x.error);
            if (!y.ok) return Result<std::vector<ComputerAction>>::Failure(y.error);
            action.x = x.value;
            action.y = y.value;
            action.button = StringValue(item, "button", "left");
            if (action.type == "click" && action.button != "left" && action.button != "right" &&
                action.button != "middle" && action.button != "back" && action.button != "forward")
                return Result<std::vector<ComputerAction>>::Failure("button must be left, right, middle, back, or forward");
            if (action.type == "scroll") {
                if (!ReadInteger(item, "scroll_x", &action.scroll_x) ||
                    !ReadInteger(item, "scroll_y", &action.scroll_y) ||
                    action.scroll_x < -2400 || action.scroll_x > 2400 ||
                    action.scroll_y < -2400 || action.scroll_y > 2400)
                    return Result<std::vector<ComputerAction>>::Failure("scroll_x and scroll_y must be between -2400 and 2400");
            }
        } else if (action.type == "drag") {
            const auto path = item.find("path");
            if (path == item.end() || !path->is_array() || path->size() < 2 || path->size() > 64)
                return Result<std::vector<ComputerAction>>::Failure("drag path must contain 2 to 64 points");
            for (const auto& point : *path) {
                if (!point.is_object()) return Result<std::vector<ComputerAction>>::Failure("drag points must be objects");
                const auto x = RequiredCoordinate(point, "x");
                const auto y = RequiredCoordinate(point, "y");
                if (!x.ok) return Result<std::vector<ComputerAction>>::Failure(x.error);
                if (!y.ok) return Result<std::vector<ComputerAction>>::Failure(y.error);
                action.path.emplace_back(x.value, y.value);
            }
            action.button = StringValue(item, "button", "left");
            if (action.button != "left" && action.button != "right" && action.button != "middle")
                return Result<std::vector<ComputerAction>>::Failure("drag button must be left, right, or middle");
        } else if (action.type == "type") {
            action.text = StringValue(item, "text");
            if (action.text.empty() || action.text.size() > 8192 || !IsValidUtf8(action.text))
                return Result<std::vector<ComputerAction>>::Failure("type text must contain 1 to 8192 UTF-8 bytes");
        } else if (action.type == "keypress") {
            const auto keys = item.find("keys");
            if (keys == item.end() || !keys->is_array() || keys->empty() || keys->size() > 8)
                return Result<std::vector<ComputerAction>>::Failure("keypress keys must contain 1 to 8 key names");
            for (const auto& key : *keys) {
                if (!key.is_string() || key.get<std::string>().empty() || key.get<std::string>().size() > 32)
                    return Result<std::vector<ComputerAction>>::Failure("keypress key names must be nonempty strings");
                action.keys.push_back(key.get<std::string>());
            }
        } else if (action.type == "wait") {
            if (!ReadInteger(item, "duration_ms", &action.wait_ms) || action.wait_ms < 0 || action.wait_ms > 5000)
                return Result<std::vector<ComputerAction>>::Failure("wait duration_ms must be between 0 and 5000");
        } else {
            return Result<std::vector<ComputerAction>>::Failure("unsupported computer-use action: " + action.type);
        }
        actions.push_back(std::move(action));
    }
    return Result<std::vector<ComputerAction>>::Success(std::move(actions));
}

ToolExecutionResult ExecuteComputerUse(const std::string& arguments_json, const ToolContext& context) {
    if (context.workspace.command_approval == "deny")
        return {false, false, ToolError("computer use is disabled by workspace.command_approval")};
    const auto parsed = ParseComputerActions(arguments_json);
    if (!parsed.ok) return {false, false, ToolError(parsed.error)};
    const std::string availability = ComputerUseAvailability();
    if (!availability.empty()) return {false, false, ToolError(availability)};

    nlohmann::json arguments;
    try {
        arguments = nlohmann::json::parse(arguments_json.empty() ? "{}" : arguments_json);
    } catch (const nlohmann::json::exception&) {
        return {false, false, ToolError("invalid computer-use arguments")};
    }
    const bool has_input = std::any_of(parsed.value.begin(), parsed.value.end(), [](const ComputerAction& action) {
        return action.type != "observe" && action.type != "wait";
    });
    if (context.workspace.command_approval != "allow") {
        if (!context.approve)
            return {false, true, ToolError("computer-use approval is unavailable")};
        ApprovalRequest request{ApprovalKind::Command, "允许控制电脑？",
                                TruncateUtf8(arguments["actions"].dump(2), 4096)};
        if (!context.approve(request)) return {false, true, ToolError("computer-use actions were not approved")};
    }

    auto screen = CaptureComputerScreen();
    if (!screen.ok) return {false, has_input, ToolError(screen.error)};
    const auto view_size = ScreenshotSize(screen.value.pixel_width, screen.value.pixel_height);
    const int view_width = view_size.first;
    const int view_height = view_size.second;
    for (const ComputerAction& action : parsed.value) {
        if (context.cancellation && context.cancellation->IsCancelled())
            return {false, has_input, ToolError("computer-use actions cancelled")};
        if (action.type == "observe") continue;
        if (action.type == "wait") {
            std::this_thread::sleep_for(std::chrono::milliseconds(action.wait_ms));
            continue;
        }
        ComputerAction mapped = action;
        const auto map_x = [&](int x) {
            return static_cast<int>(static_cast<int64_t>(x) * screen.value.coordinate_width / view_width);
        };
        const auto map_y = [&](int y) {
            return static_cast<int>(static_cast<int64_t>(y) * screen.value.coordinate_height / view_height);
        };
        if ((action.type == "move" || action.type == "click" || action.type == "double_click" ||
             action.type == "scroll") && (action.x >= view_width || action.y >= view_height))
            return {false, has_input, ToolError("action coordinates are outside the screenshot")};
        mapped.x = map_x(action.x);
        mapped.y = map_y(action.y);
        for (auto& point : mapped.path) {
            if (point.first >= view_width || point.second >= view_height)
                return {false, has_input, ToolError("drag coordinates are outside the screenshot")};
            point.first = map_x(point.first);
            point.second = map_y(point.second);
        }
        const auto executed = ExecuteComputerAction(mapped, screen.value);
        if (!executed.ok) return {false, has_input, ToolError(executed.error)};
    }

    if (context.cancellation && context.cancellation->IsCancelled())
        return {false, has_input, ToolError("computer-use actions cancelled")};
    screen = CaptureComputerScreen();
    if (!screen.ok) return {false, has_input, ToolError(screen.error)};
    if (context.artifact_directory.empty())
        return {false, has_input, ToolError("computer-use screenshot storage is unavailable")};
    const auto saved = SaveScreenshot(screen.value, JoinPath(context.artifact_directory, "computer-use"));
    if (!saved.ok) return {false, has_input, ToolError(saved.error)};
    const auto [screenshot_width, screenshot_height] =
        ScreenshotSize(screen.value.pixel_width, screen.value.pixel_height);
    return {true, has_input, "Desktop screenshot attached (" + std::to_string(screenshot_width) + "x" +
                             std::to_string(screenshot_height) + ").", {saved.value}};
}

}  // namespace spark
