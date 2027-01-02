// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <filesystem>
#include <Cocoa/Cocoa.h>
#include <QuartzCore/CAMetalLayer.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>
#include <objc/runtime.h>

#include "sdl_window.h"

namespace Frontend {

void SetWindowIcon(SDL_Window* window, const std::vector<u8>& png) {
    @autoreleasepool {
        NSData* pngData = [NSData dataWithBytes:png.data() length:png.size()];
        NSImage* baseIcon = [[[NSImage alloc] initWithData:pngData] autorelease];

        // Transform the icon to match native look-and-feel.
        constexpr double ScaleFactor = 13.0 / 16.0;
        constexpr double CornerRadiusFactor = 22.0 / 100.0;

        const double baseIconWidth = baseIcon.size.width;
        const double baseIconHeight = baseIcon.size.height;
        const double iconWidth = baseIconWidth * ScaleFactor;
        const double iconHeight = baseIconHeight * ScaleFactor;
        const double iconX = (baseIconWidth - iconWidth) / 2.0;
        const double iconY = (baseIconHeight - iconHeight) / 2.0;
        const double cornerRadiusX = iconWidth * CornerRadiusFactor;
        const double cornerRadiusY = iconHeight * CornerRadiusFactor;

        NSRect bounds = NSMakeRect(iconX, iconY, iconWidth, iconHeight);
        NSBezierPath* maskPath = [NSBezierPath bezierPathWithRoundedRect:bounds
                                                                 xRadius:cornerRadiusX
                                                                 yRadius:cornerRadiusY];

        NSImage* nativeIcon = [[[NSImage alloc] initWithSize:baseIcon.size] autorelease];
        [nativeIcon lockFocus];
        [maskPath addClip];
        [baseIcon drawInRect:bounds
                    fromRect:NSZeroRect
                   operation:NSCompositingOperationSourceOver
                    fraction:1.0f];
        [nativeIcon unlockFocus];

        [NSApp setApplicationIconImage:nativeIcon];
    }
}

// SDL's application class turns a quit, from Command-Q or the Dock, into SDL's quit event. The
// launcher leaves an application of Qt's class, which ends the process under the game's threads.
void SendQuitEvents() {
    const auto send_quit = ^(id application, id sender) {
      SDL_Event quit{.type = SDL_EVENT_QUIT};
      SDL_PushEvent(&quit);
    };
    // Adds nothing to a class that has its own, as SDL's.
    class_addMethod([NSApp class], @selector(terminate:), imp_implementationWithBlock(send_quit),
                    "v@:@");
}

void AllowExtendedRange(SDL_Window* window) {
    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    NSWindow* cocoa_window = static_cast<NSWindow*>(
        SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr));
    const NSInteger tag =
        SDL_GetNumberProperty(props, SDL_PROP_WINDOW_COCOA_METAL_VIEW_TAG_NUMBER, 0);
    CAMetalLayer* layer =
        static_cast<CAMetalLayer*>([cocoa_window.contentView viewWithTag:tag].layer);
    layer.wantsExtendedDynamicRangeContent = YES;
}

} // namespace Frontend
