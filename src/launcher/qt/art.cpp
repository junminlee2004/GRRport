// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <QLinearGradient>
#include <QPainter>
#include <QRadialGradient>
#include <cmrc/cmrc.hpp>

#include "common/logging/log.h"
#include "common/types.h"
#include "core/file_sys/ifile.h"
#include "launcher/qt/art.h"

CMRC_DECLARE(res);

namespace GrrPort::Launcher {

namespace {

constexpr std::string_view PictureFile = "sce_sys/pic1.png";

QImage Decode(std::span<const u8> file, std::string_view name) {
    const QImage image = QImage::fromData(file.data(), static_cast<int>(file.size()));
    if (image.isNull()) {
        LOG_ERROR(Frontend, "GRRport: the launcher cannot decode {}", name);
        return {};
    }
    return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QImage DecodeSplash(const std::filesystem::path& game) {
    const std::unique_ptr<Core::FileSys::IBackend> files = Core::FileSys::OpenGameBackend(game);
    const std::optional<std::vector<u8>> file =
        files != nullptr ? files->ReadFile(PictureFile) : std::nullopt;
    if (!file) {
        LOG_ERROR(Frontend, "GRRport: the launcher finds no {} in the game", PictureFile);
        return {};
    }
    return Decode(*file, PictureFile);
}

QImage DecodeOwn(const std::string& name) {
    const cmrc::file file = cmrc::res::get_filesystem().open(name);
    return Decode({reinterpret_cast<const u8*>(file.begin()), file.size()}, name);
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

Art::Art(const std::filesystem::path& game)
    : splash{DecodeSplash(game)}, logo{DecodeOwn("src/resources/launcher/logo.png")},
      icon{QPixmap::fromImage(DecodeOwn("src/resources/grrport.png"))} {}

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

float Art::LogoAspect() const {
    return logo.isNull() ? 1.0f
                         : static_cast<float>(logo.width()) / static_cast<float>(logo.height());
}

void Art::DrawLogo(QPainter& painter, const QRectF& dest) const {
    if (!logo.isNull()) {
        DrawPart(painter, logo, dest, QRectF{logo.rect()});
    }
}

const QIcon& Art::Icon() const {
    return icon;
}

void Art::FadeCorner(QPainter& painter, const QRectF& rect, int opacity) {
    QRadialGradient gradient{QPointF{0.0, 0.0}, 1.0};
    gradient.setColorAt(0.0, QColor{0, 0, 0, opacity});
    gradient.setColorAt(1.0, QColor{0, 0, 0, 0});
    painter.save();
    painter.translate(rect.topRight());
    painter.scale(rect.width(), rect.height());
    painter.fillRect(QRectF{-1.0, 0.0, 1.0, 1.0}, gradient);
    painter.restore();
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
