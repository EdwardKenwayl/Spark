#include "platform/computer_control.h"

#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace spark {
namespace {

constexpr uint64_t kMaxScreenPixels = 16000000;

std::vector<CGDirectDisplayID> ActiveDisplays() {
    uint32_t count = 0;
    if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess || count == 0) return {};
    std::vector<CGDirectDisplayID> displays(count);
    if (CGGetActiveDisplayList(count, displays.data(), &count) != kCGErrorSuccess) return {};
    displays.resize(count);
    return displays;
}

CGKeyCode KeyCode(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    static const std::map<std::string, CGKeyCode> keys = {
        {"A", 0}, {"S", 1}, {"D", 2}, {"F", 3}, {"H", 4}, {"G", 5}, {"Z", 6}, {"X", 7},
        {"C", 8}, {"V", 9}, {"B", 11}, {"Q", 12}, {"W", 13}, {"E", 14}, {"R", 15},
        {"Y", 16}, {"T", 17}, {"1", 18}, {"2", 19}, {"3", 20}, {"4", 21}, {"6", 22},
        {"5", 23}, {"=", 24}, {"9", 25}, {"7", 26}, {"-", 27}, {"8", 28}, {"0", 29},
        {"]", 30}, {"O", 31}, {"U", 32}, {"[", 33}, {"I", 34}, {"P", 35}, {"ENTER", 36},
        {"RETURN", 36}, {"L", 37}, {"J", 38}, {"'", 39}, {"K", 40}, {";", 41}, {"\\", 42},
        {",", 43}, {"/", 44}, {"N", 45}, {"M", 46}, {".", 47}, {"TAB", 48}, {"SPACE", 49},
        {"BACKSPACE", 51}, {"DELETE", 51}, {"ESC", 53}, {"ESCAPE", 53}, {"META", 55},
        {"CMD", 55}, {"COMMAND", 55}, {"SHIFT", 56}, {"CAPSLOCK", 57}, {"ALT", 58},
        {"OPTION", 58}, {"CTRL", 59}, {"CONTROL", 59}, {"RIGHTSHIFT", 60}, {"RIGHTALT", 61},
        {"RIGHTCTRL", 62}, {"FN", 63}, {"F1", 122}, {"F2", 120}, {"F3", 99}, {"F4", 118},
        {"F5", 96}, {"F6", 97}, {"F7", 98}, {"F8", 100}, {"F9", 101}, {"F10", 109},
        {"F11", 103}, {"F12", 111}, {"HOME", 115}, {"PAGEUP", 116}, {"FORWARDDELETE", 117},
        {"END", 119}, {"PAGEDOWN", 121}, {"LEFT", 123}, {"RIGHT", 124}, {"DOWN", 125},
        {"UP", 126},
    };
    const auto found = keys.find(name);
    return found == keys.end() ? static_cast<CGKeyCode>(UINT16_MAX) : found->second;
}

CGEventRef MouseEvent(CGEventSourceRef source, CGEventType type, CGPoint point,
                      const std::string& button) {
    CGEventMouseButton mouse_button = kCGMouseButtonLeft;
    if (button == "right") mouse_button = kCGMouseButtonRight;
    else if (button == "middle") mouse_button = kCGMouseButtonCenter;
    return CGEventCreateMouseEvent(source, type, point, mouse_button);
}

void PostMouse(CGEventSourceRef source, CGEventType type, CGPoint point, const std::string& button,
               int click_state = 1) {
    CGEventRef event = MouseEvent(source, type, point, button);
    if (!event) return;
    CGEventSetIntegerValueField(event, kCGMouseEventClickState, click_state);
    if (button == "back" || button == "forward") {
        CGEventSetType(event, type);
        CGEventSetIntegerValueField(event, kCGMouseEventButtonNumber, button == "back" ? 3 : 4);
    }
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
}

