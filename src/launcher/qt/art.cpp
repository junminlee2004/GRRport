// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <memory>
#include <optional>
#include <string_view>
#include <vector>
#include <QLinearGradient>
#include <QPainter>
#include <cmrc/cmrc.hpp>

#include "common/logging/log.h"
#include "common/types.h"
#include "core/file_sys/ifile.h"
#include "launcher/qt/art.h"

CMRC_DECLARE(res);

namespace GrrPort::Launcher {

namespace {

constexpr std::string_view PictureFile = "sce_sys/pic1.png";

// Decodes the game's picture.
QImage Decode(const std::filesystem::path& game) {
    const std::unique_ptr<Core::FileSys::IBackend> files = Core::FileSys::OpenGameBackend(game);
    const std::optional<std::vector<u8>> file =
        files != nullptr ? files->ReadFile(PictureFile) : std::nullopt;
    if (!file) {
        LOG_ERROR(Frontend, "GRRport: the launcher finds no {} in the game", PictureFile);
        return {};
    }
    const QImage image = QImage::fromData(file->data(), static_cast<int>(file->size()));
    if (image.isNull()) {
        LOG_ERROR(Frontend, "GRRport: the launcher cannot decode {}", PictureFile);
        return {};
    }
    return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// Draws part of image over dest. The part is scaled to dest's device pixels first, which keeps
// a picture that shrinks a lot smooth. What reaches past the image would copy as clear pixels.
void DrawPart(QPainter& painter, const QImage& image, const QRectF& dest, const QRectF& part) {
    const qreal ratio = painter.device()->devicePixelRatioF();
    const QSize size{qMax(1, qRound(dest.width() * ratio)), qMax(1, qRound(dest.height() * ratio))};
    const QImage scaled = image.copy(part.toRect() & image.rect())
                              .scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    painter.drawImage(dest, scaled);
}

} // namespace

Art::Art(const std::filesystem::path& game) : splash{Decode(game)} {
    const cmrc::file file = cmrc::res::get_filesystem().open("src/resources/grrport.png");
    icon = QIcon{QPixmap::fromImage(QImage::fromData(reinterpret_cast<const uchar*>(file.begin()),
                                                     static_cast<int>(file.size())))};
}

float Art::SplashWidth() const {
    return splash.isNull() ? 1.0f : static_cast<float>(splash.width());
}

float Art::SplashHeight() const {
    return splash.isNull() ? 1.0f : static_cast<float>(splash.height());
}

void Art::DrawSplash(QPainter& painter, const QRectF& dest, const QRectF& part) const {
    if (!splash.isNull()) {
        DrawPart(painter, splash, dest, part);
    }
}

const QIcon& Art::Icon() const {
    return icon;
}

void Art::Fade(QPainter& painter, const QRectF& rect, int opacity) {
    QLinearGradient gradient{QPointF{rect.left() - 1.0, 0.0}, QPointF{rect.right() + 1.0, 0.0}};
    gradient.setColorAt(0.0, QColor{0, 0, 0, 0});
    gradient.setColorAt(1.0, QColor{0, 0, 0, opacity});
    painter.fillRect(rect, gradient);
}

QPixmap Art::Render(int width, int height, qreal ratio,
                    const std::function<void(QPainter&)>& draw) {
    QPixmap picture{qRound(width * ratio), qRound(height * ratio)};
    picture.setDevicePixelRatio(ratio);
    picture.fill(Qt::black);
    QPainter painter{&picture};
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    draw(painter);
    return picture;
}

} // namespace GrrPort::Launcher
