// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>
#include <QComboBox>
#include <QDialog>
#include <QGroupBox>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTimer>

#include "core/language/language.h"
#include "launcher/pad_commands.h"
#include "launcher/pad_test.h"
#include "launcher/qt/pad_test_dialog.h"
#include "launcher/qt/text.h"

namespace GrrPort::Launcher {

namespace {

// Pixels at 96 DPI in the dialog's client area, as in the Windows launcher.
constexpr int ClientWidth = 560;
constexpr int ClientHeight = 444;
constexpr QRect PadList{QPoint{10, 10}, QPoint{549, 31}};
constexpr QRect ViewArea{QPoint{10, 42}, QSize{PadTest::ViewWidth, PadTest::ViewHeight}};
constexpr QRect RumbleGroup{QPoint{10, 352}, QPoint{275, 403}};
constexpr QRect LargeMotorButton{QPoint{22, 372}, QPoint{141, 394}};
constexpr QRect SmallMotorButton{QPoint{148, 372}, QPoint{263, 394}};
constexpr QRect HintLine{QPoint{10, 416}, QPoint{466, 430}};
constexpr QRect OkButton{QPoint{477, 412}, QPoint{549, 433}};
// Milliseconds between looks at the pad, each of which draws the view.
constexpr int PollMs = 16;

// The pad's own names of PadTest::Inputs.
constexpr std::array<std::string_view, PadTest::Inputs.size()> InputNames{
    "Cross",   "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "L3", "R3",
    "OPTIONS", "SHARE",  "",       "",         "",   "",   "L4", "R4", "L5", "R5"};

QColor ToQt(PadTest::Color color) {
    return {color.red, color.green, color.blue};
}

class Canvas final : public PadTest::Canvas {
public:
    explicit Canvas(QPainter& painter_) : painter{painter_} {}

    void Box(const PadTest::Area& area, PadTest::Color fill, PadTest::Color edge) override {
        Take(fill, edge);
        painter.drawRect(Inside(area));
    }

    void Ellipse(const PadTest::Area& area, PadTest::Color fill, PadTest::Color edge) override {
        Take(fill, edge);
        painter.drawEllipse(Inside(area));
    }