Result<void> TypeText(CGEventSourceRef source, const std::string& text) {
    CFStringRef value = CFStringCreateWithBytes(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(text.data()), static_cast<CFIndex>(text.size()),
        kCFStringEncodingUTF8, false);
    if (!value) return Result<void>::Failure("macOS could not decode the requested UTF-8 text.");
    const CFIndex length = CFStringGetLength(value);
    std::vector<UniChar> characters(static_cast<size_t>(length));
    CFStringGetCharacters(value, CFRangeMake(0, length), characters.data());
    CFRelease(value);

    for (CFIndex start = 0; start < length; start += 20) {
        const UniCharCount count = static_cast<UniCharCount>(std::min<CFIndex>(20, length - start));
        CGEventRef down = CGEventCreateKeyboardEvent(source, 0, true);
        if (!down) return Result<void>::Failure("macOS could not create a keyboard event.");
        CGEventKeyboardSetUnicodeString(down, count, characters.data() + start);
        CGEventPost(kCGHIDEventTap, down);
        CFRelease(down);
        CGEventRef up = CGEventCreateKeyboardEvent(source, 0, false);
        if (!up) return Result<void>::Failure("macOS could not release a keyboard event.");
        CGEventPost(kCGHIDEventTap, up);
        CFRelease(up);
    }
    return Result<void>::Success();
}

}  // namespace

std::string ComputerUseAvailability() {
    if (!AXIsProcessTrusted())
        return "macOS requires Spark to have Accessibility permission in System Settings > Privacy & Security.";
    const CGDirectDisplayID main = CGMainDisplayID();
    CGImageRef probe = CGDisplayCreateImage(main);
    if (!probe)
        return "macOS requires Spark to have Screen Recording permission in System Settings > Privacy & Security.";
    CGImageRelease(probe);
    return {};
}

Result<ComputerScreen> CaptureComputerScreen() {
    const auto displays = ActiveDisplays();
    if (displays.empty()) return Result<ComputerScreen>::Failure("macOS did not report an active display.");

    CGRect bounds = CGRectNull;
    for (const CGDirectDisplayID display : displays) bounds = CGRectUnion(bounds, CGDisplayBounds(display));
    const CGRect main_bounds = CGDisplayBounds(CGMainDisplayID());
    const double scale = CGRectGetWidth(main_bounds) > 0
        ? static_cast<double>(CGDisplayPixelsWide(CGMainDisplayID())) / CGRectGetWidth(main_bounds) : 1.0;
    const int width = static_cast<int>(std::ceil(CGRectGetWidth(bounds) * scale));
    const int height = static_cast<int>(std::ceil(CGRectGetHeight(bounds) * scale));
    if (width <= 0 || height <= 0 || static_cast<uint64_t>(width) * height > kMaxScreenPixels)
        return Result<ComputerScreen>::Failure("The macOS desktop is empty or exceeds 16 million pixels.");

    std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4, 0);
    CGColorSpaceRef color_space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(rgba.data(), static_cast<size_t>(width),
        static_cast<size_t>(height), 8, static_cast<size_t>(width) * 4, color_space,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(color_space);
    if (!context) return Result<ComputerScreen>::Failure("macOS could not allocate a desktop image buffer.");

    CGContextTranslateCTM(context, 0, height);
    CGContextScaleCTM(context, 1, -1);
    for (const CGDirectDisplayID display : displays) {
        CGImageRef image = CGDisplayCreateImage(display);
        if (!image) {
            CGContextRelease(context);
            return Result<ComputerScreen>::Failure(
                "macOS could not capture a display; check Spark's Screen Recording permission.");
        }
        const CGRect display_bounds = CGDisplayBounds(display);
        const CGRect destination = CGRectMake(
            (CGRectGetMinX(display_bounds) - CGRectGetMinX(bounds)) * scale,
            (CGRectGetMinY(display_bounds) - CGRectGetMinY(bounds)) * scale,
            CGRectGetWidth(display_bounds) * scale, CGRectGetHeight(display_bounds) * scale);
        CGContextDrawImage(context, destination, image);
        CGImageRelease(image);
    }
    CGContextRelease(context);

    ComputerScreen result;
    result.pixel_width = width;
    result.pixel_height = height;
    result.coordinate_width = static_cast<int>(std::ceil(CGRectGetWidth(bounds)));
    result.coordinate_height = static_cast<int>(std::ceil(CGRectGetHeight(bounds)));
    result.origin_x = static_cast<int>(std::floor(CGRectGetMinX(bounds)));
    result.origin_y = static_cast<int>(std::floor(CGRectGetMinY(bounds)));
    result.rgb.resize(static_cast<size_t>(width) * height * 3);
    for (size_t pixel = 0, count = static_cast<size_t>(width) * height; pixel < count; ++pixel) {
        result.rgb[pixel * 3] = rgba[pixel * 4];
        result.rgb[pixel * 3 + 1] = rgba[pixel * 4 + 1];
        result.rgb[pixel * 3 + 2] = rgba[pixel * 4 + 2];
    }
    return Result<ComputerScreen>::Success(std::move(result));
}

