// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QTableWidget>
#include <cmrc/cmrc.hpp>

#include "common/path_util.h"
#include "core/game_check/trophy_list.h"
#include "core/language/language.h"
#include "launcher/qt/art.h"
#include "launcher/qt/text.h"
#include "launcher/qt/trophy_viewer.h"

CMRC_DECLARE(res);

namespace GrrPort::Launcher {

namespace {

// Pixels at 96 DPI in the dialog's client area, as in the Windows launcher.
constexpr int ClientWidth = 640;
constexpr int ClientHeight = 470;
constexpr QRect ProgressLine{QPoint{10, 10}, QPoint{629, 24}};
constexpr std::array<QRect, 3> FilterBoxes{
    QRect{QPoint{10, 32}, QPoint{209, 48}},
    QRect{QPoint{216, 32}, QPoint{425, 48}},
    QRect{QPoint{432, 32}, QPoint{629, 48}},
};
constexpr QRect ListArea{QPoint{10, 58}, QPoint{629, 397}};
// The description of the trophy picked, which the list cuts where its column ends. It reaches down
// to the button, since two lines of Noto Sans are taller than Tahoma's.
constexpr QRect DetailLine{QPoint{10, 404}, QPoint{629, 437}};
constexpr QRect OkButton{QPoint{557, 438}, QPoint{629, 459}};
// The list's columns: the trophy's picture, name, description, time earned and grade.
constexpr std::array<std::string_view, 5> Headers{"Trophy", "Name", "Description", "Time Unlocked",
                                                  "Type"};
constexpr std::array<int, 5> ColumnWidths{68, 140, 228, 110, 52};
constexpr int DetailColumn = 2;
constexpr int TimeColumn = 3;
constexpr int GradeColumn = 4;
constexpr int RowHeight = 49;
constexpr int IconSize = 48;
constexpr int GradeSize = 32;
constexpr std::array<char, 4> Grades{'B', 'S', 'G', 'P'};
constexpr std::array<const char*, Grades.size()> GradeFiles{
    "src/resources/bronze.png", "src/resources/silver.png", "src/resources/gold.png",
    "src/resources/platinum.png"};

// The filters: the earned trophies, the others, and the hidden ones among the others.
constexpr std::array<std::string_view, 3> Filters{
    "Show Earned Trophies", "Show Not Earned Trophies", "Show Hidden Trophies"};
constexpr std::array<bool, 3> FilterDefaults{true, true, false};
constexpr size_t EarnedFilter = 0;
constexpr size_t NotEarnedFilter = 1;
constexpr size_t HiddenFilter = 2;

struct Viewer {
    std::vector<Trophies::Trophy> trophies;
    // The grades' pictures, then each trophy's.
    std::vector<QPixmap> pictures;
    std::array<QCheckBox*, Filters.size()> filters{};
    QTableWidget* list = nullptr;
    QLabel* detail = nullptr;
};

// A picture for the list, drawn inner pixels across in the middle of a white square. A picture
// that does not load leaves the square white.
QPixmap Square(const QImage& picture, int inner, qreal ratio) {
    return Art::Render(IconSize, IconSize, ratio, [&](QPainter& painter) {
        // One more, as a fractional ratio leaves the last device pixels half filled.
        painter.fillRect(0, 0, IconSize + 1, IconSize + 1, Qt::white);
        if (!picture.isNull()) {
            const int edge = (IconSize - inner) / 2;
            // Scaled to its device pixels first, which keeps a picture that shrinks a lot smooth.
            painter.drawImage(QRect{edge, edge, inner, inner},
                              picture.scaled(QSize{inner, inner} * ratio, Qt::IgnoreAspectRatio,
                                             Qt::SmoothTransformation));
        }
    });
}

// The list's pictures: the built-in ones of the four grades, then each trophy's own.
void MakePictures(Viewer& viewer, qreal ratio) {
    const cmrc::embedded_filesystem files = cmrc::res::get_filesystem();
    for (const char* const name : GradeFiles) {
        const cmrc::file file = files.open(name);
        viewer.pictures.push_back(
            Square(QImage::fromData(reinterpret_cast<const uchar*>(file.begin()),
                                    static_cast<int>(file.size())),
                   GradeSize, ratio));
    }
    for (const Trophies::Trophy& trophy : viewer.trophies) {
        const QImage picture{QString::fromStdString(Common::FS::PathToUTF8String(trophy.icon))};
        viewer.pictures.push_back(Square(picture, IconSize, ratio));
    }
}

QTableWidgetItem* PictureCell(const QPixmap& picture) {
    auto* const item = new QTableWidgetItem;
    item->setData(Qt::DecorationRole, picture);
    return item;
}

// Lists the trophies that pass the filters: a hidden trophy the player has not earned needs the
// hidden filter as well.
void FillList(const Viewer& viewer) {
    viewer.list->setRowCount(0);
    viewer.list->scrollToTop();
    for (size_t i = 0; i < viewer.trophies.size(); ++i) {
        const Trophies::Trophy& trophy = viewer.trophies[i];
        if (!viewer.filters[trophy.earned ? EarnedFilter : NotEarnedFilter]->isChecked() ||
            (!trophy.earned && trophy.hidden && !viewer.filters[HiddenFilter]->isChecked())) {
            continue;
        }
        const int row = viewer.list->rowCount();
        viewer.list->insertRow(row);
        viewer.list->setItem(row, 0, PictureCell(viewer.pictures[Grades.size() + i]));
        viewer.list->setItem(row, 1, new QTableWidgetItem{QString::fromStdString(trophy.name)});
        // A description's line breaks are spaces in the list.
        QString detail = QString::fromStdString(trophy.detail);
        detail.replace(QLatin1Char('\n'), QLatin1Char(' '));
        detail.replace(QLatin1Char('\r'), QLatin1Char(' '));
        viewer.list->setItem(row, DetailColumn, new QTableWidgetItem{detail});
        if (trophy.earned && trophy.earned_at != 0) {
            // In the player's short date and time formats.
            const QDateTime time =
                QDateTime::fromSecsSinceEpoch(static_cast<qint64>(trophy.earned_at));
            viewer.list->setItem(
                row, TimeColumn,
                new QTableWidgetItem{QLocale::system().toString(time, QLocale::ShortFormat)});
        }
        size_t grade = 0;
        for (size_t g = 0; g < Grades.size(); ++g) {
            if (Grades[g] == trophy.grade) {
                grade = g;
            }
        }
        viewer.list->setItem(row, GradeColumn, PictureCell(viewer.pictures[grade]));
    }
    viewer.detail->clear();
}

// Shows the description of the trophy picked under the list.
void ShowDetail(const Viewer& viewer) {
    const QModelIndexList picked = viewer.list->selectionModel()->selectedRows(DetailColumn);
    viewer.detail->setText(picked.isEmpty() ? QString{} : picked.front().data().toString());
}

} // namespace

void ShowTrophies(QWidget* owner) {
    Viewer viewer;
    size_t earned = 0;
    for (Trophies::List& list : Trophies::Read(Language::Current())) {
        for (Trophies::Trophy& trophy : list.trophies) {
            earned += trophy.earned ? 1 : 0;
            viewer.trophies.push_back(std::move(trophy));
        }
    }
    const size_t total = viewer.trophies.size();
    MakePictures(viewer, owner->devicePixelRatioF());

    QDialog dialog{owner};
    dialog.setWindowTitle(Tr("Trophies"));
    dialog.setFixedSize(ClientWidth, ClientHeight);
    dialog.setFont(DialogFont());

    auto* const progress =
        new QLabel{total == 0 ? Tr("No trophies found.")
                              : Tr("Progress: {0}% ({1}/{2})",
                                   {std::to_string(earned * 100 / total), std::to_string(earned),
                                    std::to_string(total)}),
                   &dialog};
    progress->setGeometry(ProgressLine);
    // A label puts right-to-left text at its right otherwise.
    progress->setAlignment(Qt::AlignLeft | Qt::AlignAbsolute | Qt::AlignTop);
    for (size_t i = 0; i < Filters.size(); ++i) {
        viewer.filters[i] = new QCheckBox{Tr(Filters[i]), &dialog};
        viewer.filters[i]->setGeometry(FilterBoxes[i]);
        viewer.filters[i]->setChecked(FilterDefaults[i]);
    }

    viewer.list = new QTableWidget{0, static_cast<int>(Headers.size()), &dialog};
    viewer.list->setGeometry(ListArea);
    viewer.list->setSelectionBehavior(QAbstractItemView::SelectRows);
    viewer.list->setSelectionMode(QAbstractItemView::SingleSelection);
    viewer.list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    viewer.list->setTabKeyNavigation(false);
    viewer.list->setShowGrid(false);
    viewer.list->verticalHeader()->hide();
    viewer.list->verticalHeader()->setDefaultSectionSize(RowHeight);
    viewer.list->horizontalHeader()->setSectionsClickable(false);
    viewer.list->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (size_t i = 0; i < Headers.size(); ++i) {
        const int column = static_cast<int>(i);
        viewer.list->setHorizontalHeaderItem(column, new QTableWidgetItem{Tr(Headers[i])});
        viewer.list->setColumnWidth(column, ColumnWidths[i]);
    }
    viewer.detail = new QLabel{&dialog};
    viewer.detail->setGeometry(DetailLine);
    viewer.detail->setAlignment(Qt::AlignLeft | Qt::AlignAbsolute | Qt::AlignTop);
    viewer.detail->setTextFormat(Qt::PlainText);
    viewer.detail->setWordWrap(true);
    auto* const ok = new QPushButton{Tr("OK"), &dialog};
    ok->setGeometry(OkButton);
    ok->setDefault(true);
    FillList(viewer);

    for (QCheckBox* const filter : viewer.filters) {
        QObject::connect(filter, &QCheckBox::toggled, &dialog, [&viewer] { FillList(viewer); });
    }
    QObject::connect(viewer.list, &QTableWidget::itemSelectionChanged, &dialog,
                     [&viewer] { ShowDetail(viewer); });
    QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);

    viewer.list->setFocus();
    dialog.exec();
}

} // namespace GrrPort::Launcher
