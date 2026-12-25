// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cctype>
#include <cwctype>
#include <optional>
#include <set>
#include <string_view>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <windows.h>
// windows.h first
#include <commctrl.h>

#include "core/language/language.h"
#include "input/game_functions.h"
#include "input/input_handler.h"
#include "input/pad_bindings.h"
#include "launcher/key_bindings.h"
#include "launcher/pad_commands.h"

namespace GrrPort::Launcher {

namespace {

namespace Game = Input::GameFunctions;

constexpr const wchar_t* CaptureClass = L"GRRportKeyCapture";

// Pixels at 96 DPI in the dialog's client area.
constexpr int ClientWidth = 560;
constexpr int ClientHeight = 430;
constexpr RECT ListArea{10, 10, 550, 348};
constexpr RECT StatusLine{10, 358, 550, 393};
constexpr RECT ChangeButton{10, 398, 110, 420};
constexpr RECT ClearButton{116, 398, 206, 420};
constexpr RECT DefaultsButton{212, 398, 302, 420};
constexpr RECT OkButton{394, 398, 467, 420};
constexpr RECT CancelButton{475, 398, 548, 420};
constexpr std::array<int, 3> ColumnWidths{183, 188, 142};
constexpr int CaptureWidth = 320;
constexpr int CaptureHeight = 90;
constexpr int CaptureSeconds = 5;

enum Control : int {
    IdList = 2001,
    IdStatus,
    IdChange,
    IdClear,
    IdDefaults,
};

// The hotkeys but the trophy list's have rows after the functions'.
constexpr size_t FirstHotkey = Input::TrophyListHotkey + 1;

struct Editor {
    KeyBindings keys;
    HotkeyInputs hotkeys;
    // The Button Bindings dialog edits buttons, named as layout's prompts show them.
    bool pad = false;
    Input::PadBindings::Map buttons;
    PaddleBindings paddles{};
    std::string layout;
    // Whether Defaults was pressed, which also clears further lines of the input config.
    bool reset = false;
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    HFONT font = nullptr;
    HWND list = nullptr;
};

// English text in the language in use, with each {N} replaced by values[N].
std::wstring Tr(std::wstring_view english, const std::vector<std::wstring>& values = {}) {
    return GrrPort::Language::Text(english, values);
}

std::wstring Wide(std::string_view text) {
    return std::wstring(text.begin(), text.end());
}

int Scaled(const Editor& editor, int value) {
    return MulDiv(value, static_cast<int>(editor.dpi), USER_DEFAULT_SCREEN_DPI);
}

// --------------------------------------------------------------------------------- key names

// The input config's names of the keys and buttons whose text is not the name capitalised.
constexpr std::pair<std::string_view, std::wstring_view> KeyTexts[]{
    {"space", L"Space"},
    {"escape", L"Esc"},
    {"enter", L"Enter"},
    {"backspace", L"Backspace"},
    {"tab", L"Tab"},
    {"capslock", L"Caps Lock"},
    {"lshift", L"Left Shift"},
    {"rshift", L"Right Shift"},
    {"lctrl", L"Left Ctrl"},
    {"rctrl", L"Right Ctrl"},
    {"lalt", L"Left Alt"},
    {"ralt", L"Right Alt"},
    {"lwin", L"Left Windows"},
    {"rwin", L"Right Windows"},
    {"up", L"Up Arrow"},
    {"down", L"Down Arrow"},
    {"left", L"Left Arrow"},
    {"right", L"Right Arrow"},
    {"pgup", L"Page Up"},
    {"pgdown", L"Page Down"},
    {"printscreen", L"Print Screen"},
    {"scrolllock", L"Scroll Lock"},
    {"pausebreak", L"Pause"},
    {"grave", L"`"},
    {"minus", L"-"},
    {"equals", L"="},
    {"lbracket", L"["},
    {"rbracket", L"]"},
    {"backslash", L"\\"},
    {"semicolon", L";"},
    {"apostrophe", L"'"},
    {"comma", L","},
    {"period", L"."},
    {"slash", L"/"},
    {"kpperiod", L"Num ."},
    {"kpslash", L"Num /"},
    {"kpasterisk", L"Num *"},
    {"kpminus", L"Num -"},
    {"kpplus", L"Num +"},
    {"kpenter", L"Num Enter"},
    {"leftbutton", L"Left Mouse Button"},
    {"rightbutton", L"Right Mouse Button"},
    {"middlebutton", L"Middle Mouse Button"},
    {"sidebuttonback", L"Mouse Back"},
    {"sidebuttonforward", L"Mouse Forward"},
    {"mousewheelup", L"Mouse Wheel Up"},
    {"mousewheeldown", L"Mouse Wheel Down"},
    {"mousewheelleft", L"Mouse Wheel Left"},
    {"mousewheelright", L"Mouse Wheel Right"},
};

std::wstring KeyText(std::string_view name) {
    if (name.empty()) {
        return Tr(L"None");
    }
    for (const auto& [key, text] : KeyTexts) {
        if (key == name) {
            return Tr(text);
        }
    }
    if (name.size() == 3 && name.starts_with("kp") && std::isdigit(name[2])) {
        return Tr(L"Num {0}", {Wide(name.substr(2))});
    }
    std::wstring text = Wide(name);
    if (name.size() == 1 || (name[0] == 'f' && name.size() <= 3)) {
        std::ranges::transform(text, text.begin(), [](wchar_t c) { return std::towupper(c); });
    } else {
        text[0] = std::towupper(text[0]);
    }
    return text;
}

// The config name of a key a WM_KEYDOWN reports, or empty for one the config cannot name.
std::string KeyName(WPARAM key, LPARAM flags) {
    const bool extended = (flags & (1 << 24)) != 0;
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
        return std::string(1, static_cast<char>(std::tolower(static_cast<int>(key))));
    }
    if (key >= VK_F1 && key <= VK_F12) {
        return "f" + std::to_string(key - VK_F1 + 1);
    }
    if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) {
        return "kp" + std::to_string(key - VK_NUMPAD0);
    }
    if (!extended) {
        // The number pad's keys with Num Lock off. The game knows them by their numbers.
        static constexpr std::array<WPARAM, 10> Pad{VK_INSERT, VK_END,   VK_DOWN,  VK_NEXT,
                                                    VK_LEFT,   VK_CLEAR, VK_RIGHT, VK_HOME,
                                                    VK_UP,     VK_PRIOR};
        if (const auto at = std::ranges::find(Pad, key); at != Pad.end()) {
            return "kp" + std::to_string(at - Pad.begin());
        }
        if (key == VK_DELETE) {
            return "kpperiod";
        }
    }
    switch (key) {
    case VK_SHIFT: {
        const UINT scan = (flags >> 16) & 0xff;
        return MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? "rshift" : "lshift";
    }
    case VK_CONTROL:
        return extended ? "rctrl" : "lctrl";
    case VK_MENU:
        return extended ? "ralt" : "lalt";
    case VK_RETURN:
        return extended ? "kpenter" : "enter";
    case VK_SPACE:
        return "space";
    case VK_ESCAPE:
        return "escape";
    case VK_TAB:
        return "tab";
    case VK_BACK:
        return "backspace";
    case VK_CAPITAL:
        return "capslock";
    case VK_SNAPSHOT:
        return "printscreen";
    case VK_SCROLL:
        return "scrolllock";
    case VK_PAUSE:
        return "pausebreak";
    case VK_INSERT:
        return "insert";
    case VK_DELETE:
        return "delete";
    case VK_HOME:
        return "home";
    case VK_END:
        return "end";
    case VK_PRIOR:
        return "pgup";
    case VK_NEXT:
        return "pgdown";
    case VK_UP:
        return "up";
    case VK_DOWN:
        return "down";
    case VK_LEFT:
        return "left";
    case VK_RIGHT:
        return "right";
    case VK_LWIN:
        return "lwin";
    case VK_RWIN:
        return "rwin";
    case VK_OEM_3:
        return "grave";
    case VK_OEM_MINUS:
        return "minus";
    case VK_OEM_PLUS:
        return "equals";
    case VK_OEM_4:
        return "lbracket";
    case VK_OEM_6:
        return "rbracket";
    case VK_OEM_5:
        return "backslash";
    case VK_OEM_1:
        return "semicolon";
    case VK_OEM_7:
        return "apostrophe";
    case VK_OEM_COMMA:
        return "comma";
    case VK_OEM_PERIOD:
        return "period";
    case VK_OEM_2:
        return "slash";
    case VK_DECIMAL:
        return "kpperiod";
    case VK_DIVIDE:
        return "kpslash";
    case VK_MULTIPLY:
        return "kpasterisk";
    case VK_SUBTRACT:
        return "kpminus";
    case VK_ADD:
        return "kpplus";
    default:
        return {};
    }
}

