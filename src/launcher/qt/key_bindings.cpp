// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cctype>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <QDialog>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QWheelEvent>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>

#include "input/game_functions.h"
#include "input/input_handler.h"
#include "input/pad_bindings.h"
#include "launcher/pad_commands.h"
#include "launcher/qt/key_bindings.h"
#include "launcher/qt/text.h"

namespace GrrPort::Launcher {

namespace {

namespace Game = Input::GameFunctions;

// Pixels at 96 DPI in the dialog's client area, as in the Windows launcher.
constexpr int ClientWidth = 560;
constexpr int ClientHeight = 430;
constexpr QRect ListArea{QPoint{10, 10}, QPoint{549, 347}};
// Down to the buttons: a text that fits one line of Tahoma can take two of the wider Noto Sans.
constexpr QRect StatusLine{QPoint{10, 358}, QPoint{549, 393}};
constexpr QRect ChangeButton{QPoint{10, 398}, QPoint{109, 419}};
constexpr QRect ClearButton{QPoint{116, 398}, QPoint{205, 419}};
constexpr QRect DefaultsButton{QPoint{212, 398}, QPoint{301, 419}};
constexpr QRect OkButton{QPoint{394, 398}, QPoint{466, 419}};
constexpr QRect CancelButton{QPoint{475, 398}, QPoint{547, 419}};
constexpr std::array<int, 3> ColumnWidths{180, 185, 140};
constexpr int RowHeight = 19;
constexpr int CaptureWidth = 320;
constexpr int CaptureHeight = 90;
constexpr int CaptureSeconds = 5;
constexpr size_t CombinationInputs = 3;
constexpr int PadPollMs = 15;
// A trigger counts as pressed past half its travel.
constexpr Sint16 TriggerPressed = 16384;

// X11 key symbols, which Qt reports as a key's native virtual key under X11 and Wayland.
constexpr quint32 FirstKeypadSymbol = 0xff80;
constexpr quint32 LastKeypadSymbol = 0xffbd;
constexpr quint32 LeftMetaSymbol = 0xffe7;
constexpr quint32 RightMetaSymbol = 0xffe8;
#ifdef __APPLE__
// macOS's virtual key codes, which Qt reports as a key's native virtual key there.
constexpr quint32 RightShiftSymbol = 0x3c;
constexpr quint32 RightControlSymbol = 0x3e;
constexpr quint32 RightAltSymbol = 0x3d;
constexpr quint32 RightSuperSymbol = 0x36;
#else
constexpr quint32 RightShiftSymbol = 0xffe2;
constexpr quint32 RightControlSymbol = 0xffe4;
constexpr quint32 RightAltSymbol = 0xffea;
constexpr quint32 RightSuperSymbol = 0xffec;
#endif

#ifdef __linux__
// The US layout's names of the keys from the number row's 1 on, by X11 key code, which Qt reports
// as a key's native scan code under X11 and Wayland.
constexpr quint32 FirstPlace = 10;
constexpr quint32 NumberRow = 10;
constexpr std::array<std::string_view, 52> PlaceNames{
    "1",        "2",         "3",      "4",      "5",         "6",         "7",          "8",
    "9",        "0",         "minus",  "equals", "backspace", "tab",       "q",          "w",
    "e",        "r",         "t",      "y",      "u",         "i",         "o",          "p",
    "lbracket", "rbracket",  "enter",  "lctrl",  "a",         "s",         "d",          "f",
    "g",        "h",         "j",      "k",      "l",         "semicolon", "apostrophe", "grave",
    "lshift",   "backslash", "z",      "x",      "c",         "v",         "b",          "n",
    "m",        "comma",     "period", "slash"};
static_assert(PlaceNames.back() == "slash");
#endif

// --------------------------------------------------------------------------------- key names

// The input config's names of the keys and buttons whose text is not the name capitalised.
constexpr std::pair<std::string_view, std::string_view> KeyTexts[]{
    {"space", "Space"},
    {"escape", "Esc"},
    {"enter", "Enter"},
    {"backspace", "Backspace"},
    {"tab", "Tab"},
    {"capslock", "Caps Lock"},
    {"lshift", "Left Shift"},
    {"rshift", "Right Shift"},
    {"lctrl", "Left Ctrl"},
    {"rctrl", "Right Ctrl"},
    {"lalt", "Left Alt"},
    {"ralt", "Right Alt"},
    {"lwin", "Left Windows"},
    {"rwin", "Right Windows"},
    {"up", "Up Arrow"},
    {"down", "Down Arrow"},
    {"left", "Left Arrow"},
    {"right", "Right Arrow"},
    {"pgup", "Page Up"},
    {"pgdown", "Page Down"},
    {"printscreen", "Print Screen"},
    {"scrolllock", "Scroll Lock"},
    {"pausebreak", "Pause"},
    {"grave", "`"},
    {"minus", "-"},
    {"equals", "="},
    {"lbracket", "["},
    {"rbracket", "]"},
    {"backslash", "\\"},
    {"semicolon", ";"},
    {"apostrophe", "'"},
    {"comma", ","},
    {"period", "."},
    {"slash", "/"},
    {"kpperiod", "Num ."},
    {"kpslash", "Num /"},
    {"kpasterisk", "Num *"},
    {"kpminus", "Num -"},
    {"kpplus", "Num +"},
    {"kpenter", "Num Enter"},
    {"leftbutton", "Left Mouse Button"},
    {"rightbutton", "Right Mouse Button"},
    {"middlebutton", "Middle Mouse Button"},
    {"sidebuttonback", "Mouse Back"},
    {"sidebuttonforward", "Mouse Forward"},
    {"mousewheelup", "Mouse Wheel Up"},
    {"mousewheeldown", "Mouse Wheel Down"},
    {"mousewheelleft", "Mouse Wheel Left"},
    {"mousewheelright", "Mouse Wheel Right"},
};

QString KeyText(std::string_view name) {
    if (name.empty()) {
        return Tr("None");
    }
    for (const auto& [key, text] : KeyTexts) {
        if (key == name) {
            return Tr(text);
        }
    }
    if (name.size() == 3 && name.starts_with("kp") && std::isdigit(name[2])) {
        return Tr("Num {0}", {std::string(name.substr(2))});
    }
    std::string text{name};
    if (name.size() == 1 || (name[0] == 'f' && name.size() <= 3)) {
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::toupper(c); });
    } else {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    }
    return QString::fromStdString(text);
}

