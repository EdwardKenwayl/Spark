#include "platform/computer_control.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>

#undef Success

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace spark {
namespace {

constexpr uint64_t kMaxScreenPixels = 16000000;

Display* OpenDisplay() {
    return XOpenDisplay(nullptr);
}

unsigned char Channel(unsigned long pixel, unsigned long mask) {
    if (!mask) return 0;
    unsigned int shift = 0;
    while (((mask >> shift) & 1ul) == 0) ++shift;
    const unsigned long maximum = mask >> shift;
    const unsigned long value = (pixel & mask) >> shift;
    return static_cast<unsigned char>((value * 255ul + maximum / 2ul) / maximum);
}

KeySym ResolveKey(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    static const std::map<std::string, KeySym> aliases = {
        {"ENTER", XK_Return}, {"RETURN", XK_Return}, {"ESC", XK_Escape}, {"ESCAPE", XK_Escape},
        {"TAB", XK_Tab}, {"SPACE", XK_space}, {"BACKSPACE", XK_BackSpace}, {"DELETE", XK_Delete},
        {"INSERT", XK_Insert}, {"HOME", XK_Home}, {"END", XK_End}, {"PAGEUP", XK_Page_Up},
        {"PAGEDOWN", XK_Page_Down}, {"UP", XK_Up}, {"DOWN", XK_Down}, {"LEFT", XK_Left},
        {"RIGHT", XK_Right}, {"CTRL", XK_Control_L}, {"CONTROL", XK_Control_L},
        {"ALT", XK_Alt_L}, {"SHIFT", XK_Shift_L}, {"META", XK_Super_L}, {"WIN", XK_Super_L},
        {"CAPSLOCK", XK_Caps_Lock}, {"F1", XK_F1}, {"F2", XK_F2}, {"F3", XK_F3},
        {"F4", XK_F4}, {"F5", XK_F5}, {"F6", XK_F6}, {"F7", XK_F7}, {"F8", XK_F8},
        {"F9", XK_F9}, {"F10", XK_F10}, {"F11", XK_F11}, {"F12", XK_F12},
    };
    const auto alias = aliases.find(name);
    if (alias != aliases.end()) return alias->second;
    if (name.size() == 1) {
        const std::string character(1, static_cast<char>(std::tolower(static_cast<unsigned char>(name[0]))));
        return XStringToKeysym(character.c_str());
    }
    return XStringToKeysym(name.c_str());
}

bool SendKey(Display* display, KeySym key, bool down) {
    const KeyCode code = XKeysymToKeycode(display, key);
    return code != 0 && XTestFakeKeyEvent(display, code, down ? True : False, CurrentTime) != 0;
}

Result<void> TypeAscii(Display* display, const std::string& text) {
    const auto key_for = [](unsigned char character, KeySym* base, bool* shift) {
        *shift = false;
        if (character >= 'A' && character <= 'Z') {
            *base = static_cast<KeySym>(XK_a + character - 'A');
            *shift = true;
            return true;
        }
        if (character >= 'a' && character <= 'z') {
            *base = static_cast<KeySym>(XK_a + character - 'a');
            return true;
        }
        if (character >= '0' && character <= '9') {
            *base = static_cast<KeySym>(XK_0 + character - '0');
            return true;
        }
        const std::string unshifted = "`-=[]\\;',./";
        const std::string shifted = "~_+{}|:\"<>?";
        if (const size_t position = shifted.find(character); position != std::string::npos) {
            *base = XStringToKeysym(std::string(1, unshifted[position]).c_str());
            *shift = true;
            return *base != NoSymbol;
        }
        if (character == '!') {
            *base = XK_1;
            *shift = true;
            return true;
        }
        if (character == '@') {
            *base = XK_2;
            *shift = true;
            return true;
        }
        if (character == '#') {
            *base = XK_3;
            *shift = true;
            return true;
        }
        if (character == '$') {
            *base = XK_4;
            *shift = true;
            return true;
        }
        if (character == '%') {
            *base = XK_5;
            *shift = true;
            return true;
        }
        if (character == '^') {
            *base = XK_6;
            *shift = true;
            return true;
        }
        if (character == '&') {
            *base = XK_7;
            *shift = true;
            return true;
        }
        if (character == '*') {
            *base = XK_8;
            *shift = true;
            return true;
        }
        if (character == '(' || character == ')') {
            *base = character == '(' ? XK_9 : XK_0;
            *shift = true;
            return true;
        }
        if (character == ' ') {
            *base = XK_space;
            return true;
        }
        if (character == '\n') {
            *base = XK_Return;
            return true;
        }
        if (character == '\t') {
            *base = XK_Tab;
            return true;
        }
        return false;
    };

    for (unsigned char character : text) {
        KeySym key = NoSymbol;
        bool shift = false;
        if (character >= 0x80 || !key_for(character, &key, &shift))
            return Result<void>::Failure("X11 typing supports ASCII characters only.");
        if (shift && !SendKey(display, XK_Shift_L, true))
            return Result<void>::Failure("X11 could not press Shift.");
        if (!SendKey(display, key, true)) {
            if (shift) SendKey(display, XK_Shift_L, false);
            return Result<void>::Failure("X11 could not type a character with the current keymap.");
        }
        SendKey(display, key, false);
        if (shift) SendKey(display, XK_Shift_L, false);
    }
    return Result<void>::Success();
}

unsigned int MouseButton(const std::string& button) {
    if (button == "right") return 3;
    if (button == "middle") return 2;
    if (button == "back") return 8;
    if (button == "forward") return 9;
    return 1;
}

void ScrollAxis(Display* display, int delta, unsigned int positive, unsigned int negative) {
    const int steps = std::max(1, (std::abs(delta) + 119) / 120);
    const unsigned int button = delta >= 0 ? positive : negative;
    for (int index = 0; index < steps; ++index) {
        XTestFakeButtonEvent(display, button, True, CurrentTime);
        XTestFakeButtonEvent(display, button, False, CurrentTime);
    }
}

}  // namespace

std::string ComputerUseAvailability() {
    const char* session = std::getenv("XDG_SESSION_TYPE");
    if (session && LowerAscii(session) == "wayland")
        return "Computer use requires an X11 session; native Wayland desktop capture and control are unavailable.";
    Display* display = OpenDisplay();
    if (!display) return "Computer use could not connect to the X11 display.";
    int event = 0, error = 0, major = 0, minor = 0;
    const bool available = XTestQueryExtension(display, &event, &error, &major, &minor) != 0;
    XCloseDisplay(display);
    return available ? std::string{} : "The X11 XTest extension is unavailable.";
}

Result<ComputerScreen> CaptureComputerScreen() {
    Display* display = OpenDisplay();
    if (!display) return Result<ComputerScreen>::Failure("Computer use could not connect to the X11 display.");
    const int screen_number = DefaultScreen(display);
    const int width = DisplayWidth(display, screen_number);
    const int height = DisplayHeight(display, screen_number);
    if (width <= 0 || height <= 0 || static_cast<uint64_t>(width) * height > kMaxScreenPixels) {
        XCloseDisplay(display);
        return Result<ComputerScreen>::Failure("The X11 desktop is empty or exceeds 16 million pixels.");
    }

    XImage* image = XGetImage(display, RootWindow(display, screen_number), 0, 0,
                              static_cast<unsigned int>(width), static_cast<unsigned int>(height),
                              AllPlanes, ZPixmap);
    if (!image) {
        XCloseDisplay(display);
        return Result<ComputerScreen>::Failure("X11 could not capture the desktop pixels.");
    }
    if (!image->red_mask || !image->green_mask || !image->blue_mask) {
        XDestroyImage(image);
        XCloseDisplay(display);
        return Result<ComputerScreen>::Failure("The X11 display uses an unsupported color format.");
    }

    ComputerScreen result;
    result.pixel_width = width;
    result.pixel_height = height;
    result.coordinate_width = width;
    result.coordinate_height = height;
    result.rgb.resize(static_cast<size_t>(width) * height * 3);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const unsigned long pixel = XGetPixel(image, x, y);
            const size_t offset = (static_cast<size_t>(y) * width + x) * 3;
            result.rgb[offset] = Channel(pixel, image->red_mask);
            result.rgb[offset + 1] = Channel(pixel, image->green_mask);
            result.rgb[offset + 2] = Channel(pixel, image->blue_mask);
        }
    }
    XDestroyImage(image);
    XCloseDisplay(display);
    return Result<ComputerScreen>::Success(std::move(result));
}