// ------------------------------------------------------------------------------- pad buttons

// A pad button's name as the layout's prompts show it: the face buttons by position, the rest by
// their print on that pad.
std::wstring PadText(std::string_view layout, std::string_view name) {
    if (name.empty()) {
        return L"\x2014";
    }
    struct Names {
        std::string_view layout;
        std::array<const wchar_t*, 16> text;
    };
    // Each layout's names, in the order of Order.
    static constexpr std::array<Names, 5> Layouts{{
        {"xbox",
         {L"A", L"B", L"X", L"Y", L"LB", L"RB", L"LT", L"RT", L"LS", L"RS", L"Menu", L"View", L"P3",
          L"P1", L"P4", L"P2"}},
        {"switch",
         {L"B", L"A", L"Y", L"X", L"L", L"R", L"ZL", L"ZR", L"LS", L"RS", L"+", L"\x2212", L"GL",
          L"GR", L"SR", L"SL"}},
        {"steamdeck",
         {L"A", L"B", L"X", L"Y", L"L1", L"R1", L"L2", L"R2", L"L3", L"R3", L"Menu", L"View", L"L4",
          L"R4", L"L5", L"R5"}},
        {"steamcontroller",
         {L"A", L"B", L"X", L"Y", L"LB", L"RB", L"LT", L"RT", L"Stick", L"Right Pad", L"Start",
          L"Back", L"L4", L"R4", L"L5", L"R5"}},
        {"playstation",
         {L"Cross", L"Circle", L"Square", L"Triangle", L"L1", L"R1", L"L2", L"R2", L"L3", L"R3",
          L"OPTIONS", L"SHARE", L"LB", L"RB", L"L Fn", L"R Fn"}},
    }};
    static constexpr std::array<std::string_view, 16> Order{
        "cross",        "circle",       "square",      "triangle",   "l1",      "r1",
        "l2",           "r2",           "l3",          "r3",         "options", "back",
        "lpaddle_high", "rpaddle_high", "lpaddle_low", "rpaddle_low"};
    const auto names = std::ranges::find(Layouts, layout, &Names::layout);
    const Names& chosen = names != Layouts.end() ? *names : Layouts.back();
    if (const auto at = std::ranges::find(Order, name); at != Order.end()) {
        return Tr(chosen.text[at - Order.begin()]);
    }
    if (name == "pad_up") {
        return Tr(L"D-pad up");
    }
    if (name == "pad_down") {
        return Tr(L"D-pad down");
    }
    if (name == "pad_left") {
        return Tr(L"D-pad left");
    }
    if (name == "pad_right") {
        return Tr(L"D-pad right");
    }
    return Wide(name);
}

