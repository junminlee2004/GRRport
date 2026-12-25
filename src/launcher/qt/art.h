// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <functional>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QRectF>

class QPainter;

namespace GrrPort::Launcher {

// The launcher's picture: the game's own background, sce_sys/pic1.png in the dump.
class Art {
public:
    /// Decodes the picture of the game at game. A picture that does not decode draws nothing.
    explicit Art(const std::filesystem::path& game);

    /// The splash's size in pixels.
    float SplashWidth() const;
    float SplashHeight() const;

    /// Draws part, in splash pixels, over dest.
    void DrawSplash(QPainter& painter, const QRectF& dest, const QRectF& part) const;

    /// GRRport's icon for the launcher's windows.
    const QIcon& Icon() const;

    /// Darkens rect from clear at its left edge to opacity at its right edge.
    static void Fade(QPainter& painter, const QRectF& rect, int opacity);

    /// Runs draw on a black picture of width x height pixels at 96 DPI, which holds ratio device
    /// pixels for each of them.
    static QPixmap Render(int width, int height, qreal ratio,
                          const std::function<void(QPainter&)>& draw);

private:
    QImage splash;
    QIcon icon;
};

} // namespace GrrPort::Launcher