    void Text(const PadTest::Area& area, const std::string& text, PadTest::Color color,
              bool centered) override {
        painter.setPen(ToQt(color));
        painter.drawText(QRect{area.left, area.top, area.right - area.left, area.bottom - area.top},
                         (centered ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter |
                             Qt::TextSingleLine,
                         QString::fromStdString(text));
    }

private:
    void Take(PadTest::Color fill, PadTest::Color edge) {
        painter.setBrush(ToQt(fill));
        painter.setPen(QPen{ToQt(edge), 1.0, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin});
    }

    // An area's shapes are drawn with their one-pixel edge inside it.
    static QRectF Inside(const PadTest::Area& area) {
        return {area.left + 0.5, area.top + 0.5, area.right - area.left - 1.0,
                area.bottom - area.top - 1.0};
    }

    QPainter& painter;
};

class View final : public QWidget {
public:
    View(QWidget* parent, const PadTest::Session& session_) : QWidget{parent}, session{session_} {
        std::ranges::transform(InputNames, names.begin(),
                               [](std::string_view name) { return Language::Text(name); });
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter{this};
        painter.setRenderHint(QPainter::Antialiasing);
        Canvas canvas{painter};
        session.Paint(canvas, names);
    }

private:
    const PadTest::Session& session;
    PadTest::Names names;
};

struct Tester {
    PadTest::Session session;
    // The pads listed, and the one tested: at first the pad asked for, then the one picked.
    std::vector<PadTest::Pad> pads;
    SDL_JoystickID tested = 0;
    QComboBox* list = nullptr;
    View* view = nullptr;
    QPushButton* large_motor = nullptr;
    QPushButton* small_motor = nullptr;
};

// Lists the pads connected now and tests the one shown: the one tested before while it is
// connected, else the pad with wanted, else the first.
void ShowPads(Tester& tester, const std::string& wanted) {
    tester.pads = tester.session.Pads();
    tester.list->clear();
    if (tester.pads.empty()) {
        tester.list->addItem(Tr("No gamepads detected"));
    }
    for (size_t i = 0; i < tester.pads.size(); ++i) {
        tester.list->addItem(Tr("{0}: {1}", {std::to_string(i + 1), tester.pads[i].name}));
    }
    auto pad = std::ranges::find(tester.pads, tester.tested, &PadTest::Pad::id);
    if (!wanted.empty() || pad == tester.pads.end()) {
        pad = std::ranges::find(tester.pads, wanted, &PadTest::Pad::guid);
    }
    const int shown = pad != tester.pads.end() ? static_cast<int>(pad - tester.pads.begin()) : 0;
    tester.list->setCurrentIndex(shown);
    tester.list->setEnabled(!tester.pads.empty());
    const SDL_JoystickID picked = tester.pads.empty() ? 0 : tester.pads[shown].id;
    if (picked != tester.tested) {
        tester.session.Open(picked);
        tester.tested = picked;
    }
}

// Reads the pad, lists the pads again when one comes or goes, and draws the view again.
void Look(Tester& tester) {
    tester.session.Update();
    if (!std::ranges::equal(tester.session.Pads(), tester.pads, {}, &PadTest::Pad::id,
                            &PadTest::Pad::id)) {
        ShowPads(tester, {});
    }
    const bool rumble = tester.session.CanRumble();
    tester.large_motor->setEnabled(rumble);
    tester.small_motor->setEnabled(rumble);
    tester.view->update();
}

QPushButton* MakeButton(QDialog& dialog, std::string_view text, const QRect& area) {
    auto* const button = new QPushButton{Tr(text), &dialog};
    button->setGeometry(area);
    return button;
}

} // namespace

void TestPad(QWidget* owner, const std::string& guid) {
    // The pads move no window while the dialog reads them.
    const PadCommands::Pause pause;
    Tester tester;
    QDialog dialog{owner};
    dialog.setWindowTitle(Tr("Test Controller Input"));
    dialog.setFixedSize(ClientWidth, ClientHeight);
    dialog.setFont(DialogFont());

    tester.list = new QComboBox{&dialog};
    tester.list->setGeometry(PadList);
    tester.view = new View{&dialog, tester.session};
    tester.view->setGeometry(ViewArea);
    auto* const group = new QGroupBox{Tr("Rumble"), &dialog};
    group->setGeometry(RumbleGroup);
    tester.large_motor = MakeButton(dialog, "Large Motor", LargeMotorButton);
    tester.small_motor = MakeButton(dialog, "Small Motor", SmallMotorButton);
    auto* const hint = new QLabel{Tr("Hold {0} to close.", {"OPTIONS + SHARE"}), &dialog};
    hint->setGeometry(HintLine);
    // A label puts right-to-left text at its right otherwise.
    hint->setAlignment(Qt::AlignLeft | Qt::AlignAbsolute | Qt::AlignTop);
    QPushButton* const ok = MakeButton(dialog, "OK", OkButton);
    ok->setDefault(true);

    QObject::connect(tester.list, &QComboBox::activated, &dialog, [&tester](int picked) {
        if (picked >= 0 && picked < static_cast<int>(tester.pads.size()) &&
            tester.pads[picked].id != tester.tested) {
            tester.tested = tester.pads[picked].id;
            tester.session.Open(tester.tested);
            Look(tester);
        }
    });
    QObject::connect(tester.large_motor, &QPushButton::clicked, &dialog,
                     [&tester] { tester.session.Rumble(true); });
    QObject::connect(tester.small_motor, &QPushButton::clicked, &dialog,
                     [&tester] { tester.session.Rumble(false); });
    QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);

    ShowPads(tester, guid);
    Look(tester);
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &dialog, [&tester, &dialog] {
        Look(tester);
        if (tester.session.HeldToClose()) {
            dialog.accept();
        }
    });
    timer.start(PollMs);
    ok->setFocus();
    dialog.exec();
}

} // namespace GrrPort::Launcher