// ------------------------------------------------------------------------------- key capture

struct Capture {
    std::wstring function;
    HFONT font = nullptr;
    // Takes up to three keys or pad buttons held together, once they are all released.
    bool combination = false;
    // Takes a pad button instead of a key or mouse button.
    bool pad = false;
    int seconds_left = CaptureSeconds;
    bool done = false;
    std::string key;
    // A combination's keys in the order pressed, and the keys held now.
    std::vector<std::string> inputs;
    std::set<std::string> down;
    std::vector<SDL_Gamepad*> pads;
    // Pad buttons held since before the popup opened, which count once released.
    std::set<std::string_view> held;
};

constexpr size_t CombinationInputs = 3;

constexpr UINT_PTR CountdownTimer = 1;
constexpr UINT_PTR PadTimer = 2;
constexpr UINT PadPollMs = 15;
// A trigger counts as pressed past half its travel.
constexpr Sint16 TriggerPressed = 16384;

void Finish(Capture& capture, std::string key) {
    if (!capture.done &&
        (key.empty() || capture.pad || Input::string_to_keyboard_key_map.contains(key))) {
        capture.key = std::move(key);
        capture.done = true;
    }
}

// Adds a key to the combination; one the input handler does not know is passed over.
void Press(Capture& capture, std::string key) {
    if (!capture.pad && !Input::string_to_keyboard_key_map.contains(key)) {
        return;
    }
    if (capture.inputs.size() < CombinationInputs &&
        std::ranges::find(capture.inputs, key) == capture.inputs.end()) {
        capture.inputs.push_back(key);
    }
    capture.down.insert(std::move(key));
}

// Takes the combination once nothing is held.
void Release(Capture& capture, const std::string& key) {
    capture.down.erase(key);
    if (capture.done || !capture.down.empty() || capture.inputs.empty()) {
        return;
    }
    for (const std::string& input : capture.inputs) {
        capture.key += (capture.key.empty() ? "" : ",") + input;
    }
    capture.done = true;
}