// The config name of a key, or empty for one the config cannot name.
std::string KeyName(const QKeyEvent& event) {
    const int key = event.key();
    const quint32 symbol = event.nativeVirtualKey();
    const bool keypad = event.modifiers().testFlag(Qt::KeypadModifier) ||
                        (symbol >= FirstKeypadSymbol && symbol <= LastKeypadSymbol);
    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        return std::string(1, static_cast<char>('a' + (key - Qt::Key_A)));
    }
#ifdef __linux__
    // The number row goes by its place whatever the layout has there, and so do letters outside
    // Latin-1, as the game takes them, and the symbols that Shift changes.
    const quint32 place = event.nativeScanCode() - FirstPlace;
    const bool symbol_or_letter = key < Qt::Key_Escape;
    const bool shift = event.modifiers().testFlag(Qt::ShiftModifier);
    if (place < NumberRow ||
        (place < PlaceNames.size() && symbol_or_letter && (shift || key > 0xff))) {
        return std::string(PlaceNames[place]);
    }
#endif
    if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        return (keypad ? "kp" : "") + std::string(1, static_cast<char>('0' + (key - Qt::Key_0)));
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) {
        return "f" + std::to_string(key - Qt::Key_F1 + 1);
    }
    // The game takes the keypad's numbers without Num Lock too.
    static constexpr std::array<int, 10> KeypadMoves{
        Qt::Key_Insert, Qt::Key_End,   Qt::Key_Down, Qt::Key_PageDown, Qt::Key_Left,
        Qt::Key_Clear,  Qt::Key_Right, Qt::Key_Home, Qt::Key_Up,       Qt::Key_PageUp};
    if (const auto at = std::ranges::find(KeypadMoves, key); keypad && at != KeypadMoves.end()) {
        return "kp" + std::to_string(at - KeypadMoves.begin());
    }
    switch (key) {
    case Qt::Key_Shift:
        return symbol == RightShiftSymbol ? "rshift" : "lshift";
    case Qt::Key_Control:
        return symbol == RightControlSymbol ? "rctrl" : "lctrl";
    case Qt::Key_Alt:
        return symbol == RightAltSymbol ? "ralt" : "lalt";
    case Qt::Key_AltGr:
        return "ralt";
    case Qt::Key_Meta:
        // Alt has the Meta symbols while Shift is held.
        if (symbol == LeftMetaSymbol) {
            return "lalt";
        }
        if (symbol == RightMetaSymbol) {
            return "ralt";
        }
        return symbol == RightSuperSymbol ? "rwin" : "lwin";
    case Qt::Key_Super_L:
        return "lwin";
    case Qt::Key_Super_R:
        return "rwin";
    case Qt::Key_Return:
        return "enter";
    case Qt::Key_Enter:
        return "kpenter";
    case Qt::Key_Space:
        return "space";
    case Qt::Key_Escape:
        return "escape";
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return "tab";
    case Qt::Key_Backspace:
        return "backspace";
    case Qt::Key_CapsLock:
        return "capslock";
    case Qt::Key_Print:
    case Qt::Key_SysReq:
        return "printscreen";
    case Qt::Key_ScrollLock:
        return "scrolllock";
    case Qt::Key_Pause:
        return "pausebreak";
    case Qt::Key_Insert:
        return "insert";
    case Qt::Key_Delete:
        return keypad ? "kpperiod" : "delete";
    case Qt::Key_Home:
        return "home";
    case Qt::Key_End:
        return "end";
    case Qt::Key_PageUp:
        return "pgup";
    case Qt::Key_PageDown:
        return "pgdown";
    case Qt::Key_Up:
        return "up";
    case Qt::Key_Down:
        return "down";
    case Qt::Key_Left:
        return "left";
    case Qt::Key_Right:
        return "right";
    case Qt::Key_QuoteLeft:
        return "grave";
    case Qt::Key_Minus:
        return keypad ? "kpminus" : "minus";
    case Qt::Key_Equal:
        return keypad ? "" : "equals";
    case Qt::Key_BracketLeft:
        return "lbracket";
    case Qt::Key_BracketRight:
        return "rbracket";
    case Qt::Key_Backslash:
        return "backslash";
    case Qt::Key_Semicolon:
        return "semicolon";
    case Qt::Key_Apostrophe:
        return "apostrophe";
    case Qt::Key_Comma:
        return keypad ? "kpperiod" : "comma";
    case Qt::Key_Period:
        return keypad ? "kpperiod" : "period";
    case Qt::Key_Slash:
        return keypad ? "kpslash" : "slash";
    case Qt::Key_Asterisk:
        return keypad ? "kpasterisk" : "";
    case Qt::Key_Plus:
        return keypad ? "kpplus" : "";
    default:
        return {};
    }
}

