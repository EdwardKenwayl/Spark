#include "platform/computer_control.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <limits>
#include <map>

namespace spark {
namespace {

constexpr uint64_t kMaxScreenPixels = 16000000;

WORD KeyCode(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    static const std::map<std::string, WORD> keys = {
        {"ENTER", VK_RETURN}, {"RETURN", VK_RETURN}, {"ESC", VK_ESCAPE}, {"ESCAPE", VK_ESCAPE},
        {"TAB", VK_TAB}, {"SPACE", VK_SPACE}, {"BACKSPACE", VK_BACK}, {"DELETE", VK_DELETE},
        {"INSERT", VK_INSERT}, {"HOME", VK_HOME}, {"END", VK_END}, {"PAGEUP", VK_PRIOR},
        {"PAGEDOWN", VK_NEXT}, {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT},
        {"CTRL", VK_CONTROL}, {"CONTROL", VK_CONTROL}, {"ALT", VK_MENU}, {"SHIFT", VK_SHIFT},
        {"WIN", VK_LWIN}, {"META", VK_LWIN}, {"CAPSLOCK", VK_CAPITAL},
        {"F1", VK_F1}, {"F2", VK_F2}, {"F3", VK_F3}, {"F4", VK_F4}, {"F5", VK_F5}, {"F6", VK_F6},
        {"F7", VK_F7}, {"F8", VK_F8}, {"F9", VK_F9}, {"F10", VK_F10}, {"F11", VK_F11}, {"F12", VK_F12},
    };
    const auto known = keys.find(name);
    if (known != keys.end()) return known->second;
    if (name.size() == 1 && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= '0' && name[0] <= '9')))
        return static_cast<WORD>(name[0]);
    return 0;
}

Result<void> SendInputs(std::vector<INPUT> inputs) {
    if (inputs.empty()) return Result<void>::Success();
    const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    if (sent != inputs.size()) return Result<void>::Failure("Windows rejected one or more desktop input events.");
    return Result<void>::Success();
}

void AddKey(std::vector<INPUT>& inputs, WORD key, bool down) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    inputs.push_back(input);
}

void AddMouse(std::vector<INPUT>& inputs, DWORD flags, DWORD data = 0) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = flags;
    input.mi.mouseData = data;
    inputs.push_back(input);
}

Result<void> MoveTo(int x, int y, const ComputerScreen& screen) {
    if (!SetCursorPos(screen.origin_x + x, screen.origin_y + y))
        return Result<void>::Failure("Windows could not move the mouse cursor.");
    return Result<void>::Success();
}

Result<void> Click(const std::string& button, int count) {
    DWORD down = MOUSEEVENTF_LEFTDOWN, up = MOUSEEVENTF_LEFTUP, data = 0;
    if (button == "right") { down = MOUSEEVENTF_RIGHTDOWN; up = MOUSEEVENTF_RIGHTUP; }
    else if (button == "middle") { down = MOUSEEVENTF_MIDDLEDOWN; up = MOUSEEVENTF_MIDDLEUP; }
    else if (button == "back" || button == "forward") {
        down = MOUSEEVENTF_XDOWN;
        up = MOUSEEVENTF_XUP;
        data = button == "back" ? XBUTTON1 : XBUTTON2;
    }
    std::vector<INPUT> inputs;
    for (int index = 0; index < count; ++index) {
        AddMouse(inputs, down, data);
        AddMouse(inputs, up, data);
        if (count == 2 && index == 0) Sleep(60);
    }
    return SendInputs(std::move(inputs));
}

}  // namespace

std::string ComputerUseAvailability() {
    return GetSystemMetrics(SM_CXVIRTUALSCREEN) > 0 && GetSystemMetrics(SM_CYVIRTUALSCREEN) > 0
        ? std::string{} : "Windows did not report a usable desktop display.";
}