// The pad buttons and back paddles pressed now on any open pad.
std::set<std::string_view> PressedPadInputs(const Capture& capture) {
    SDL_UpdateGamepads();
    std::set<std::string_view> pressed;
    for (SDL_Gamepad* const pad : capture.pads) {
        for (const PadInput& input : PadInputs) {
            const bool down = input.button != SDL_GAMEPAD_BUTTON_INVALID
                                  ? SDL_GetGamepadButton(pad, input.button)
                                  : SDL_GetGamepadAxis(pad, input.axis) > TriggerPressed;
            if (down) {
                pressed.insert(input.name);
            }
        }
    }
    return pressed;
}

void PollPads(Capture& capture) {
    const std::set<std::string_view> pressed = PressedPadInputs(capture);
    std::erase_if(capture.held, [&](std::string_view name) { return !pressed.contains(name); });
    if (capture.combination) {
        for (const std::string_view name : pressed) {
            if (!capture.held.contains(name)) {
                Press(capture, std::string(name));
            }
        }
        for (const std::string& name : std::set{capture.down}) {
            if (!pressed.contains(name)) {
                Release(capture, name);
            }
        }
        return;
    }
    for (const std::string_view name : pressed) {
        if (!capture.held.contains(name)) {
            Finish(capture, std::string(name));
            return;
        }
    }
}

// A popup that takes the next key, mouse button or pad button, or nothing when the countdown ends.
LRESULT CALLBACK CaptureProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* const capture = reinterpret_cast<Capture*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (capture == nullptr) {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if (capture->pad) {
        // Escape gives up; other keys and the mouse do nothing.
        if (message == WM_KEYDOWN && wparam == VK_ESCAPE) {
            capture->done = true;
            return 0;
        }
        if ((message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
            (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)) {
            return 0;
        }
    } else if (capture->combination) {
        // Keys only: the mouse does nothing.
        switch (message) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            Press(*capture, KeyName(wparam, lparam));
            return 0;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            // Print Screen reports only its release.
            if (wparam == VK_SNAPSHOT) {
                Press(*capture, "printscreen");
            }
            Release(*capture, KeyName(wparam, lparam));
            return 0;
        default:
            if (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) {
                return 0;
            }
            break;
        }
    }
    switch (message) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wparam != VK_SNAPSHOT) {
            Finish(*capture, KeyName(wparam, lparam));
        }
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        // Print Screen reports only its release.
        if (wparam == VK_SNAPSHOT) {
            Finish(*capture, "printscreen");
        }
        return 0;
    case WM_LBUTTONDOWN:
        Finish(*capture, "leftbutton");
        return 0;
    case WM_RBUTTONDOWN:
        Finish(*capture, "rightbutton");
        return 0;
    case WM_MBUTTONDOWN:
        Finish(*capture, "middlebutton");
        return 0;
    case WM_XBUTTONDOWN:
        Finish(*capture,
               GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? "sidebuttonback" : "sidebuttonforward");
        return TRUE;
    case WM_MOUSEWHEEL:
        Finish(*capture, GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? "mousewheelup" : "mousewheeldown");
        return 0;
    case WM_MOUSEHWHEEL:
        Finish(*capture, GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? "mousewheelright" : "mousewheelleft");
        return 0;
    case WM_TIMER:
        if (wparam == PadTimer) {
            PollPads(*capture);
            return 0;
        }
        if (--capture->seconds_left <= 0) {
            capture->done = true;
        }
        InvalidateRect(window, nullptr, TRUE);
        return 0;
    case WM_CAPTURECHANGED:
        capture->done = true;
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        RECT area{};
        GetClientRect(window, &area);
        FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        const HGDIOBJ old_font = SelectObject(dc, capture->font);
        SetBkMode(dc, TRANSPARENT);
        const std::wstring text =
            Tr(capture->pad && capture->combination
                   ? L"Hold up to three buttons on the controller together for\n{0}\n\nNothing "
                     L"changes in {1} s."
               : capture->pad
                   ? L"Press a button on the controller for\n{0}\n\nNothing changes in {1} s."
               : capture->combination
                   ? L"Hold up to three keys together for\n{0}\n\nNothing changes in {1} s."
                   : L"Press a key or mouse button for\n{0}\n\nNothing changes in {1} s.",
               {capture->function, std::to_wstring(capture->seconds_left)});
        InflateRect(&area, 0, -MulDiv(area.bottom, 1, 10));
        DrawTextW(dc, text.c_str(), -1, &area, DT_CENTER | DT_WORDBREAK);
        SelectObject(dc, old_font);
        EndPaint(window, &paint);
        return 0;
    }
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