// ------------------------------------------------------------------------------- pad buttons

// A pad button's name as the layout's prompts show it: the face buttons by position, the rest by
// their print on that pad.
QString PadText(std::string_view layout, std::string_view name) {
    if (name.empty()) {
        return QString{QChar{0x2014}};
    }
    struct Names {
        std::string_view layout;
        std::array<std::string_view, 16> text;
    };
    // Each layout's names, in the order of Order.
    static constexpr std::array<Names, 5> Layouts{{
        {"xbox",
         {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "Menu", "View", "P3", "P1", "P4",
          "P2"}},
        {"switch",
         {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "LS", "RS", "+", "\xe2\x88\x92", "GL", "GR",
          "SR", "SL"}},
        {"steamdeck",
         {"A", "B", "X", "Y", "L1", "R1", "L2", "R2", "L3", "R3", "Menu", "View", "L4", "R4", "L5",
          "R5"}},
        {"steamcontroller",
         {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Stick", "Right Pad", "Start", "Back", "L4",
          "R4", "L5", "R5"}},
        {"playstation",
         {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "L3", "R3", "OPTIONS",
          "SHARE", "LB", "RB", "L Fn", "R Fn"}},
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
        return Tr("D-pad up");
    }
    if (name == "pad_down") {
        return Tr("D-pad down");
    }
    if (name == "pad_left") {
        return Tr("D-pad left");
    }
    if (name == "pad_right") {
        return Tr("D-pad right");
    }
    return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

// ------------------------------------------------------------------------------- key capture

// A popup that takes the next key or mouse button, or a pad button when pad_buttons is true, or
// up to three keys or pad buttons held together when combination_wanted is true, or nothing when
// the countdown ends.
class Capture : public QDialog {
public:
    Capture(QWidget* owner, QString function_name, bool pad_buttons, bool combination_wanted)
        : QDialog{owner, Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint},
          function{std::move(function_name)}, pad{pad_buttons}, combination{combination_wanted} {
        setModal(true);
        setFixedSize(CaptureWidth, CaptureHeight);
        setFont(DialogFont());
        label = new QLabel{this};
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        // Down to the edge: five lines of Noto Sans are taller than Tahoma's.
        label->setGeometry(0, CaptureHeight / 10, CaptureWidth,
                           CaptureHeight - CaptureHeight / 10 - 1);
        label->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        label->setWordWrap(true);
        ShowText();
        QObject::connect(&timer, &QTimer::timeout, this, [this] {
            if (--seconds_left <= 0) {
                Finish({});
            } else {
                ShowText();
            }
        });
        timer.start(1000);
        move(owner->mapToGlobal(owner->rect().center()) - rect().center());
        gamepads = pad && SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (gamepads) {
            int count = 0;
            SDL_JoystickID* const ids = SDL_GetGamepads(&count);
            for (int i = 0; i < count; ++i) {
                if (SDL_Gamepad* const opened = SDL_OpenGamepad(ids[i])) {
                    pads.push_back(opened);
                }
            }
            SDL_free(ids);
            held = PressedPadInputs();
            QObject::connect(&pad_timer, &QTimer::timeout, this, [this] { PollPads(); });
            pad_timer.start(PadPollMs);
        }
    }

    ~Capture() override {
        for (SDL_Gamepad* const opened : pads) {
            SDL_CloseGamepad(opened);
        }
        if (gamepads) {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        }
    }

    /// The key or button taken, or a combination as an input config line's inputs ("lctrl,t");
    /// empty when the countdown ended first.
    std::string key;

protected:
    // Keys reach the popup before Qt uses Tab or Escape itself.
    bool event(QEvent* event) override {
        switch (event->type()) {
        case QEvent::ShortcutOverride:
            event->accept();
            return true;
        case QEvent::KeyPress: {
            const auto* pressed = static_cast<const QKeyEvent*>(event);
            if (pad) {
                // Escape gives up; other keys do nothing.
                if (pressed->key() == Qt::Key_Escape) {
                    Finish({});
                }
            } else if (!pressed->isAutoRepeat()) {
                if (combination) {
                    Press(KeyName(*pressed), KeyId(*pressed));
                } else {
                    Finish(KeyName(*pressed));
                }
            }
            return true;
        }
        case QEvent::KeyRelease: {
            const auto* released = static_cast<const QKeyEvent*>(event);
            if (combination && !pad && !released->isAutoRepeat()) {
                Release(KeyId(*released));
            }
            return true;
        }
        case QEvent::WindowActivate:
            // X11 refuses a grab to a window that is not on screen yet, as in showEvent.
            grabKeyboard();
            grabMouse();
            return QDialog::event(event);
        default:
            return QDialog::event(event);
        }
    }

    // White with a black edge.
    void paintEvent(QPaintEvent*) override {
        QPainter painter{this};
        painter.fillRect(rect(), Qt::white);
        painter.setPen(Qt::black);
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }

    void showEvent(QShowEvent* event) override {
        QDialog::showEvent(event);
        activateWindow();
        setFocus();
    }

    void hideEvent(QHideEvent* event) override {
        releaseMouse();
        releaseKeyboard();
        QDialog::hideEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (pad || combination) {
            return;
        }
        switch (event->button()) {
        case Qt::LeftButton:
            Finish("leftbutton");
            break;
        case Qt::RightButton:
            Finish("rightbutton");
            break;
        case Qt::MiddleButton:
            Finish("middlebutton");
            break;
        case Qt::BackButton:
            Finish("sidebuttonback");
            break;
        case Qt::ForwardButton:
            Finish("sidebuttonforward");
            break;
        default:
            break;
        }
    }

    // Qt counts a turn to the left as positive.
    void wheelEvent(QWheelEvent* event) override {
        if (pad || combination) {
            return;
        }
        const QPoint turn = event->angleDelta();
        if (turn.y() != 0) {
            Finish(turn.y() > 0 ? "mousewheelup" : "mousewheeldown");
        } else if (turn.x() != 0) {
            Finish(turn.x() > 0 ? "mousewheelleft" : "mousewheelright");
        }
    }

private:
    // The same for a key's press and release: other keys held change its symbol, not its place.
    static std::string KeyId(const QKeyEvent& event) {
        return std::to_string(event.nativeScanCode() != 0 ? event.nativeScanCode()
                                                          : static_cast<quint32>(event.key()));
    }

    void ShowText() {
        const std::string_view text =
            pad && combination ? "Hold up to three buttons on the controller together for\n{0}\n\n"
                                 "Nothing changes in {1} s."
            : pad         ? "Press a button on the controller for\n{0}\n\nNothing changes in {1} s."
            : combination ? "Hold up to three keys together for\n{0}\n\nNothing changes in {1} s."
                          : "Press a key or mouse button for\n{0}\n\nNothing changes in {1} s.";
        label->setText(Tr(text, {function.toStdString(), std::to_string(seconds_left)}));
    }

    // The pad buttons and back paddles pressed now on any open pad.
    std::set<std::string_view> PressedPadInputs() const {
        SDL_UpdateGamepads();
        std::set<std::string_view> pressed;
        for (SDL_Gamepad* const opened : pads) {
            for (const PadInput& input : PadInputs) {
                const bool on = input.button != SDL_GAMEPAD_BUTTON_INVALID
                                    ? SDL_GetGamepadButton(opened, input.button)
                                    : SDL_GetGamepadAxis(opened, input.axis) > TriggerPressed;
                if (on) {
                    pressed.insert(input.name);
                }
            }
        }
        return pressed;
    }

    // Takes the first pad button pressed since the popup opened, or a combination of them once
    // they are all released.
    void PollPads() {
        const std::set<std::string_view> pressed = PressedPadInputs();
        std::erase_if(held, [&](std::string_view name) { return !pressed.contains(name); });
        if (combination) {
            for (const std::string_view name : pressed) {
                if (!held.contains(name)) {
                    Press(std::string(name), std::string(name));
                }
            }
            for (const std::string& name : std::set{down}) {
                if (!pressed.contains(name)) {
                    Release(name);
                }
            }
            return;
        }
        for (const std::string_view name : pressed) {
            if (!held.contains(name)) {
                Finish(std::string(name));
                return;
            }
        }
    }

    // Adds an input to the combination; a key the input handler does not know is passed over.
    void Press(const std::string& input, const std::string& id) {
        if (!pad && !Input::string_to_keyboard_key_map.contains(input)) {
            return;
        }
        if (inputs.size() < CombinationInputs && std::ranges::find(inputs, input) == inputs.end()) {
            inputs.push_back(input);
        }
        down.insert(id);
    }

    // Takes the combination once nothing is held.
    void Release(const std::string& id) {
        down.erase(id);
        if (done || !down.empty() || inputs.empty()) {
            return;
        }
        std::string joined;
        for (const std::string& input : inputs) {
            joined += (joined.empty() ? "" : ",") + input;
        }
        Take(std::move(joined));
    }

    // A key the config cannot name ends the capture with no key; a name the input handler does
    // not know is passed over.
    void Finish(std::string taken) {
        if (!done && (taken.empty() || pad || Input::string_to_keyboard_key_map.contains(taken))) {
            Take(std::move(taken));
        }
    }

    void Take(std::string taken) {
        key = std::move(taken);
        done = true;
        timer.stop();
        pad_timer.stop();
        accept();
    }

    // The pads move no window while the popup reads them.
    PadCommands::Pause pause;
    QString function;
    // Takes a pad button instead of a key or mouse button.
    bool pad = false;
    // Takes up to three keys or pad buttons held together, once they are all released.
    bool combination = false;
    QLabel* label = nullptr;
    QTimer timer;
    QTimer pad_timer;
    int seconds_left = CaptureSeconds;
    bool done = false;
    bool gamepads = false;
    std::vector<SDL_Gamepad*> pads;
    // Pad buttons held since before the popup opened, which count once released.
    std::set<std::string_view> held;
    // A combination's inputs in the order pressed, and what is held now: keys by KeyId, pad
    // buttons by name.
    std::vector<std::string> inputs;
    std::set<std::string> down;
};

// Waits for a key or mouse button over owner, for a pad button when pad is set, or for up to three
// held together when combination is set. Empty when the countdown ends first.
std::string CaptureInput(QWidget* owner, const QString& function, bool pad, bool combination) {
    Capture capture{owner, function, pad, combination};
    capture.exec();
    return capture.key;
}

// ------------------------------------------------------------------------------------ dialog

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
    QDialog* dialog = nullptr;
    QTableWidget* list = nullptr;
    QLabel* status = nullptr;
};

// The pad button bound to a function's PlayStation button, both of them for the gravity slide, and
// the back paddles that press it; blank for a function on the left stick.
QString PadCell(const Editor& editor, const Game::Function& function) {
    const std::string_view button = GameButton(function);
    if (button.empty()) {
        return {};
    }
    const auto text = [&](std::string_view name) {
        const auto bound = editor.buttons.find(name);
        return bound != editor.buttons.end() && !bound->second.empty()
                   ? PadText(editor.layout, bound->second)
                   : QString{};
    };
    QString names = text(button);
    if (button == "l2") {
        const QString second = text("r2");
        names += (names.isEmpty() || second.isEmpty() ? QString{} : QStringLiteral(" + ")) + second;
    }
    for (size_t i = 0; i < editor.paddles.size(); ++i) {
        if (PaddlePresses(editor.paddles[i], function)) {
            names += (names.isEmpty() ? QString{} : QStringLiteral(", ")) +
                     PadText(editor.layout, PaddleNames[i].name);
        }
    }
    return names.isEmpty() ? PadText(editor.layout, {}) : names;
}

void ShowRows(const Editor& editor) {
    const auto functions = Game::Functions();
    for (size_t i = 0; i < functions.size(); ++i) {
        const int row = static_cast<int>(i);
        editor.list->item(row, 1)->setText(Tr(functions[i].pad));
        editor.list->item(row, 2)->setText(editor.pad ? PadCell(editor, functions[i])
                                                      : KeyText(editor.keys[i]));
    }
    for (size_t i = FirstHotkey; i < editor.hotkeys.size(); ++i) {
        editor.list->item(static_cast<int>(functions.size() + i - FirstHotkey), 2)
            ->setText(CombinationText(editor.hotkeys[i], false, {}));
    }
}

int SelectedRow(const Editor& editor) {
    const auto selected = editor.list->selectionModel()->selectedRows();
    return selected.isEmpty() ? -1 : selected.front().row();
}

// Takes up to three keys held together for a hotkey, unless something else has them.
void ChangeHotkey(Editor& editor, size_t index) {
    const QString label = Tr(Input::KeyboardHotkeys[index].label);
    const std::string inputs = CaptureInput(editor.dialog, label, false, true);
    if (inputs.empty()) {
        editor.status->setText(Tr("No key was pressed; {0} keeps its key.", {label.toStdString()}));
        return;
    }
    if (const std::string_view owner =
            InputOwner(editor.keys, editor.hotkeys, inputs, Game::Functions().size() + index);
        !owner.empty()) {
        editor.status->setText(Tr("{0} is already used by {1}; {2} keeps its key.",
                                  {CombinationText(inputs, false, {}).toStdString(),
                                   Tr(owner).toStdString(), label.toStdString()}));
        return;
    }
    editor.hotkeys[index] = inputs;
    ShowRows(editor);
    editor.status->setText(
        Tr("{0} now does {1}.",
           {CombinationText(inputs, false, {}).toStdString(), label.toStdString()}));
}

// The functions on a PlayStation button, for the status line. L3 and R3 have none.
QString FunctionsOn(std::string_view button) {
    QString names;
    for (const Game::Function& function : Game::Functions()) {
        if (GameButton(function) == button) {
            names += (names.isEmpty() ? QString{} : QStringLiteral(", ")) + Tr(function.label);
        }
    }
    return names;
}

// Takes a pad button for a function's PlayStation button. A pad button that another PlayStation
// button had moves to this one, and a back paddle presses it beside its pad button.
void BindButton(Editor& editor, const Game::Function& function) {
    const QString label = Tr(function.label);
    const std::string_view button = GameButton(function);
    if (button.empty()) {
        editor.status->setText(Tr("{0} is not on one button.", {label.toStdString()}));
        return;
    }
    const std::string input = CaptureInput(editor.dialog, label, true, false);
    if (input.empty()) {
        editor.status->setText(
            Tr("No button was pressed; {0} keeps its button.", {label.toStdString()}));
        return;
    }
    const std::string name = PadText(editor.layout, input).toStdString();
    if (const auto paddle = std::ranges::find(PaddleNames, input, &PaddleName::name);
        paddle != PaddleNames.end()) {
        editor.paddles[paddle - PaddleNames.begin()] = PaddleChoice(function);
        ShowRows(editor);
        editor.status->setText(Tr("{0} now does {1}.", {name, label.toStdString()}));
        return;
    }
    QString status = Tr("{0} now does {1}.", {name, label.toStdString()});
    for (auto& [other, bound] : editor.buttons) {
        if (other == button || bound != input) {
            continue;
        }
        bound.clear();
        if (const QString losers = FunctionsOn(other); !losers.isEmpty()) {
            status += QLatin1Char(' ') + Tr("{0} has no button now.", {losers.toStdString()});
        }
    }
    editor.buttons[std::string(button)] = input;
    ShowRows(editor);
    editor.status->setText(status);
}

// Takes a key for the selected function. A key that another function had moves to this one.
void ChangeKey(Editor& editor) {
    const int row = SelectedRow(editor);
    const auto functions = Game::Functions();
    if (row < 0) {
        editor.status->setText(Tr("Pick a game function first."));
        return;
    }
    if (editor.pad) {
        BindButton(editor, functions[row]);
        return;
    }
    if (row >= static_cast<int>(functions.size())) {
        ChangeHotkey(editor, row - functions.size() + FirstHotkey);
        return;
    }
    const QString label = Tr(functions[row].label);
    const std::string key = CaptureInput(editor.dialog, label, false, false);
    if (key.empty()) {
        editor.status->setText(Tr("No key was pressed; {0} keeps its key.", {label.toStdString()}));
        return;
    }
    if (const std::string_view owner = InputOwner(editor.keys, editor.hotkeys, key, row);
        !owner.empty()) {
        editor.status->setText(
            Tr("{0} is already used by {1}; {2} keeps its key.",
               {KeyText(key).toStdString(), Tr(owner).toStdString(), label.toStdString()}));
        return;
    }
    QString status = Tr("{0} now does {1}.", {KeyText(key).toStdString(), label.toStdString()});
    for (size_t i = 0; i < editor.keys.size(); ++i) {
        if (static_cast<int>(i) != row && editor.keys[i] == key) {
            editor.keys[i].clear();
            status += QLatin1Char(' ') +
                      Tr("{0} has no key now.", {Tr(functions[i].label).toStdString()});
        }
    }
    editor.keys[row] = key;
    ShowRows(editor);
    editor.status->setText(status);
}

// Leaves the selected function or hotkey without a key or button.
void ClearRow(Editor& editor) {
    const int row = SelectedRow(editor);
    if (row < 0) {
        return;
    }
    const auto functions = Game::Functions();
    if (row >= static_cast<int>(functions.size())) {
        editor.hotkeys[row - functions.size() + FirstHotkey].clear();
    } else if (!editor.pad) {
        editor.keys[row].clear();
    } else if (const std::string_view button = GameButton(functions[row]); !button.empty()) {
        editor.buttons[std::string(button)].clear();
        std::ranges::replace_if(
            editor.paddles, [&](int paddle) { return PaddlePresses(paddle, functions[row]); }, 0);
    }
    ShowRows(editor);
}

void SetDefaults(Editor& editor) {
    editor.reset = true;
    if (editor.pad) {
        editor.buttons = Input::PadBindings::Defaults();
        editor.paddles = {};
    } else {
        editor.keys = DefaultKeyBindings();
        editor.hotkeys = ResetHotkeys(editor.keys, editor.hotkeys);
    }
    ShowRows(editor);
    editor.status->setText(Tr(editor.pad ? "Every function has its default button again."
                                         : "Every function has its default key again."));
}

QPushButton* MakeButton(QDialog* dialog, std::string_view text, const QRect& area) {
    auto* const button = new QPushButton{Tr(text), dialog};
    button->setGeometry(area);
    button->setAutoDefault(false);
    return button;
}

// Shows the dialog over owner. Returns whether OK closed it.
bool Edit(QWidget* owner, Editor& editor) {
    QDialog dialog{owner};
    dialog.setWindowTitle(Tr(editor.pad ? "Button Bindings" : "Key Bindings"));
    dialog.setFixedSize(ClientWidth, ClientHeight);
    dialog.setFont(DialogFont());
    editor.dialog = &dialog;

    std::vector<std::string_view> labels;
    for (const Game::Function& function : Game::Functions()) {
        labels.push_back(function.label);
    }
    for (size_t i = FirstHotkey; i < editor.hotkeys.size(); ++i) {
        labels.push_back(Input::KeyboardHotkeys[i].label);
    }
    editor.list = new QTableWidget{static_cast<int>(labels.size()), 3, &dialog};
    editor.list->setGeometry(ListArea);
    editor.list->setSelectionBehavior(QAbstractItemView::SelectRows);
    editor.list->setSelectionMode(QAbstractItemView::SingleSelection);
    editor.list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    editor.list->setTabKeyNavigation(false);
    editor.list->setWordWrap(false);
    editor.list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor.list->verticalHeader()->hide();
    editor.list->verticalHeader()->setDefaultSectionSize(RowHeight);
    editor.list->horizontalHeader()->setSectionsClickable(false);
    editor.list->horizontalHeader()->setHighlightSections(false);
    editor.list->horizontalHeader()->setStretchLastSection(true);
    editor.list->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    editor.list->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    const std::array<std::string_view, 3> Headers{"Game Function", "Controller",
                                                  editor.pad ? "Button" : "Key"};
    for (size_t i = 0; i < Headers.size(); ++i) {
        const int column = static_cast<int>(i);
        editor.list->setHorizontalHeaderItem(column, new QTableWidgetItem{Tr(Headers[i])});
        editor.list->setColumnWidth(column, ColumnWidths[i]);
    }
    for (size_t i = 0; i < labels.size(); ++i) {
        const int row = static_cast<int>(i);
        editor.list->setItem(row, 0, new QTableWidgetItem{Tr(labels[i])});
        editor.list->setItem(row, 1, new QTableWidgetItem{});
        editor.list->setItem(row, 2, new QTableWidgetItem{});
    }
    ShowRows(editor);

    editor.status = new QLabel{
        Tr(editor.pad ? "Double-click a function, then press its button on the controller."
                      : "Double-click a function, then press its key. Mouse buttons and the wheel "
                        "count."),
        &dialog};
    editor.status->setGeometry(StatusLine);
    // A label puts right-to-left text at its right otherwise.
    editor.status->setAlignment(Qt::AlignLeft | Qt::AlignAbsolute | Qt::AlignTop);
    editor.status->setWordWrap(true);
    QPushButton* const change =
        MakeButton(&dialog, editor.pad ? "Change Button..." : "Change Key...", ChangeButton);
    QPushButton* const clear =
        MakeButton(&dialog, editor.pad ? "Clear Button" : "Clear Key", ClearButton);
    QPushButton* const defaults = MakeButton(&dialog, "Defaults", DefaultsButton);
    QPushButton* const ok = MakeButton(&dialog, "OK", OkButton);
    QPushButton* const cancel = MakeButton(&dialog, "Cancel", CancelButton);
    ok->setDefault(true);

    QObject::connect(editor.list, &QTableWidget::cellDoubleClicked, &dialog,
                     [&editor] { ChangeKey(editor); });
    QObject::connect(change, &QPushButton::clicked, &dialog, [&editor] { ChangeKey(editor); });
    QObject::connect(clear, &QPushButton::clicked, &dialog, [&editor] { ClearRow(editor); });
    QObject::connect(defaults, &QPushButton::clicked, &dialog, [&editor] { SetDefaults(editor); });
    QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);

    editor.list->setFocus();
    return dialog.exec() == QDialog::Accepted;
}

} // namespace

std::optional<KeyBindings> EditKeyBindings(QWidget* owner, const KeyBindings& keys,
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

std::optional<Input::PadBindings::Map> EditPadBindings(QWidget* owner,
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

std::string CaptureCombination(QWidget* owner, const QString& function, bool pad) {
    return CaptureInput(owner, function, pad, true);
}

QString CombinationText(std::string_view inputs, bool pad, std::string_view layout) {
    QString text;
    for (const std::string& input : KeysOf(inputs)) {
        text += (text.isEmpty() ? QString{} : QStringLiteral(" + ")) +
                (pad ? PadText(layout, input) : KeyText(input));
    }
    return text.isEmpty() ? Tr("None") : text;
}

QString ButtonUse(const Input::PadBindings::Map& buttons, const PaddleBindings& paddles,
                  std::string_view input) {
    const auto functions = Game::Functions();
    const auto name = [&functions](std::string_view button, const auto& of) {
        const auto function = std::ranges::find(functions, button, of);
        return function != functions.end() ? Tr(function->label) : PadText("playstation", button);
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
