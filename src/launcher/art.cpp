// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <optional>
#include <string_view>
#include <vector>
#include <windows.h>
// windows.h first
#include <shlwapi.h>

#include "common/logging/log.h"
#include "core/file_sys/ifile.h"
#include "launcher/art.h"

namespace GrrPort::Launcher {

namespace {

constexpr std::string_view PictureFile = "sce_sys/pic1.png";

// Decodes the game's picture into memory of its own, since GDI+ reads a stream lazily.
std::unique_ptr<Gdiplus::Bitmap> Decode(const std::filesystem::path& game) {
    const std::unique_ptr<Core::FileSys::IBackend> files = Core::FileSys::OpenGameBackend(game);
    const std::optional<std::vector<u8>> file =
        files != nullptr ? files->ReadFile(PictureFile) : std::nullopt;
    if (!file) {
        LOG_ERROR(Frontend, "GRRport: the launcher finds no {} in the game", PictureFile);
        return nullptr;
    }
    IStream* const stream = SHCreateMemStream(file->data(), static_cast<UINT>(file->size()));
    if (stream == nullptr) {
        return nullptr;
    }
    std::unique_ptr<Gdiplus::Bitmap> decoded{Gdiplus::Bitmap::FromStream(stream)};
    std::unique_ptr<Gdiplus::Bitmap> copy;
    if (decoded != nullptr && decoded->GetLastStatus() == Gdiplus::Ok) {
        const INT width = static_cast<INT>(decoded->GetWidth());
        const INT height = static_cast<INT>(decoded->GetHeight());
        copy = std::make_unique<Gdiplus::Bitmap>(width, height, PixelFormat32bppPARGB);
        Gdiplus::Graphics graphics{copy.get()};
        graphics.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        graphics.DrawImage(decoded.get(), 0, 0, width, height);
    }
    decoded.reset();
    stream->Release();
    if (copy == nullptr || copy->GetLastStatus() != Gdiplus::Ok) {
        LOG_ERROR(Frontend, "GRRport: the launcher cannot decode {}", PictureFile);
        return nullptr;
    }
    return copy;
}

} // namespace

Art::Art(const std::filesystem::path& game) {
    const Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) {
        LOG_ERROR(Frontend, "GRRport: GDI+ does not start");
        token = 0;
        return;
    }
    splash = Decode(game);
}

Art::~Art() {
    splash.reset();
    if (token != 0) {
        Gdiplus::GdiplusShutdown(token);
    }
}

float Art::SplashWidth() const {
    return splash ? static_cast<float>(splash->GetWidth()) : 1.0f;
}

float Art::SplashHeight() const {
    return splash ? static_cast<float>(splash->GetHeight()) : 1.0f;
}

void Art::DrawSplash(Gdiplus::Graphics& graphics, const Gdiplus::RectF& dest,
                     const Gdiplus::RectF& part) const {
    if (splash == nullptr) {
        return;
    }
    Gdiplus::ImageAttributes attributes;
    attributes.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    graphics.DrawImage(splash.get(), dest, part.X, part.Y, part.Width, part.Height,
                       Gdiplus::UnitPixel, &attributes);
}

void Art::Fade(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, BYTE opacity) {
    const Gdiplus::LinearGradientBrush brush{
        Gdiplus::PointF{rect.X - 1.0f, 0.0f}, Gdiplus::PointF{rect.GetRight() + 1.0f, 0.0f},
        Gdiplus::Color{0, 0, 0, 0}, Gdiplus::Color{opacity, 0, 0, 0}};
    graphics.FillRectangle(&brush, rect);
}

HBITMAP Art::Render(int width, int height, const std::function<void(Gdiplus::Graphics&)>& draw) {
    Gdiplus::Bitmap picture{width, height, PixelFormat32bppPARGB};
    {
        Gdiplus::Graphics graphics{&picture};
        graphics.Clear(Gdiplus::Color{255, 0, 0, 0});
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        draw(graphics);
    }
    HBITMAP bitmap = nullptr;
    if (picture.GetHBITMAP(Gdiplus::Color{255, 0, 0, 0}, &bitmap) != Gdiplus::Ok) {
        return nullptr;
    }
    return bitmap;
}

} // namespace GrrPort::Launcher