// Waits for a key or mouse button over owner, for a combination of keys when combination is set,
// or for pad buttons when editor is one of the pad's. Empty when the countdown ends first.
std::string CaptureKey(HWND owner, const Editor& editor, const std::wstring& function,
                       bool combination = false) {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW capture_class{};
    capture_class.cbSize = sizeof(capture_class);
    capture_class.lpfnWndProc = &CaptureProc;
    capture_class.hInstance = instance;
    capture_class.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    capture_class.lpszClassName = CaptureClass;
    RegisterClassExW(&capture_class);

    RECT owner_area{};
    GetWindowRect(owner, &owner_area);
    const int width = Scaled(editor, CaptureWidth);
    const int height = Scaled(editor, CaptureHeight);
    const HWND window =
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, CaptureClass, L"", WS_POPUP | WS_BORDER,
                        (owner_area.left + owner_area.right - width) / 2,
                        (owner_area.top + owner_area.bottom - height) / 2, width, height, owner,
                        nullptr, instance, nullptr);
    if (window == nullptr) {
        return {};
    }
    // The pads would answer the popup as the keyboard does.
    const PadCommands::Pause pause;
    Capture capture{function, editor.font, combination, editor.pad};
    const bool gamepads = capture.pad && SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (gamepads) {
        int count = 0;
        SDL_JoystickID* const ids = SDL_GetGamepads(&count);
        for (int i = 0; i < count; ++i) {
            if (SDL_Gamepad* const opened = SDL_OpenGamepad(ids[i])) {
                capture.pads.push_back(opened);
            }
        }
        SDL_free(ids);
        capture.held = PressedPadInputs(capture);
        SetTimer(window, PadTimer, PadPollMs, nullptr);
    }
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&capture));
    EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(window);
    SetCapture(window);
    SetTimer(window, CountdownTimer, 1000, nullptr);
    MSG message{};
    while (!capture.done) {
        const BOOL got = GetMessageW(&message, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) {
                PostQuitMessage(static_cast<int>(message.wParam));
            }
            break;
        }
        DispatchMessageW(&message);
    }
    KillTimer(window, CountdownTimer);
    KillTimer(window, PadTimer);
    for (SDL_Gamepad* const opened : capture.pads) {
        SDL_CloseGamepad(opened);
    }
    if (gamepads) {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
    SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    ReleaseCapture();
    EnableWindow(owner, TRUE);
    DestroyWindow(window);
    SetActiveWindow(owner);
    return capture.key;
}

// ------------------------------------------------------------------------------------ dialog

HWND MakeControl(const Editor& editor, HWND parent, const wchar_t* type, const wchar_t* text,
                 DWORD style, int id, const RECT& area) {
    const HWND control = CreateWindowExW(
        id == IdList ? WS_EX_CLIENTEDGE : 0, type, text, WS_CHILD | WS_VISIBLE | style,
        Scaled(editor, area.left), Scaled(editor, area.top), Scaled(editor, area.right - area.left),
        Scaled(editor, area.bottom - area.top), parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(editor.font), FALSE);
    return control;
}

void SetCell(HWND list, int row, int column, const std::wstring& text) {
    LVITEMW item{};
    item.iSubItem = column;
    item.pszText = const_cast<wchar_t*>(text.c_str());
    SendMessageW(list, LVM_SETITEMTEXTW, row, reinterpret_cast<LPARAM>(&item));
}

// The pad button bound to a function's PlayStation button, both of them for the gravity slide, and
// the back paddles that press it; blank for a function on the left stick.
std::wstring PadCell(const Editor& editor, const Game::Function& function) {
    const std::string_view button = GameButton(function);
    if (button.empty()) {
        return {};
    }
    const auto text = [&](std::string_view name) {
        const auto bound = editor.buttons.find(name);
        return bound != editor.buttons.end() && !bound->second.empty()
                   ? PadText(editor.layout, bound->second)
                   : std::wstring{};
    };
    std::wstring names = text(button);
    if (button == "l2") {
        const std::wstring second = text("r2");
        names += (names.empty() || second.empty() ? L"" : L" + ") + second;
    }
    for (size_t i = 0; i < editor.paddles.size(); ++i) {
        if (PaddlePresses(editor.paddles[i], function)) {
            names += (names.empty() ? L"" : L", ") + PadText(editor.layout, PaddleNames[i].name);
        }
    }
    return names.empty() ? PadText(editor.layout, {}) : names;
}