Result<void> ExecuteComputerAction(const ComputerAction& action, const ComputerScreen&) {
    Display* display = OpenDisplay();
    if (!display) return Result<void>::Failure("Computer use could not connect to the X11 display.");
    const int screen_number = DefaultScreen(display);
    const auto move = [&](int x, int y) {
        return XTestFakeMotionEvent(display, screen_number, x, y, CurrentTime) != 0;
    };
    Result<void> result = Result<void>::Success();
    if (action.type == "move") {
        if (!move(action.x, action.y)) result = Result<void>::Failure("X11 could not move the pointer.");
    } else if (action.type == "click" || action.type == "double_click") {
        if (!move(action.x, action.y)) result = Result<void>::Failure("X11 could not move the pointer.");
        else {
            const int count = action.type == "double_click" ? 2 : 1;
            const unsigned int button = MouseButton(action.type == "double_click" ? "left" : action.button);
            for (int index = 0; index < count; ++index) {
                if (index) std::this_thread::sleep_for(std::chrono::milliseconds(60));
                XTestFakeButtonEvent(display, button, True, CurrentTime);
                XTestFakeButtonEvent(display, button, False, CurrentTime);
            }
        }
    } else if (action.type == "scroll") {
        if (!move(action.x, action.y)) result = Result<void>::Failure("X11 could not move the pointer.");
        else {
            if (action.scroll_y) ScrollAxis(display, action.scroll_y, 4, 5);
            if (action.scroll_x) ScrollAxis(display, action.scroll_x, 7, 6);
        }
    } else if (action.type == "drag") {
        if (action.path.empty() || !move(action.path.front().first, action.path.front().second)) {
            result = Result<void>::Failure("X11 could not move to the drag start.");
        } else {
            const unsigned int button = MouseButton(action.button);
            XTestFakeButtonEvent(display, button, True, CurrentTime);
            for (size_t index = 1; index < action.path.size(); ++index) {
                if (!move(action.path[index].first, action.path[index].second)) {
                    result = Result<void>::Failure("X11 could not move during the drag.");
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            XTestFakeButtonEvent(display, button, False, CurrentTime);
        }
    } else if (action.type == "keypress") {
        std::vector<KeySym> keys;
        for (const auto& name : action.keys) {
            const KeySym key = ResolveKey(name);
            if (key == NoSymbol || XKeysymToKeycode(display, key) == 0) {
                result = Result<void>::Failure("Unsupported X11 key name: " + name);
                break;
            }
            keys.push_back(key);
        }
        size_t pressed = 0;
        for (; result.ok && pressed < keys.size(); ++pressed) {
            if (!SendKey(display, keys[pressed], true))
                result = Result<void>::Failure("X11 could not press a key.");
        }
        while (pressed > 0) SendKey(display, keys[--pressed], false);
    } else if (action.type == "type") {
        result = TypeAscii(display, action.text);
    }
    XFlush(display);
    XCloseDisplay(display);
    return result;
}

}  // namespace spark