Result<ComputerScreen> CaptureComputerScreen() {
    const int origin_x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int origin_y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (width <= 0 || height <= 0 || static_cast<uint64_t>(width) * height > kMaxScreenPixels)
        return Result<ComputerScreen>::Failure("The Windows desktop is empty or exceeds 16 million pixels.");

    HDC screen_dc = GetDC(nullptr);
    HDC memory_dc = screen_dc ? CreateCompatibleDC(screen_dc) : nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = screen_dc ? CreateDIBSection(screen_dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0) : nullptr;
    HGDIOBJ previous = memory_dc && bitmap ? SelectObject(memory_dc, bitmap) : nullptr;
    const bool captured = screen_dc && memory_dc && bitmap && pixels &&
                          BitBlt(memory_dc, 0, 0, width, height, screen_dc, origin_x, origin_y,
                                 SRCCOPY | CAPTUREBLT);
    if (!captured) {
        if (previous) SelectObject(memory_dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (memory_dc) DeleteDC(memory_dc);
        if (screen_dc) ReleaseDC(nullptr, screen_dc);
        return Result<ComputerScreen>::Failure("Windows could not capture the desktop pixels.");
    }

    ComputerScreen result;
    result.pixel_width = width;
    result.pixel_height = height;
    result.coordinate_width = width;
    result.coordinate_height = height;
    result.origin_x = origin_x;
    result.origin_y = origin_y;
    result.rgb.resize(static_cast<size_t>(width) * height * 3);
    const auto* source = static_cast<const uint8_t*>(pixels);
    for (size_t index = 0, count = static_cast<size_t>(width) * height; index < count; ++index) {
        result.rgb[index * 3] = source[index * 4 + 2];
        result.rgb[index * 3 + 1] = source[index * 4 + 1];
        result.rgb[index * 3 + 2] = source[index * 4];
    }
    if (previous) SelectObject(memory_dc, previous);
    if (bitmap) DeleteObject(bitmap);
    if (memory_dc) DeleteDC(memory_dc);
    if (screen_dc) ReleaseDC(nullptr, screen_dc);
    return Result<ComputerScreen>::Success(std::move(result));
}

Result<void> ExecuteComputerAction(const ComputerAction& action, const ComputerScreen& screen) {
    if (action.type == "move" || action.type == "click" || action.type == "double_click" ||
        action.type == "scroll" || action.type == "drag") {
        const auto moved = action.type == "drag" && !action.path.empty()
            ? MoveTo(action.path.front().first, action.path.front().second, screen)
            : MoveTo(action.x, action.y, screen);
        if (!moved.ok) return moved;
    }
    if (action.type == "move") return Result<void>::Success();
    if (action.type == "click") return Click(action.button, 1);
    if (action.type == "double_click") return Click("left", 2);
    if (action.type == "scroll") {
        std::vector<INPUT> inputs;
        if (action.scroll_y) AddMouse(inputs, MOUSEEVENTF_WHEEL, static_cast<DWORD>(action.scroll_y));
        if (action.scroll_x) {
#ifdef MOUSEEVENTF_HWHEEL
            AddMouse(inputs, MOUSEEVENTF_HWHEEL, static_cast<DWORD>(action.scroll_x));
#else
            return Result<void>::Failure("Horizontal scrolling is unavailable in this Windows version.");
#endif
        }
        return SendInputs(std::move(inputs));
    }
    if (action.type == "drag") {
        DWORD down = MOUSEEVENTF_LEFTDOWN, up = MOUSEEVENTF_LEFTUP;
        if (action.button == "right") { down = MOUSEEVENTF_RIGHTDOWN; up = MOUSEEVENTF_RIGHTUP; }
        else if (action.button == "middle") { down = MOUSEEVENTF_MIDDLEDOWN; up = MOUSEEVENTF_MIDDLEUP; }
        std::vector<INPUT> inputs;
        AddMouse(inputs, down);
        auto pressed = SendInputs(std::move(inputs));
        if (!pressed.ok) return pressed;
        for (size_t index = 1; index < action.path.size(); ++index) {
            const auto moved = MoveTo(action.path[index].first, action.path[index].second, screen);
            if (!moved.ok) {
                std::vector<INPUT> release;
                AddMouse(release, up);
                SendInputs(std::move(release));
                return moved;
            }
            Sleep(10);
        }
        std::vector<INPUT> release;
        AddMouse(release, up);
        return SendInputs(std::move(release));
    }
    if (action.type == "keypress") {
        std::vector<WORD> codes;
        for (const auto& key : action.keys) {
            const WORD code = KeyCode(key);
            if (!code) return Result<void>::Failure("Unsupported Windows key name: " + key);
            codes.push_back(code);
        }
        std::vector<INPUT> inputs;
        for (WORD code : codes) AddKey(inputs, code, true);
        for (auto key = codes.rbegin(); key != codes.rend(); ++key) AddKey(inputs, *key, false);
        return SendInputs(std::move(inputs));
    }
    if (action.type == "type") {
        const std::wstring text = Utf8ToWide(action.text);
        std::vector<INPUT> inputs;
        inputs.reserve(text.size() * 2);
        for (wchar_t character : text) {
            INPUT down{};
            down.type = INPUT_KEYBOARD;
            down.ki.wScan = static_cast<WORD>(character);
            down.ki.dwFlags = KEYEVENTF_UNICODE;
            INPUT up = down;
            up.ki.dwFlags |= KEYEVENTF_KEYUP;
            inputs.push_back(down);
            inputs.push_back(up);
        }
        return SendInputs(std::move(inputs));
    }
    return Result<void>::Failure("Unsupported Windows computer-use action: " + action.type);
}

}  // namespace spark