void ShowRows(const Editor& editor) {
    const auto functions = Game::Functions();
    for (size_t i = 0; i < functions.size(); ++i) {
        SetCell(editor.list, static_cast<int>(i), 1, Tr(Wide(functions[i].pad)));
        SetCell(editor.list, static_cast<int>(i), 2,
                editor.pad ? PadCell(editor, functions[i]) : KeyText(editor.keys[i]));
    }
    for (size_t i = FirstHotkey; i < editor.hotkeys.size(); ++i) {
        SetCell(editor.list, static_cast<int>(functions.size() + i - FirstHotkey), 2,
                CombinationText(editor.hotkeys[i], false, {}));
    }
}

void ShowStatus(HWND window, const std::wstring& text) {
    SetDlgItemTextW(window, IdStatus, text.c_str());
}

int SelectedRow(const Editor& editor) {
    return static_cast<int>(
        SendMessageW(editor.list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED));
}

// Takes up to three keys held together for a hotkey, unless something else has them.
void ChangeHotkey(HWND window, Editor& editor, size_t index) {
    const std::wstring label = Tr(Wide(Input::KeyboardHotkeys[index].label));
    const std::string inputs = CaptureKey(window, editor, label, true);
    if (inputs.empty()) {
        ShowStatus(window, Tr(L"No key was pressed; {0} keeps its key.", {label}));
        return;
    }
    if (const std::string_view owner =
            InputOwner(editor.keys, editor.hotkeys, inputs, Game::Functions().size() + index);
        !owner.empty()) {
        ShowStatus(window, Tr(L"{0} is already used by {1}; {2} keeps its key.",
                              {CombinationText(inputs, false, {}), Tr(Wide(owner)), label}));
        return;
    }
    editor.hotkeys[index] = inputs;
    ShowRows(editor);
    ShowStatus(window, Tr(L"{0} now does {1}.", {CombinationText(inputs, false, {}), label}));
}

// The functions on a PlayStation button, for the status line. L3 and R3 have none.
std::wstring FunctionsOn(std::string_view button) {
    std::wstring names;
    for (const Game::Function& function : Game::Functions()) {
        if (GameButton(function) == button) {
            names += (names.empty() ? L"" : L", ") + Tr(Wide(function.label));
        }
    }
    return names;
}

// Takes a pad button for a function's PlayStation button. A pad button that another PlayStation
// button had moves to this one, and a back paddle presses it beside its pad button.
void BindButton(HWND window, Editor& editor, const Game::Function& function) {
    const std::wstring label = Tr(Wide(function.label));
    const std::string_view button = GameButton(function);
    if (button.empty()) {
        ShowStatus(window, Tr(L"{0} is not on one button.", {label}));
        return;
    }
    const std::string input = CaptureKey(window, editor, label);
    if (input.empty()) {
        ShowStatus(window, Tr(L"No button was pressed; {0} keeps its button.", {label}));
        return;
    }
    if (const auto paddle = std::ranges::find(PaddleNames, input, &PaddleName::name);
        paddle != PaddleNames.end()) {
        editor.paddles[paddle - PaddleNames.begin()] = PaddleChoice(function);
        ShowRows(editor);
        ShowStatus(window, Tr(L"{0} now does {1}.", {PadText(editor.layout, input), label}));
        return;
    }
    std::wstring status = Tr(L"{0} now does {1}.", {PadText(editor.layout, input), label});
    for (auto& [other, bound] : editor.buttons) {
        if (other == button || bound != input) {
            continue;
        }
        bound.clear();
        if (const std::wstring losers = FunctionsOn(other); !losers.empty()) {
            status += L" " + Tr(L"{0} has no button now.", {losers});
        }
    }
    editor.buttons[std::string(button)] = input;
    ShowRows(editor);
    ShowStatus(window, status);
}

// Takes a key for the selected function. A key that another function had moves to this one.
void ChangeKey(HWND window, Editor& editor) {
    const int row = SelectedRow(editor);
    const auto functions = Game::Functions();
    if (editor.pad && row >= 0) {
        BindButton(window, editor, functions[row]);
        return;
    }
    if (row >= static_cast<int>(functions.size())) {
        ChangeHotkey(window, editor, row - functions.size() + FirstHotkey);
        return;
    }
    if (row < 0) {
        ShowStatus(window, Tr(L"Pick a game function first."));
        return;
    }
    const std::wstring label = Tr(Wide(functions[row].label));
    const std::string key = CaptureKey(window, editor, label);
    if (key.empty()) {
        ShowStatus(window, Tr(L"No key was pressed; {0} keeps its key.", {label}));
        return;
    }
    if (const std::string_view owner = InputOwner(editor.keys, editor.hotkeys, key, row);
        !owner.empty()) {
        ShowStatus(window, Tr(L"{0} is already used by {1}; {2} keeps its key.",
                              {KeyText(key), Tr(Wide(owner)), label}));
        return;
    }
    std::wstring status = Tr(L"{0} now does {1}.", {KeyText(key), label});
    for (size_t i = 0; i < editor.keys.size(); ++i) {
        if (static_cast<int>(i) != row && editor.keys[i] == key) {
            editor.keys[i].clear();
            status += L" " + Tr(L"{0} has no key now.", {Tr(Wide(functions[i].label))});
        }
    }
    editor.keys[row] = key;
    ShowRows(editor);
    ShowStatus(window, status);
}