Result<void> ExecuteComputerAction(const ComputerAction& action, const ComputerScreen& screen) {
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!source) return Result<void>::Failure("macOS could not create a desktop event source.");
    const CGPoint point = CGPointMake(screen.origin_x + action.x, screen.origin_y + action.y);
    Result<void> result = Result<void>::Success();
    if (action.type == "move") {
        PostMouse(source, kCGEventMouseMoved, point, "left");
    } else if (action.type == "click" || action.type == "double_click") {
        const int count = action.type == "double_click" ? 2 : 1;
        const std::string button = action.type == "double_click" ? "left" : action.button;
        const CGEventType down_type = button == "right" ? kCGEventRightMouseDown
            : button == "middle" || button == "back" || button == "forward"
                ? kCGEventOtherMouseDown : kCGEventLeftMouseDown;
        const CGEventType up_type = button == "right" ? kCGEventRightMouseUp
            : button == "middle" || button == "back" || button == "forward"
                ? kCGEventOtherMouseUp : kCGEventLeftMouseUp;
        for (int index = 0; index < count; ++index) {
            if (index) std::this_thread::sleep_for(std::chrono::milliseconds(60));
            PostMouse(source, down_type, point, button, index + 1);
            PostMouse(source, up_type, point, button, index + 1);
        }
    } else if (action.type == "scroll") {
        const int vertical = action.scroll_y == 0 ? 0 :
            (action.scroll_y > 0 ? 1 : -1) * std::max(1, (std::abs(action.scroll_y) + 119) / 120);
        const int horizontal = action.scroll_x == 0 ? 0 :
            (action.scroll_x > 0 ? 1 : -1) * std::max(1, (std::abs(action.scroll_x) + 119) / 120);
        CGEventRef event = CGEventCreateScrollWheelEvent(source, kCGScrollEventUnitLine, 2,
                                                         vertical, horizontal);
        if (!event) result = Result<void>::Failure("macOS could not create a scroll event.");
        else {
            CGEventSetLocation(event, point);
            CGEventPost(kCGHIDEventTap, event);
            CFRelease(event);
        }
    } else if (action.type == "drag") {
        const std::string button = action.button;
        const CGEventType down_type = button == "right" ? kCGEventRightMouseDown
            : button == "middle" ? kCGEventOtherMouseDown : kCGEventLeftMouseDown;
        const CGEventType drag_type = button == "right" ? kCGEventRightMouseDragged
            : button == "middle" ? kCGEventOtherMouseDragged : kCGEventLeftMouseDragged;
        const CGEventType up_type = button == "right" ? kCGEventRightMouseUp
            : button == "middle" ? kCGEventOtherMouseUp : kCGEventLeftMouseUp;
        const CGPoint start = CGPointMake(screen.origin_x + action.path.front().first,
                                          screen.origin_y + action.path.front().second);
        PostMouse(source, down_type, start, button);
        for (size_t index = 1; index < action.path.size(); ++index) {
            const CGPoint next = CGPointMake(screen.origin_x + action.path[index].first,
                                             screen.origin_y + action.path[index].second);
            PostMouse(source, drag_type, next, button);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const auto& last = action.path.back();
        PostMouse(source, up_type, CGPointMake(screen.origin_x + last.first,
                                               screen.origin_y + last.second), button);
    } else if (action.type == "keypress") {
        std::vector<CGKeyCode> keys;
        for (const std::string& name : action.keys) {
            const CGKeyCode code = KeyCode(name);
            if (code == static_cast<CGKeyCode>(UINT16_MAX)) {
                result = Result<void>::Failure("Unsupported macOS key name: " + name);
                break;
            }
            keys.push_back(code);
        }
        size_t pressed = 0;
        for (; result.ok && pressed < keys.size(); ++pressed) {
            CGEventRef event = CGEventCreateKeyboardEvent(source, keys[pressed], true);
            if (!event) {
                result = Result<void>::Failure("macOS could not create a key-down event.");
                break;
            }
            CGEventPost(kCGHIDEventTap, event);
            CFRelease(event);
        }
        while (pressed > 0) {
            CGEventRef event = CGEventCreateKeyboardEvent(source, keys[--pressed], false);
            if (event) {
                CGEventPost(kCGHIDEventTap, event);
                CFRelease(event);
            }
        }
    } else if (action.type == "type") {
        result = TypeText(source, action.text);
    }
    CFRelease(source);
    return result;
}

}  // namespace spark