void Build(HWND window, Editor& editor) {
    SetWindowTextW(window, Tr(editor.pad ? L"Button Bindings" : L"Key Bindings").c_str());
    editor.dpi = GetDpiForWindow(window);
    editor.font =
        CreateFontW(-MulDiv(8, static_cast<int>(editor.dpi), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                    FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");
    RECT frame{0, 0, Scaled(editor, ClientWidth), Scaled(editor, ClientHeight)};
    AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)), editor.dpi);
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    RECT owner{};
    GetWindowRect(GetWindow(window, GW_OWNER), &owner);
    SetWindowPos(window, nullptr, (owner.left + owner.right - width) / 2,
                 (owner.top + owner.bottom - height) / 2, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);

    editor.list =
        MakeControl(editor, window, WC_LISTVIEWW, L"",
                    WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                    IdList, ListArea);
    SendMessageW(editor.list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                 LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    const std::array<const wchar_t*, 3> Headers{L"Game Function", L"Controller",
                                                editor.pad ? L"Button" : L"Key"};
    for (size_t i = 0; i < Headers.size(); ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.cx = Scaled(editor, ColumnWidths[i]);
        std::wstring header = Tr(Headers[i]);
        column.pszText = header.data();
        SendMessageW(editor.list, LVM_INSERTCOLUMNW, i, reinterpret_cast<LPARAM>(&column));
    }
    const auto functions = Game::Functions();
    for (size_t i = 0; i < functions.size(); ++i) {
        const std::wstring label = Tr(Wide(functions[i].label));
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(i);
        item.pszText = const_cast<wchar_t*>(label.c_str());
        SendMessageW(editor.list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
    }
    for (size_t i = FirstHotkey; i < editor.hotkeys.size(); ++i) {
        const std::wstring label = Tr(Wide(Input::KeyboardHotkeys[i].label));
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(functions.size() + i - FirstHotkey);
        item.pszText = const_cast<wchar_t*>(label.c_str());
        SendMessageW(editor.list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
    }
    ShowRows(editor);

    MakeControl(editor, window, WC_STATICW,
                Tr(editor.pad
                       ? L"Double-click a function, then press its button on the controller."
                       : L"Double-click a function, then press its key. Mouse buttons and the "
                         L"wheel count.")
                    .c_str(),
                SS_LEFT, IdStatus, StatusLine);
    MakeControl(editor, window, WC_BUTTONW,
                Tr(editor.pad ? L"Change Button..." : L"Change Key...").c_str(),
                BS_PUSHBUTTON | WS_TABSTOP, IdChange, ChangeButton);
    MakeControl(editor, window, WC_BUTTONW, Tr(editor.pad ? L"Clear Button" : L"Clear Key").c_str(),
                BS_PUSHBUTTON | WS_TABSTOP, IdClear, ClearButton);
    MakeControl(editor, window, WC_BUTTONW, Tr(L"Defaults").c_str(), BS_PUSHBUTTON | WS_TABSTOP,
                IdDefaults, DefaultsButton);
    MakeControl(editor, window, WC_BUTTONW, Tr(L"OK").c_str(), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK,
                OkButton);
    MakeControl(editor, window, WC_BUTTONW, Tr(L"Cancel").c_str(), BS_PUSHBUTTON | WS_TABSTOP,
                IDCANCEL, CancelButton);
    SetFocus(editor.list);
}

INT_PTR CALLBACK EditorProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        Build(window, *reinterpret_cast<Editor*>(lparam));
        return FALSE;
    }
    auto* const editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, DWLP_USER));
    if (editor == nullptr) {
        return FALSE;
    }
    switch (message) {
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case IdChange:
            ChangeKey(window, *editor);
            return TRUE;
        case IdClear:
            if (const int row = SelectedRow(*editor); row >= 0) {
                const auto functions = Game::Functions();
                if (row >= static_cast<int>(functions.size())) {
                    editor->hotkeys[row - functions.size() + FirstHotkey].clear();
                } else if (!editor->pad) {
                    editor->keys[row].clear();
                } else if (const std::string_view button = GameButton(functions[row]);
                           !button.empty()) {
                    editor->buttons[std::string(button)].clear();
                    std::ranges::replace_if(
                        editor->paddles,
                        [&](int paddle) { return PaddlePresses(paddle, functions[row]); }, 0);
                }
                ShowRows(*editor);
            }
            return TRUE;
        case IdDefaults:
            editor->reset = true;
            if (editor->pad) {
                editor->buttons = Input::PadBindings::Defaults();
                editor->paddles = {};
            } else {
                editor->keys = DefaultKeyBindings();
                editor->hotkeys = ResetHotkeys(editor->keys, editor->hotkeys);
            }
            ShowRows(*editor);
            ShowStatus(window, Tr(editor->pad ? L"Every function has its default button again."
                                              : L"Every function has its default key again."));
            return TRUE;
        case IDOK:
        case IDCANCEL:
            EndDialog(window, LOWORD(wparam));
            return TRUE;
        default:
            return FALSE;
        }
    case WM_NOTIFY: {
        const auto* header = reinterpret_cast<const NMHDR*>(lparam);
        if (header->hwndFrom == editor->list && header->code == NM_DBLCLK) {
            ChangeKey(window, *editor);
        }
        return TRUE;
    }
    default:
        return FALSE;
    }
}

} // namespace

// Shows the dialog over owner. Returns whether OK closed it.
static bool Edit(HWND owner, Editor& editor) {
    struct alignas(4) Template {
        DLGTEMPLATE header;
        WORD menu;
        WORD window_class;
        wchar_t title[16];
    };
    Template dialog_template{};
    dialog_template.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    wcscpy_s(dialog_template.title, editor.pad ? L"Button Bindings" : L"Key Bindings");
    const INT_PTR result =
        DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &dialog_template.header, owner,
                                &EditorProc, reinterpret_cast<LPARAM>(&editor));
    DeleteObject(editor.font);
    return result == IDOK;
}

std::optional<KeyBindings> EditKeyBindings(HWND owner, const KeyBindings& keys,
                                           HotkeyInputs& hotkeys) {
    Editor editor;
    editor.keys = keys;
    editor.keys.resize(Game::Functions().size());
    editor.hotkeys = hotkeys;
    if (!Edit(owner, editor)) {
        return std::nullopt;
    }
    hotkeys = editor.hotkeys;
    return editor.reset || editor.keys != keys ? std::optional{editor.keys} : std::nullopt;
}

std::optional<Input::PadBindings::Map> EditPadBindings(HWND owner,
                                                       const Input::PadBindings::Map& buttons,
                                                       PaddleBindings& paddles,
                                                       std::string_view layout) {
    Editor editor;
    editor.pad = true;
    editor.buttons = buttons;
    editor.paddles = paddles;
    editor.layout = layout;
    if (!Edit(owner, editor)) {
        return std::nullopt;
    }
    paddles = editor.paddles;
    return editor.reset || editor.buttons != buttons ? std::optional{editor.buttons} : std::nullopt;
}

std::string CaptureCombination(HWND owner, HFONT font, UINT dpi, const std::wstring& function,
                               bool pad) {
    Editor editor;
    editor.pad = pad;
    editor.font = font;
    editor.dpi = dpi;
    return CaptureKey(owner, editor, function, true);
}

std::wstring CombinationText(std::string_view inputs, bool pad, std::string_view layout) {
    std::wstring text;
    for (const std::string& input : KeysOf(inputs)) {
        text += (text.empty() ? L"" : L" + ") + (pad ? PadText(layout, input) : KeyText(input));
    }
    return text.empty() ? Tr(L"None") : text;
}

std::wstring ButtonUse(const Input::PadBindings::Map& buttons, const PaddleBindings& paddles,
                       std::string_view input) {
    const auto functions = Game::Functions();
    const auto name = [&functions](std::string_view button, const auto& of) {
        const auto function = std::ranges::find(functions, button, of);
        return function != functions.end() ? Tr(Wide(function->label))
                                           : PadText("playstation", button);
    };
    for (const auto& [button, bound] : buttons) {
        if (bound == input) {
            return name(button, &GameButton);
        }
    }
    for (size_t i = 0; i < paddles.size(); ++i) {
        if (paddles[i] > 0 && PaddleNames[i].name == input) {
            return name(PaddleButtons[paddles[i]], [](const Game::Function& function) {
                return PaddleButtons[PaddleChoice(function)];
            });
        }
    }
    return {};
}

} // namespace GrrPort::Launcher
