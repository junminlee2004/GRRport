// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <fmt/format.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include "common/logging/log.h"
#include "core/file_sys/fs.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/font/font.h"
#include "core/libraries/font/font_gpos.h"
#include "core/libraries/font/font_internal.h"
#include "core/libraries/font/fontft.h"
#include "core/libraries/font/fontft_internal.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/libs.h"
#include "core/memory.h"
#include "core/port_settings.h"
#include "core/recompiled/recompiled.h"
#include "core/tls.h"
#include "font_error.h"

#ifdef formatParams
#undef formatParams
#endif

namespace {
using Libraries::Font::OrbisFontCreateStringDetail;
using Libraries::Font::OrbisFontGenerateGlyphParams;
using Libraries::Font::OrbisFontGlyph;
using Libraries::Font::OrbisFontGlyphMetrics;
using Libraries::Font::OrbisFontGlyphOpaque;
using Libraries::Font::OrbisFontGlyphOutline;
using Libraries::Font::OrbisFontGlyphOutlinePoint;
using Libraries::Font::OrbisFontHandle;
using Libraries::Font::OrbisFontMem;
using Libraries::Font::OrbisFontRenderCharacter;
using Libraries::Font::OrbisFontString;
using Libraries::Font::OrbisFontStyleFrame;
using Libraries::Font::OrbisFontTextCharacter;
using Libraries::Font::OrbisFontTextParseFunction;
using Libraries::Font::OrbisFontTextSource;
using Libraries::Font::OrbisFontWriting;
using Libraries::Font::OrbisFontWritingLetterStep;
using Libraries::Font::OrbisFontWritingMetrics;
using Libraries::Font::OrbisFontWritingStep;
using Libraries::Font::Internal::Param;

struct PromptRenderTraceState {
    bool active = false;
    const char* label = nullptr;
    size_t index = 0;
    u32 glyph_code = 0;
    float step_x = 0.0f;
    float step_y = 0.0f;
};

thread_local PromptRenderTraceState g_prompt_render_trace{};

static std::string formatParams(
    std::initializer_list<Libraries::Font::Internal::NamedParam> params) {
    return Libraries::Font::Internal::FormatNamedParams(params);
}

} // namespace

namespace Internal = Libraries::Font::Internal;

namespace Libraries::Font {

using Internal::AcquireCachedStyleLock;
using Internal::AcquireFontLock;
using Internal::AcquireLibraryLock;
using Internal::CachedStyleCacheFlags;
using Internal::CachedStyleGetScalar;
using Internal::CachedStyleSetCacheFlags;
using Internal::CachedStyleSetDirectionWord;
using Internal::CachedStyleSetScalar;
using Internal::ClampToU16;
using Internal::ClearRenderOutputs;
using Internal::GetLibState;
using Internal::GetNativeFont;
using Internal::kPointsPerInch;
using Internal::kStyleFrameMagic;
using Internal::LoadGuestFileBytes;
using Internal::LoadGuestPathBytes;
using Internal::LogCachedStyleOnce;
using Internal::LogFontOpenError;
using Internal::LogRenderResultSample;
using Internal::ReleaseCachedStyleLock;
using Internal::ReleaseFontLock;
using Internal::ReleaseLibraryLock;
using Internal::RemoveLibState;
using Internal::ResolveGuestPath;
using Internal::ResolveKnownSysFontAlias;

constexpr std::uintptr_t kFtRendererCreateFnAddr = 0x0100f6d0u;
constexpr std::uintptr_t kFtRendererDestroyFnAddr = 0x0100f790u;

s32 PS4_SYSV_ABI sceFontAttachDeviceCacheBuffer(OrbisFontLib library, void* buffer, u32 size) {
    LOG_INFO(Lib_Font, "called");
    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("library", library),
                  Param("buffer", buffer),
                  Param("size", size),
              }));

    if (!library) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    auto* lib = static_cast<Internal::FontLibOpaque*>(library);
    if (lib->magic != 0x0F01) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    u32 prev_lock_word = 0;
    if (!AcquireLibraryLock(lib, prev_lock_word)) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    const auto kBusy = reinterpret_cast<u32*>(
        static_cast<std::uintptr_t>(std::numeric_limits<std::uintptr_t>::max()));

    u32* current_cache = nullptr;
    for (;;) {
        current_cache = lib->device_cache_buf;
        if (current_cache != kBusy) {
            std::atomic_ref<u32*> ref(lib->device_cache_buf);
            u32* expected = current_cache;
            if (ref.compare_exchange_weak(expected, kBusy, std::memory_order_acq_rel)) {
                current_cache = expected;
                break;
            }
        }
        Libraries::Kernel::sceKernelUsleep(0x1e);
    }

    const auto alloc_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontAllocFn>(lib->alloc_vtbl[0]) : nullptr;
    const auto free_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontFreeFn>(lib->alloc_vtbl[1]) : nullptr;
    (void)alloc_fn;
    (void)free_fn;

    s32 rc = ORBIS_FONT_ERROR_INVALID_PARAMETER;
    u32* cache_to_store = current_cache;
    u32 owned = 0;

    if (current_cache != nullptr) {
        rc = ORBIS_FONT_ERROR_ALREADY_ATTACHED;
    } else if (size < 0x1020) {
        cache_to_store = nullptr;
        rc = ORBIS_FONT_ERROR_INVALID_PARAMETER;
    } else {
        u32* header = static_cast<u32*>(buffer);
        if (!header) {
            header = static_cast<u32*>(Core::Recompiled::Call(alloc_fn, lib->alloc_ctx, size));
            if (!header) {
                cache_to_store = nullptr;
                rc = ORBIS_FONT_ERROR_ALLOCATION_FAILED;
            } else {
                owned = 1;
            }
        }

        if (rc == ORBIS_FONT_ERROR_INVALID_PARAMETER) {
            header[0] = size;
            const u32 page_count = ((size - 0x1000) >> 12);
            header[1] = page_count;
            header[3] = page_count;
            header[2] = 0;
            *reinterpret_cast<std::uint64_t*>(header + 4) = 0x0FF800001000ULL;

            if (0x0FFF < (size - 0x1000)) {
                lib->flags |= owned;
                rc = ORBIS_OK;
                cache_to_store = header;
                if (owned) {
                    auto& state = GetLibState(library);
                    state.alloc_ctx = lib->alloc_ctx;
                    state.alloc_fn = alloc_fn;
                    state.free_fn = free_fn;
                    state.owned_device_cache = header;
                    state.owned_device_cache_size = size;
                }
            } else {
                if (!buffer) {
                    Core::Recompiled::Call(free_fn, lib->alloc_ctx, header);
                }
                cache_to_store = nullptr;
                rc = ORBIS_FONT_ERROR_INVALID_PARAMETER;
            }
        }
    }

    lib->device_cache_buf = cache_to_store;
    ReleaseLibraryLock(lib, prev_lock_word);
    if (rc != ORBIS_OK) {
        LOG_ERROR(Lib_Font, "FAILED");
    }
    return rc;
}

s32 PS4_SYSV_ABI sceFontBindRenderer(OrbisFontHandle fontHandle, OrbisFontRenderer renderer) {
    LOG_TRACE(Lib_Font, "called");
    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("fontHandle", fontHandle),
                  Param("renderer", renderer),
              }));

    auto* font = GetNativeFont(fontHandle);
    if (!font) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    u32 prev_font_lock = 0;
    if (!AcquireFontLock(font, prev_font_lock)) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    u32 prev_cached_lock = 0;
    if (!AcquireCachedStyleLock(font, prev_cached_lock)) {
        ReleaseFontLock(font, prev_font_lock);
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    s32 rc = ORBIS_FONT_ERROR_ALREADY_BOUND_RENDERER;
    if (font->renderer_binding.renderer == nullptr) {
        rc = ORBIS_FONT_ERROR_INVALID_RENDERER;
        if (renderer && *reinterpret_cast<const u16*>(renderer) == 0x0F07) {
            rc = ORBIS_OK;

            std::memcpy(&font->cached_style.effectWeightY, &font->style_tail.slant_ratio,
                        sizeof(u64));

            std::memcpy(&font->cached_style, &font->style_frame[0], sizeof(u32));

            const u32 dpi_y = font->style_frame[1];
            const u32 scale_unit = font->style_tail.scale_unit;
            const u32 reserved_0x0c = font->style_tail.reserved_0x0c;
            const float scale_w = font->style_tail.scale_w;
            const float scale_h = font->style_tail.scale_h;
            const float effect_weight_x = font->style_tail.effect_weight_x;
            const float effect_weight_y = font->style_tail.effect_weight_y;

            font->cached_style.hDpi = dpi_y;
            font->cached_style.vDpi = scale_unit;
            font->cached_style.scaleUnit = reserved_0x0c;
            font->cached_style.baseScale = scale_w;
            font->cached_style.scalePixelW = scale_h;
            font->cached_style.scalePixelH = effect_weight_x;
            font->cached_style.effectWeightX = effect_weight_y;

            font->renderer_binding.renderer = renderer;
        }
    }

    ReleaseCachedStyleLock(font, prev_cached_lock);
    ReleaseFontLock(font, prev_font_lock);
    if (rc != ORBIS_OK) {
        if (rc == ORBIS_FONT_ERROR_ALREADY_BOUND_RENDERER) {
            LOG_ERROR(Lib_Font, "ALREADY_BOUND");
        } else if (rc == ORBIS_FONT_ERROR_INVALID_RENDERER) {
            LOG_ERROR(Lib_Font, "INVALID_RENDERER");
        } else {
            LOG_ERROR(Lib_Font, "FAILED");
        }
    }
    return rc;
}

s32 PS4_SYSV_ABI sceFontCloseFont() {
    LOG_ERROR(Lib_Font, "(STUBBED) called");
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontCreateLibraryWithEdition(const OrbisFontMem* memory,
                                                 OrbisFontLibCreateParams create_params,
                                                 u64 edition, OrbisFontLib* pLibrary) {
    LOG_INFO(Lib_Font, "called");
    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("memory", memory),
                  Param("create_params", create_params),
                  Param("edition", edition),
                  Param("pLibrary", pLibrary),
              }));

    if (pLibrary) {
        *pLibrary = nullptr;
    }
    if (!memory) {
        LOG_ERROR(Lib_Font, "NULL_POINTER");
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }
    if (memory->mem_kind != 0x0F00 || !memory->iface || !memory->iface->alloc ||
        !memory->iface->dealloc) {
        LOG_ERROR(Lib_Font, "INVALID_MEMORY");
        return ORBIS_FONT_ERROR_INVALID_MEMORY;
    }
    if (!create_params || !pLibrary) {
        LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }

    const auto malloc_fn = reinterpret_cast<Internal::FontAllocFn>(memory->iface->alloc);
    const auto free_fn = reinterpret_cast<Internal::FontFreeFn>(memory->iface->dealloc);
    if (!malloc_fn || !free_fn) {
        LOG_ERROR(Lib_Font, "INVALID_MEMORY");
        return ORBIS_FONT_ERROR_INVALID_MEMORY;
    }

    void* lib_mem = Core::Recompiled::Call(malloc_fn, memory->mspace_handle, 0x100);
    if (!lib_mem) {
        LOG_ERROR(Lib_Font, "ALLOCATION_FAILED");
        return ORBIS_FONT_ERROR_ALLOCATION_FAILED;
    }

    void* mspace = Core::Recompiled::Call(malloc_fn, memory->mspace_handle, 0x4000);
    if (!mspace) {
        Core::Recompiled::Call(free_fn, memory->mspace_handle, lib_mem);
        LOG_ERROR(Lib_Font, "ALLOCATION_FAILED");
        return ORBIS_FONT_ERROR_ALLOCATION_FAILED;
    }

    auto* lib_bytes = static_cast<u8*>(lib_mem);
    auto clear_20 = [&](std::size_t offset) { std::memset(lib_bytes + offset, 0, 0x20); };
    clear_20(0x00);
    clear_20(sizeof(Internal::FontLibOpaque) + offsetof(Internal::FontLibOpaque, alloc_vtbl));
    clear_20(sizeof(Internal::FontLibOpaque) + offsetof(Internal::FontLibOpaque, flags));
    clear_20(offsetof(Internal::FontLibOpaque, sysfonts_ctx));
    clear_20(offsetof(Internal::FontLibOpaque, sys_driver));
    clear_20(offsetof(Internal::FontLibOpaque, reserved2) + 0x30);
    clear_20(offsetof(Internal::FontLibOpaque, reserved2) + 0x10);
    clear_20(offsetof(Internal::FontLibOpaque, alloc_ctx));
    clear_20(offsetof(Internal::FontLibOpaque, reserved3) + 0x0C);
    clear_20(offsetof(Internal::FontLibOpaque, fontset_registry));

    auto* lib = static_cast<Internal::FontLibOpaque*>(lib_mem);

    auto* reserved1 = reinterpret_cast<Internal::FontLibReserved1Main*>(lib->reserved1);
    if (reserved1) {
        reserved1->mem_kind = 0x0F00;
        reserved1->region_size = memory->region_size;
        reserved1->region_base = memory->region_base;
    }

    lib->alloc_ctx = memory->mspace_handle;
    lib->alloc_vtbl = reinterpret_cast<void**>(const_cast<OrbisFontMemInterface*>(memory->iface));

    auto* reserved2 = reinterpret_cast<Internal::FontLibReserved2Iface*>(lib->reserved2);
    if (reserved2) {
        reserved2->alloc_fn = reinterpret_cast<std::uintptr_t>(memory->iface->alloc);
        reserved2->dealloc_fn = reinterpret_cast<std::uintptr_t>(memory->iface->dealloc);
        reserved2->realloc_fn = reinterpret_cast<std::uintptr_t>(memory->iface->realloc_fn);
        reserved2->calloc_fn = reinterpret_cast<std::uintptr_t>(memory->iface->calloc_fn);
    }

    lib->sys_driver = const_cast<void*>(create_params);

    auto* tail = reinterpret_cast<Internal::FontLibTail*>(lib + 1);
    if (tail) {
        tail->workspace_size = 0x4000;
        tail->workspace = mspace;
        tail->list_head_ptr = &tail->list_head;
        tail->list_head = nullptr;
    }

    const auto* sys_driver = reinterpret_cast<const Internal::SysDriver*>(create_params);
    const auto init_fn = sys_driver ? sys_driver->init : nullptr;
    if (!init_fn) {
        LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }

    const s32 init_rc = init_fn(memory, lib);
    if (init_rc != ORBIS_OK) {
        Core::Recompiled::Call(free_fn, memory->mspace_handle, mspace);
        Core::Recompiled::Call(free_fn, memory->mspace_handle, lib_mem);
        LOG_ERROR(Lib_Font, "INIT_FAILED");
        return init_rc;
    }

    s32 sdk_version = 0;
    u32 sdk_version_u32 = 0;
    if (Libraries::Kernel::sceKernelGetCompiledSdkVersion(&sdk_version) == ORBIS_OK) {
        sdk_version_u32 = static_cast<u32>(sdk_version);
    }
    const u32 edition_hi = static_cast<u32>(edition >> 32);
    u32 v = edition_hi;
    if (sdk_version_u32 != 0) {
        v = sdk_version_u32;
        if (edition_hi <= sdk_version_u32) {
            v = edition_hi;
        }
    }
    if (0x92ffffu < v) {
        auto* pad_00A_01E = lib->reserved1;
        auto* feature_word = reinterpret_cast<u32*>(pad_00A_01E);
        if (v < 0x1500000u) {
            u32 tmp = (*feature_word) | 1u;
            *feature_word = tmp;
            tmp |= 2u;
            *feature_word = tmp;
            *feature_word = tmp | 4u;
        } else if (v < 0x2000000u) {
            u32 tmp = *feature_word;
            tmp |= 2u;
            *feature_word = tmp;
            *feature_word = tmp | 4u;
        } else if (v <= 0x2000070u) {
            u32 tmp = *feature_word;
            *feature_word = tmp | 4u;
        }
    }

    lib->magic = 0x0F01;

    *pLibrary = lib;
    auto& state = GetLibState(lib);
    state = Internal::LibraryState{};
    state.backing_memory = memory;
    state.create_params = create_params;
    state.edition = edition;
    state.alloc_ctx = lib->alloc_ctx;
    state.alloc_fn = reinterpret_cast<Internal::FontAllocFn>(lib->alloc_vtbl[0]);
    state.free_fn = reinterpret_cast<Internal::FontFreeFn>(lib->alloc_vtbl[1]);
    state.owned_mspace = mspace;
    state.owned_mspace_size = 0x4000;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontDestroyLibrary(OrbisFontLib* pLibrary) {
    if (!pLibrary) {
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }
    auto lib = *pLibrary;
    if (!lib) {
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    LOG_INFO(Lib_Font, "library destroy requested");
    LOG_DEBUG(Lib_Font,
              "library destroy params:\n"
              " library_handle_ptr={}\n"
              " library_handle={}\n",
              static_cast<const void*>(pLibrary), static_cast<const void*>(lib));
    auto* native = static_cast<Internal::FontLibOpaque*>(lib);
    if (native->magic != 0x0F01) {
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    RemoveLibState(lib);

    const auto free_fn = native->alloc_vtbl
                             ? reinterpret_cast<Internal::FontFreeFn>(native->alloc_vtbl[1])
                             : nullptr;
    if (free_fn) {
        Core::Recompiled::Call(free_fn, native->alloc_ctx, native);
    } else {
        std::free(native);
    }
    *pLibrary = nullptr;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontCreateRendererWithEdition(const OrbisFontMem* memory,
                                                  OrbisFontRendererCreateParams create_params,
                                                  u64 edition, OrbisFontRenderer* pRenderer) {
    LOG_INFO(Lib_Font, "called");

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("memory", memory),
                  Param("create_params", create_params),
                  Param("edition", edition),
                  Param("pRenderer", pRenderer),
              }));

    s32 rc = ORBIS_FONT_ERROR_INVALID_PARAMETER;
    if (!memory) {
        if (!pRenderer) {
            LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
            return rc;
        }
        *pRenderer = nullptr;
        LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
        return rc;
    }

    rc = ORBIS_FONT_ERROR_INVALID_MEMORY;
    if (memory->mem_kind == 0x0F00 && memory->iface && memory->iface->alloc &&
        memory->iface->dealloc) {
        if (!create_params) {
            rc = ORBIS_FONT_ERROR_INVALID_PARAMETER;
        } else {
            rc = ORBIS_FONT_ERROR_INVALID_PARAMETER;
            if (pRenderer) {
                const auto alloc_fn = reinterpret_cast<Internal::FontAllocFn>(memory->iface->alloc);
                const auto free_fn = reinterpret_cast<Internal::FontFreeFn>(memory->iface->dealloc);

                const auto* selection =
                    static_cast<const Libraries::FontFt::OrbisFontRendererSelection*>(
                        create_params);
                const u32 render_size = selection ? selection->size : 0u;
                void* renderer_mem =
                    Core::Recompiled::Call(alloc_fn, memory->mspace_handle, render_size);
                void* workspace = Core::Recompiled::Call(alloc_fn, memory->mspace_handle, 0x4000);

                rc = ORBIS_FONT_ERROR_ALLOCATION_FAILED;
                if (renderer_mem && workspace) {
                    auto* renderer = static_cast<Internal::RendererOpaque*>(renderer_mem);

                    std::memset(renderer, 0, offsetof(Internal::RendererOpaque, mem_kind));
                    renderer->magic = 0x0F07;
                    renderer->mem_kind = 0x0F00;
                    renderer->region_size = memory->region_size;
                    renderer->region_base = memory->region_base;
                    renderer->alloc_ctx = memory->mspace_handle;

                    renderer->mem_iface = memory->iface;
                    renderer->alloc_fn = reinterpret_cast<std::uintptr_t>(memory->iface->alloc);
                    renderer->free_fn = reinterpret_cast<std::uintptr_t>(memory->iface->dealloc);
                    renderer->realloc_fn =
                        reinterpret_cast<std::uintptr_t>(memory->iface->realloc_fn);
                    renderer->calloc_fn =
                        reinterpret_cast<std::uintptr_t>(memory->iface->calloc_fn);

                    renderer->selection =
                        const_cast<void*>(static_cast<const void*>(create_params));
                    renderer->outline_magic_0x90 = 0x400000000000ull;
                    renderer->workspace = workspace;
                    renderer->workspace_size = 0x4000;
                    renderer->reserved_a8 = 0;
                    renderer->outline_policy_flag = 0;

                    const uintptr_t create_fn_ptr =
                        selection ? selection->create_fn : static_cast<std::uintptr_t>(0);
                    auto create_fn =
                        reinterpret_cast<s32(PS4_SYSV_ABI*)(void* renderer)>(create_fn_ptr);
                    if (create_fn_ptr == kFtRendererCreateFnAddr) {
                        create_fn = &Libraries::FontFt::Internal::FtRendererCreate;
                    }
                    if (!create_fn) {
                        rc = ORBIS_FONT_ERROR_FATAL;
                    } else {
                        rc = create_fn(renderer_mem);
                        if (rc == ORBIS_OK) {
                            s32 sdk_version = 0;
                            u32 sdk_version_u32 = 0;
                            if (Libraries::Kernel::sceKernelGetCompiledSdkVersion(&sdk_version) ==
                                ORBIS_OK) {
                                sdk_version_u32 = static_cast<u32>(sdk_version);
                            }
                            const u32 edition_hi = static_cast<u32>(edition >> 32);
                            u32 v = edition_hi;
                            if (sdk_version_u32 != 0) {
                                v = sdk_version_u32;
                                if (edition_hi <= sdk_version_u32) {
                                    v = edition_hi;
                                }
                            }
                            if ((v - 0x930000u) < 0x1bd0000u) {
                                renderer->feature_byte_0x0c |= 1u;
                                renderer->outline_policy_flag = 1;
                            }

                            *pRenderer = renderer_mem;
                            return ORBIS_OK;
                        }
                    }
                }

                if (workspace) {
                    Core::Recompiled::Call(free_fn, memory->mspace_handle, workspace);
                }
                if (renderer_mem) {
                    Core::Recompiled::Call(free_fn, memory->mspace_handle, renderer_mem);
                }
            }
        }
    }

    if (!pRenderer) {
        LOG_ERROR(Lib_Font, "FAILED");
        return rc;
    }
    *pRenderer = nullptr;
    if (rc == ORBIS_FONT_ERROR_INVALID_PARAMETER) {
        LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
    } else if (rc == ORBIS_FONT_ERROR_INVALID_MEMORY) {
        LOG_ERROR(Lib_Font, "INVALID_MEMORY");
    } else if (rc == ORBIS_FONT_ERROR_ALLOCATION_FAILED) {
        LOG_ERROR(Lib_Font, "ALLOCATION_FAILED");
    } else if (rc == ORBIS_FONT_ERROR_FATAL) {
        LOG_ERROR(Lib_Font, "FATAL");
    } else {
        LOG_ERROR(Lib_Font, "FAILED");
    }
    return rc;
}

s32 PS4_SYSV_ABI sceFontDestroyRenderer(OrbisFontRenderer* pRenderer) {
    if (!pRenderer) {
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }

    auto* renderer = static_cast<Internal::RendererOpaque*>(*pRenderer);
    s32 rc = ORBIS_FONT_ERROR_INVALID_RENDERER;
    if (renderer && renderer->magic == 0x0F07) {
        const auto kBusy = static_cast<std::uintptr_t>(std::numeric_limits<std::uintptr_t>::max());

        std::uintptr_t selection_value = 0;
        for (;;) {
            selection_value = reinterpret_cast<std::uintptr_t>(renderer->selection);
            if (selection_value != kBusy) {
                std::atomic_ref<std::uintptr_t> ref(
                    *reinterpret_cast<std::uintptr_t*>(&renderer->selection));
                std::uintptr_t expected = selection_value;
                if (ref.compare_exchange_weak(expected, kBusy, std::memory_order_acq_rel)) {
                    selection_value = expected;
                    break;
                }
            }
            Libraries::Kernel::sceKernelUsleep(0x1e);
        }

        if (selection_value == 0) {
            rc = ORBIS_FONT_ERROR_FATAL;
        } else {
            const auto* selection =
                reinterpret_cast<const Libraries::FontFt::OrbisFontRendererSelection*>(
                    selection_value);
            const auto destroy_fn_ptr =
                selection ? selection->destroy_fn : static_cast<std::uintptr_t>(0);
            auto destroy_fn = reinterpret_cast<s32(PS4_SYSV_ABI*)(void* renderer)>(destroy_fn_ptr);
            if (destroy_fn_ptr == kFtRendererDestroyFnAddr) {
                destroy_fn = &Libraries::FontFt::Internal::FtRendererDestroy;
            }
            rc = destroy_fn ? destroy_fn(renderer) : ORBIS_FONT_ERROR_FATAL;
        }

        renderer->selection = nullptr;

        const auto free_fn = reinterpret_cast<Internal::FontFreeFn>(renderer->free_fn);
        void* alloc_ctx = renderer->alloc_ctx;
        void* workspace = renderer->workspace;
        if (workspace) {
            Core::Recompiled::Call(free_fn, alloc_ctx, workspace);
        }
        Core::Recompiled::Call(free_fn, alloc_ctx, renderer);

        *pRenderer = nullptr;
        return rc;
    }

    return rc;
}

s32 PS4_SYSV_ABI sceFontGetCharGlyphMetrics(OrbisFontHandle fontHandle, u32 code,
                                            OrbisFontGlyphMetrics* metrics) {
    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("fontHandle", fontHandle),
                  Param("code", code),
                  Param("metrics", metrics),
              }));

    const s32 rc = Internal::GetCharGlyphMetrics(fontHandle, code, metrics, false);
    if (rc != ORBIS_OK) {
        if (rc == ORBIS_FONT_ERROR_INVALID_FONT_HANDLE) {
            LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        } else if (rc == ORBIS_FONT_ERROR_INVALID_PARAMETER) {
            LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
        }
    }
    return rc;
}

// The GPOS table of a face and its kern feature. The face owns it through its generic slot.
struct FaceGpos {
    std::vector<u8> table;
    u32 kern_feature = 0;
};

static const FaceGpos& GetFaceGpos(FT_Face face) {
    if (!face->generic.data) {
        auto* gpos = new FaceGpos;
        const FT_ULong tag = FT_MAKE_TAG('G', 'P', 'O', 'S');
        FT_ULong size = 0;
        if (FT_Load_Sfnt_Table(face, tag, 0, nullptr, &size) == 0 && size != 0) {
            gpos->table.resize(size);
            if (FT_Load_Sfnt_Table(face, tag, 0, gpos->table.data(), &size) == 0) {
                gpos->kern_feature = Internal::FindGposKernFeature(gpos->table);
            }
        }
        face->generic.data = gpos;
        face->generic.finalizer = [](void* object) {
            delete static_cast<FaceGpos*>(static_cast<FT_Face>(object)->generic.data);
        };
    }
    return *static_cast<const FaceGpos*>(face->generic.data);
}

// If render_scale is true, the kerning is for the scale set with sceFontSetupRenderScalePixel.
static s32 GetKerning(OrbisFontHandle fontHandle, u32 preCode, u32 code, OrbisFontKerning* kerning,
                      bool render_scale) {
    if (!kerning) {
        LOG_DEBUG(Lib_Font, "invalid parameters");
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }
    auto& st = Internal::GetState(fontHandle);
    if (!st.ext_face_ready || !st.ext_ft_face) {
        bool system_attached = false;
        const std::string sys_log =
            Internal::ReportSystemFaceRequest(st, fontHandle, system_attached);
        if (!sys_log.empty()) {
            LOG_ERROR(Lib_Font, "{}", sys_log);
        }
    }

    FT_Face resolved_face = st.ext_ft_face;
    float resolved_scale_factor = st.system_font_scale_factor;
    FT_UInt g1 =
        resolved_face ? FT_Get_Char_Index(resolved_face, static_cast<FT_ULong>(preCode)) : 0;
    FT_UInt g2 = resolved_face ? FT_Get_Char_Index(resolved_face, static_cast<FT_ULong>(code)) : 0;
    if (g1 == 0 || g2 == 0) {
        for (const auto& fb : st.system_fallback_faces) {
            if (!fb.ready || !fb.ft_face) {
                continue;
            }
            const FT_UInt fb_g1 = FT_Get_Char_Index(fb.ft_face, static_cast<FT_ULong>(preCode));
            const FT_UInt fb_g2 = FT_Get_Char_Index(fb.ft_face, static_cast<FT_ULong>(code));
            if (fb_g1 == 0 || fb_g2 == 0) {
                continue;
            }
            resolved_face = fb.ft_face;
            resolved_scale_factor = fb.scale_factor;
            g1 = fb_g1;
            g2 = fb_g2;
            break;
        }
    }

    if (resolved_face && g1 != 0 && g2 != 0) {
        const float scaled_w =
            (render_scale ? st.render_scale_w : st.scale_w) * resolved_scale_factor;
        const float scaled_h =
            (render_scale ? st.render_scale_h : st.scale_h) * resolved_scale_factor;
        const auto char_w = static_cast<FT_F26Dot6>(static_cast<s32>(scaled_w * 64.0f));
        const auto char_h = static_cast<FT_F26Dot6>(static_cast<s32>(scaled_h * 64.0f));
        (void)FT_Set_Char_Size(resolved_face, char_w, char_h, 72, 72);

        // The kerning comes from the kern table, or from the GPOS table if the face has no kern
        // table. It is scaled and not rounded to whole pixels.
        *kerning = {};
        if (FT_HAS_KERNING(resolved_face)) {
            FT_Vector delta{};
            if (FT_Get_Kerning(resolved_face, g1, g2, FT_KERNING_UNFITTED, &delta) == 0) {
                kerning->offsetX = static_cast<float>(delta.x) / 64.0f;
                kerning->offsetY = static_cast<float>(delta.y) / 64.0f;
            }
            return ORBIS_OK;
        }
        const FaceGpos& gpos = GetFaceGpos(resolved_face);
        Internal::GposPairAdjustment pair{};
        if (gpos.kern_feature != 0 &&
            Internal::GetGposPairAdjustment(gpos.table, gpos.kern_feature, g1, g2, pair)) {
            const FT_Size_Metrics& metrics = resolved_face->size->metrics;
            const auto scale = [](s16 units, FT_Fixed factor) {
                return static_cast<float>(FT_MulFix(units, factor)) / 64.0f;
            };
            kerning->offsetX = scale(pair.advance_x, metrics.x_scale);
            kerning->offsetY = scale(pair.advance_y, metrics.y_scale);
            kerning->positionX = scale(pair.placement_x, metrics.x_scale);
            kerning->positionY = scale(pair.placement_y, metrics.y_scale);
        }
        return ORBIS_OK;
    }
    kerning->offsetX = 0.0f;
    kerning->offsetY = 0.0f;
    kerning->positionX = 0.0f;
    kerning->positionY = 0.0f;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontGetKerning(OrbisFontHandle fontHandle, u32 preCode, u32 code,
                                   OrbisFontKerning* kerning) {
    return GetKerning(fontHandle, preCode, code, kerning, false);
}

s32 PS4_SYSV_ABI sceFontGetScalePixel(OrbisFontHandle fontHandle, float* out_w, float* out_h) {
    LOG_TRACE(Lib_Font, "called");

    if (!fontHandle) {
        if (out_w) {
            *out_w = 0.0f;
        }
        if (out_h) {
            *out_h = 0.0f;
        }
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("fontHandle", fontHandle),
                  Param("out_w", out_w),
                  Param("out_h", out_h),
              }));

    s32 rc = ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    auto* font = GetNativeFont(fontHandle);
    if (font && font->magic == 0x0F02) {
        u32 prev_font_lock = 0;
        if (AcquireFontLock(font, prev_font_lock)) {
            rc = Internal::StyleStateGetScalePixel(
                reinterpret_cast<const OrbisFontStyleFrame*>(font->style_frame), out_w, out_h);
            ReleaseFontLock(font, prev_font_lock);
            if (rc == ORBIS_OK) {
                return rc;
            }
        }
    }
    if (out_w) {
        *out_w = 0.0f;
    }
    if (out_h) {
        *out_h = 0.0f;
    }
    if (rc == ORBIS_FONT_ERROR_INVALID_PARAMETER) {
        LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
    } else if (rc == ORBIS_FONT_ERROR_INVALID_FONT_HANDLE) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
    } else {
        LOG_ERROR(Lib_Font, "FAILED");
    }
    return rc;
}

s32 PS4_SYSV_ABI sceFontMemoryInit(OrbisFontMem* mem_desc, void* region_addr, u32 region_size,
                                   const OrbisFontMemInterface* iface, void* mspace_obj,
                                   OrbisFontMemDestroyCb destroy_cb, void* destroy_ctx) {
    LOG_INFO(Lib_Font, "called");

    if (!mem_desc) {
        LOG_ERROR(Lib_Font, "NULL_POINTER");
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("mem_desc", mem_desc),
                  Param("region_addr", region_addr),
                  Param("region_size", region_size),
                  Param("iface", iface),
                  Param("mspace_obj", mspace_obj),
                  Param("destroy_cb", reinterpret_cast<const void*>(destroy_cb)),
                  Param("destroy_ctx", destroy_ctx),
              }));

    if (!iface) {
        mem_desc->mem_kind = 0;
        if (!region_addr || region_size == 0) {
            LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
            return ORBIS_FONT_ERROR_INVALID_PARAMETER;
        }
    }

    mem_desc->mem_kind = 0x0F00;
    mem_desc->attr_bits = 0;
    mem_desc->region_size = region_size;
    mem_desc->region_base = region_addr;
    mem_desc->mspace_handle = mspace_obj;
    mem_desc->iface = iface;
    mem_desc->on_destroy = destroy_cb;
    mem_desc->destroy_ctx = destroy_ctx;
    mem_desc->some_ctx1 = nullptr;
    mem_desc->some_ctx2 = mspace_obj;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontMemoryTerm(OrbisFontMem* mem_desc) {
    if (!mem_desc) {
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }
    if (mem_desc->mem_kind != 0x0F00) {
        return ORBIS_FONT_ERROR_INVALID_MEMORY;
    }

    if (static_cast<s8>(mem_desc->attr_bits & 0xFF) < 0) {
        if (mem_desc->iface && mem_desc->iface->mspace_destroy) {
            const auto destroy_fn =
                reinterpret_cast<void(PS4_SYSV_ABI*)(void* parent, void* mspace)>(
                    mem_desc->iface->mspace_destroy);
            if (destroy_fn) {
                Core::Recompiled::Call(destroy_fn, mem_desc->some_ctx2, mem_desc->mspace_handle);
            }
        }
        std::memset(mem_desc, 0, sizeof(*mem_desc));
        return ORBIS_OK;
    }

    if (mem_desc->on_destroy) {
        mem_desc->mem_kind = 0;
        const auto destroy_fn = reinterpret_cast<void(PS4_SYSV_ABI*)(
            OrbisFontMem * fontMemory, void* object, void* destroyArg)>(mem_desc->on_destroy);
        Core::Recompiled::Call(destroy_fn, mem_desc, mem_desc->mspace_handle,
                               mem_desc->destroy_ctx);
        return ORBIS_OK;
    }

    std::memset(mem_desc, 0, sizeof(*mem_desc));
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontOpenFontMemory(OrbisFontLib library, const void* fontAddress, u32 fontSize,
                                       const OrbisFontOpenParams* open_params,
                                       OrbisFontHandle* pFontHandle) {
    LOG_INFO(Lib_Font, "called");

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("library", library),
                  Param("fontAddress", fontAddress),
                  Param("fontSize", fontSize),
                  Param("open_params", open_params),
                  Param("pFontHandle", pFontHandle),
              }));

    s32 rc = ORBIS_FONT_ERROR_INVALID_LIBRARY;
    if (!library) {
        if (pFontHandle) {
            *pFontHandle = nullptr;
        }
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return rc;
    }

    auto* lib = static_cast<Internal::FontLibOpaque*>(library);
    if (lib->magic != 0x0F01) {
        if (pFontHandle) {
            *pFontHandle = nullptr;
        }
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return rc;
    }

    u32 prev_lib_lock = 0;
    if (!AcquireLibraryLock(lib, prev_lib_lock)) {
        if (pFontHandle) {
            *pFontHandle = nullptr;
        }
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    auto release_library_and_clear_out = [&] {
        ReleaseLibraryLock(lib, prev_lib_lock);
        if (pFontHandle) {
            *pFontHandle = nullptr;
        }
    };

    if (!lib->fontset_registry || !lib->sys_driver) {
        release_library_and_clear_out();
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    const auto alloc_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontAllocFn>(lib->alloc_vtbl[0]) : nullptr;
    const auto free_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontFreeFn>(lib->alloc_vtbl[1]) : nullptr;
    if (!alloc_fn || !free_fn) {
        release_library_and_clear_out();
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    auto* ext_ctx = static_cast<u8*>(lib->external_fonts_ctx);
    if (!ext_ctx) {
        release_library_and_clear_out();
        LOG_ERROR(Lib_Font, "NO_SUPPORT_FUNCTION");
        return ORBIS_FONT_ERROR_NO_SUPPORT_FUNCTION;
    }

    const u32 sub_font_index = open_params ? open_params->subfont_index : 0u;
    const s32 unique_id = open_params ? open_params->unique_id : -1;
    if (!fontAddress || fontSize == 0 || unique_id < -1 || !pFontHandle) {
        release_library_and_clear_out();
        LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }

    LOG_WARNING(Lib_Font, "font memory requested: addr={} size={} subfont_index={} unique_id={}",
                static_cast<const void*>(fontAddress), fontSize, sub_font_index, unique_id);

    OrbisFontHandle handle = *pFontHandle;
    if (handle) {
        if (auto* h = GetNativeFont(handle)) {
            h->flags = 0;
        }
        Internal::RemoveState(handle);
    } else {
        handle =
            static_cast<OrbisFontHandle>(Core::Recompiled::Call(alloc_fn, lib->alloc_ctx, 0x100));
        if (!handle) {
            release_library_and_clear_out();
            LOG_ERROR(Lib_Font, "ALLOCATION_FAILED");
            return ORBIS_FONT_ERROR_ALLOCATION_FAILED;
        }
        std::memset(handle, 0, 0x100);
        if (auto* h = GetNativeFont(handle)) {
            h->flags = 0x10;
        }
    }

    auto cleanup_handle_for_error = [&](s32 err) {
        auto* h = GetNativeFont(handle);
        if (!h) {
            ReleaseLibraryLock(lib, prev_lib_lock);
            *pFontHandle = nullptr;
            return err;
        }
        h->magic = 0;
        h->open_info.unique_id_packed = 0;
        h->open_info.ctx_entry_index = 0;
        h->open_info.sub_font_index = 0;
        h->open_info.fontset_flags = 0;
        h->open_info.fontset_record = nullptr;
        h->open_info.reserved_0x18 = 0;
        h->library = library;
        const u16 prev_flags = h->flags;
        h->flags = 0;
        if ((prev_flags & 0x10) != 0) {
            Core::Recompiled::Call(free_fn, lib->alloc_ctx, handle);
        }
        Internal::RemoveState(handle);
        ReleaseLibraryLock(lib, prev_lib_lock);
        *pFontHandle = nullptr;
        return err;
    };

    auto* ext_header = reinterpret_cast<Internal::FontCtxHeader*>(ext_ctx);

    auto* ctx_lock_word = &ext_header->lock_word;
    for (;;) {
        const u32 lw = *ctx_lock_word;
        if (static_cast<s32>(lw) >= 0) {
            std::atomic_ref<u32> ref(*ctx_lock_word);
            u32 expected = lw;
            if (ref.compare_exchange_weak(expected, lw | 0x80000000u, std::memory_order_acq_rel)) {
                break;
            }
        }
        Libraries::Kernel::sceKernelUsleep(0x1e);
    }

    const u32 font_max = ext_header->max_entries;
    auto* entries_base = static_cast<Internal::FontCtxEntry*>(ext_header->base);

    u32 entry_index = 0xffffffffu;
    if (font_max != 0 && entries_base) {
        const u32 unique_u32 = static_cast<u32>(unique_id);
        u32 first_free = 0xffffffffu;
        for (u32 i = 0; i < font_max; i++) {
            const auto* entry = &entries_base[i];
            const u32 active = entry->active;
            const u32 stored_id = entry->unique_id;
            const u64 stored_addr = entry->font_address;

            if (((active != 0) && (stored_id == unique_u32)) ||
                stored_addr == reinterpret_cast<u64>(fontAddress)) {
                entry_index = i;
                break;
            }
            if (first_free == 0xffffffffu && active == 0) {
                first_free = i;
            }
        }

        if (entry_index == 0xffffffffu) {
            entry_index = first_free;
            if (entry_index != 0xffffffffu) {
                auto* entry = &entries_base[entry_index];
                const u32 stored_id =
                    (unique_u32 != 0xffffffffu) ? unique_u32 : (entry_index ^ 0x80000000u);
                entry->reserved_0x00 = 0;
                entry->active = 1;
                entry->font_address = reinterpret_cast<u64>(fontAddress);
                entry->unique_id = stored_id;
                entry->lock_mode1 = 0;
                entry->lock_mode3 = 0;
                entry->lock_mode2 = 0;
                entry->obj_mode1 = nullptr;
                entry->obj_mode3 = nullptr;
                entry->obj_mode2 = nullptr;
                std::memset(entry->reserved_0x38, 0, sizeof(entry->reserved_0x38));
            }
        }
    }

    *ctx_lock_word = 0;

    if (entry_index == 0xffffffffu) {
        const s32 err = cleanup_handle_for_error(ORBIS_FONT_ERROR_FONT_OPEN_MAX);
        LogFontOpenError(err);
        return err;
    }

    const u32 uvar15 = (unique_id == -1) ? (entry_index + 0x40000000u)
                                         : (static_cast<u32>(unique_id) | 0x80000000u);

    auto* entry = &entries_base[entry_index];
    auto* entry_lock_word = &entry->lock_mode1;
    u32 entry_prev = 0;
    u32 entry_locked = 0;
    for (;;) {
        entry_prev = *entry_lock_word;
        if (static_cast<s32>(entry_prev) >= 0) {
            std::atomic_ref<u32> ref(*entry_lock_word);
            u32 expected = entry_prev;
            const u32 desired = entry_prev | 0x80000000u;
            if (ref.compare_exchange_weak(expected, desired, std::memory_order_acq_rel)) {
                entry_locked = desired;
                break;
            }
        }
        Libraries::Kernel::sceKernelUsleep(0x1e);
    }

    auto release_entry_lock = [&] {
        if ((entry_locked & 0x0FFFFFFFu) == 0) {
            entry->obj_mode1 = nullptr;
            if (entry->obj_mode3 == nullptr && entry->obj_mode2 == nullptr) {
                entry->unique_id = 0;
                entry->active = 0;
            }
        }
        *entry_lock_word = entry_locked & 0x7fffffffu;
    };

    void* font_obj = entry->obj_mode1;

    const auto* driver =
        lib->sys_driver ? reinterpret_cast<const Internal::SysDriver*>(lib->sys_driver) : nullptr;
    const auto open_fn = driver ? driver->open : nullptr;
    const auto metric_fn = driver ? driver->metric : nullptr;
    const auto scale_fn = driver ? driver->scale : nullptr;
    if (!open_fn || !metric_fn || !scale_fn) {
        release_entry_lock();
        const s32 err = cleanup_handle_for_error(ORBIS_FONT_ERROR_INVALID_LIBRARY);
        LogFontOpenError(err);
        return err;
    }

    rc = ORBIS_OK;
    bool need_open = (entry_prev & 0x40000000u) == 0;

    if (!need_open) {
        rc = ORBIS_FONT_ERROR_FONT_OPEN_MAX;
        if ((entry_prev & 0x0FFFFFFFu) != 0x0FFFFFFFu) {
            for (auto* node = static_cast<Internal::FontObj*>(font_obj); node != nullptr;
                 node = node->next) {
                if (node->sub_font_index == sub_font_index) {
                    node->refcount++;
                    font_obj = node;
                    rc = ORBIS_OK;
                    break;
                }
            }
            if (rc != ORBIS_OK) {
                need_open = true;
            }
        }
    }

    if (need_open) {
        auto* tail = lib + 1;
        auto* tail_reserved1 =
            tail ? reinterpret_cast<Internal::FontLibReserved1SysfontTail*>(tail->reserved1)
                 : nullptr;
        const u32 lib_flags = lib->flags;
        if ((lib_flags & 0x200000u) != 0) {
            tail_reserved1->sysfont_flags |= 1;
        }
        if ((lib_flags & 0x20000u) != 0) {
            tail_reserved1->sysfont_flags |= 2;
        }

        rc = open_fn(library, 1, fontAddress, fontSize, sub_font_index, uvar15, &font_obj);
        if (tail_reserved1) {
            tail_reserved1->sysfont_flags = 0;
        }

        if (rc == ORBIS_OK) {
            entry->obj_mode1 = font_obj;
            entry_locked = entry_prev | 0xC0000000u;
        }
    }

    if (rc == ORBIS_OK) {
        auto* h = GetNativeFont(handle);
        if (!h) {
            release_entry_lock();
            const s32 err = cleanup_handle_for_error(ORBIS_FONT_ERROR_FATAL);
            LogFontOpenError(err);
            return err;
        }
        h->magic = 0x0F02;
        h->flags = static_cast<u16>(h->flags | 1);
        entry_locked = entry_locked + 1;
        h->open_info.unique_id_packed = uvar15;
        h->open_info.ctx_entry_index = entry_index;
        h->open_info.fontset_flags = 0;
        h->open_info.fontset_record = nullptr;
        h->open_info.reserved_0x18 = 0;
        h->open_info.sub_font_index = sub_font_index;
        h->library = library;
        std::memset(&h->cached_style, 0, sizeof(h->cached_style));
        std::memset(h->reserved_0xcc, 0, sizeof(h->reserved_0xcc));
        std::memset(h->reserved_0x30, 0, sizeof(h->reserved_0x30));
        std::memset(h->reserved_0xe8, 0, sizeof(h->reserved_0xe8));
        h->prevFont = nullptr;
        h->nextFont = nullptr;

        u16 metric_buf[2] = {};
        (void)metric_fn(font_obj, 0x0e00, metric_buf);
        h->metricA = metric_buf[0];
        (void)metric_fn(font_obj, 0xea00, metric_buf);
        h->metricB = metric_buf[0];
        h->style_frame[0] = 0x48;
        h->style_frame[1] = 0x48;

        float scale = 0.0f;
        (void)scale_fn(font_obj, metric_buf, &scale);
        h->style_tail.scale_unit = 0;
        h->style_tail.reserved_0x0c = 0;
        h->style_tail.scale_w = scale;
        h->style_tail.scale_h = scale;
        h->style_tail.effect_weight_x = 0.0f;
        h->style_tail.effect_weight_y = 0.0f;
        h->style_tail.slant_ratio = 0.0f;
        h->style_tail.reserved_0x24 = 0.0f;

        *pFontHandle = handle;
    }

    release_entry_lock();

    if (rc != ORBIS_OK) {
        const s32 err = cleanup_handle_for_error(rc);
        LogFontOpenError(err);
        return err;
    }

    const auto* handle_native = GetNativeFont(handle);
    if (handle_native && (handle_native->flags & 0x10) != 0) {
        auto* tail = reinterpret_cast<Internal::FontLibTail*>(lib + 1);
        auto* list_lock = &tail->list_head_ptr;
        void* list_ptr = nullptr;
        for (;;) {
            list_ptr = *list_lock;
            if (list_ptr != reinterpret_cast<void*>(std::numeric_limits<std::uintptr_t>::max())) {
                std::atomic_ref<void*> ref(*list_lock);
                void* expected = list_ptr;
                if (ref.compare_exchange_weak(
                        expected,
                        reinterpret_cast<void*>(std::numeric_limits<std::uintptr_t>::max()),
                        std::memory_order_acq_rel)) {
                    break;
                }
            }
            Libraries::Kernel::sceKernelUsleep(0x1e);
        }

        auto* head_ptr = reinterpret_cast<OrbisFontHandle*>(list_ptr);
        if (head_ptr) {
            const OrbisFontHandle old_head = *head_ptr;
            if (auto* h = GetNativeFont(handle)) {
                h->prevFont = nullptr;
                h->nextFont = old_head;
            }
            if (old_head) {
                if (auto* old_native = GetNativeFont(old_head)) {
                    old_native->prevFont = handle;
                }
            }
            *head_ptr = handle;
        }
        *list_lock = list_ptr;
    }

    ReleaseLibraryLock(lib, prev_lib_lock);

    auto& st = Internal::GetState(handle);
    Internal::DestroyFreeTypeFace(st.ext_ft_face);
    for (auto& fb : st.system_fallback_faces) {
        Internal::DestroyFreeTypeFace(fb.ft_face);
    }
    st = {};
    st.library = library;
    st.font_set_type = 0;
    st.system_font_path.clear();
    {
        const u8* src = static_cast<const u8*>(fontAddress);
        st.ext_face_data.assign(src, src + fontSize);
    }

    const u32 chosen_index = open_params ? open_params->subfont_index : 0u;
    st.ext_ft_face = Internal::CreateFreeTypeFaceFromBytes(st.ext_face_data.data(),
                                                           st.ext_face_data.size(), chosen_index);

    if (st.ext_ft_face) {
        st.ext_cache.clear();
        st.scratch.clear();
        st.logged_ext_use = false;
        st.ext_scale_for_height = 0.0f;
        st.layout_cached = false;
        const Internal::FaceMetrics m = Internal::LoadFaceMetrics(st.ext_ft_face);
        Internal::PopulateStateMetrics(st, m);
        st.ext_face_ready = true;
    } else {
        st.ext_face_ready = false;
    }

    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontRenderCharGlyphImageHorizontal(OrbisFontHandle fontHandle, u32 code,
                                                       OrbisFontRenderSurface* surf, float x,
                                                       float y, OrbisFontGlyphMetrics* metrics,
                                                       OrbisFontRenderOutput* result) {
    LOG_TRACE(Lib_Font, "called");

    if (!fontHandle) {
        ClearRenderOutputs(metrics, result);
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    auto* font = GetNativeFont(fontHandle);
    if (!font || font->magic != 0x0F02) {
        ClearRenderOutputs(metrics, result);
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    if (code == 0) {
        ClearRenderOutputs(metrics, result);
        LOG_ERROR(Lib_Font, "NO_SUPPORT_CODE");
        return ORBIS_FONT_ERROR_NO_SUPPORT_CODE;
    }

    if (!surf || !metrics || !result) {
        ClearRenderOutputs(metrics, result);
        LOG_ERROR(Lib_Font, "INVALID_PARAMETER");
        return ORBIS_FONT_ERROR_INVALID_PARAMETER;
    }

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("fontHandle", fontHandle),
                  Param("code", code),
                  Param("surf", surf),
                  Param("x", x),
                  Param("y", y),
                  Param("metrics", metrics),
                  Param("result", result),
              }));

    u32 prev_lock_word = 0;
    if (!AcquireFontLock(font, prev_lock_word)) {
        ClearRenderOutputs(metrics, result);
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    CachedStyleSetDirectionWord(font->cached_style, 1);

    const s32 rc =
        Internal::RenderCharGlyphImageCore(fontHandle, code, surf, x, y, metrics, result);
    font->lock_word = prev_lock_word;

    if (rc != ORBIS_OK) {
        ClearRenderOutputs(metrics, result);
        LOG_ERROR(Lib_Font,
                  "FAILED rc={} code={} surf(buffer={}, widthByte={}, pixelSizeByte={}, width={}, "
                  "height={}, styleFlag={})",
                  rc, code, surf->buffer, surf->widthByte, surf->pixelSizeByte, surf->width,
                  surf->height, surf->styleFlag);
        return rc;
    }
    if (g_prompt_render_trace.active && g_prompt_render_trace.glyph_code == code) {
        u32 coverage_nonzero = 0;
        u32 coverage_sum = 0;
        u8 coverage_max = 0;
        const auto* surf_bytes = static_cast<const u8*>(surf->buffer);
        const u32 update_x = result->UpdateRect.x;
        const u32 update_y = result->UpdateRect.y;
        const u32 update_w = result->UpdateRect.w;
        const u32 update_h = result->UpdateRect.h;
        const u32 surface_w = static_cast<u32>(std::max(surf->width, 0));
        const u32 surface_h = static_cast<u32>(std::max(surf->height, 0));
        if (surf_bytes && surf->pixelSizeByte == 1 && update_x < surface_w &&
            update_y < surface_h) {
            const u32 sample_w = std::min(update_w, surface_w - update_x);
            const u32 sample_h = std::min(update_h, surface_h - update_y);
            for (u32 row = 0; row < sample_h; ++row) {
                const auto* row_ptr =
                    surf_bytes +
                    static_cast<size_t>(update_y + row) * static_cast<size_t>(surf->widthByte) +
                    static_cast<size_t>(update_x);
                for (u32 col = 0; col < sample_w; ++col) {
                    const u8 cov = row_ptr[col];
                    coverage_sum += cov;
                    coverage_nonzero += cov != 0;
                    coverage_max = std::max(coverage_max, cov);
                }
            }
        }
        LOG_INFO(Lib_Font,
                 "TextRender[{}]: index={} code=U+{:04X} call_xy=({}, {}) step_xy=({}, {}) "
                 "surf=[buffer={} widthByte={} pixelSizeByte={} width={} height={} scissor=({}, "
                 "{})-({}, {})] "
                 "surfaceImage.address={} "
                 "update=[{},{} {}x{}] img=[bx={} by={} adv={} stride={} w={} h={}] "
                 "coverage=[nz={} sum={} max={}]",
                 g_prompt_render_trace.label ? g_prompt_render_trace.label : "Text",
                 g_prompt_render_trace.index, code, x, y, g_prompt_render_trace.step_x,
                 g_prompt_render_trace.step_y, surf->buffer, surf->widthByte, surf->pixelSizeByte,
                 surf->width, surf->height, surf->sc_x0, surf->sc_y0, surf->sc_x1, surf->sc_y1,
                 static_cast<const void*>(result->SurfaceImage.address), result->UpdateRect.x,
                 result->UpdateRect.y, result->UpdateRect.w, result->UpdateRect.h,
                 result->ImageMetrics.bearingX, result->ImageMetrics.bearingY,
                 result->ImageMetrics.advance, result->ImageMetrics.stride,
                 result->ImageMetrics.width, result->ImageMetrics.height, coverage_nonzero,
                 coverage_sum, coverage_max);
        g_prompt_render_trace = {};
    }
    LogRenderResultSample(fontHandle, code, *metrics, *result);
    return ORBIS_OK;
}

void PS4_SYSV_ABI sceFontRenderSurfaceInit(OrbisFontRenderSurface* renderSurface, void* buffer,
                                           int bufWidthByte, int pixelSizeByte, int widthPixel,
                                           int heightPixel) {
    LOG_TRACE(Lib_Font, "called");

    if (!renderSurface) {
        LOG_ERROR(Lib_Font, "NULL_POINTER");
        return;
    }

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("renderSurface", renderSurface),
                  Param("buffer", buffer),
                  Param("bufWidthByte", bufWidthByte),
                  Param("pixelSizeByte", pixelSizeByte),
                  Param("widthPixel", widthPixel),
                  Param("heightPixel", heightPixel),
              }));

    LOG_DEBUG(Lib_Font, "RenderSurfaceInit: writing struct");
    const u32 w_nonneg = (widthPixel < 0) ? 0u : static_cast<u32>(widthPixel);
    const u32 h_nonneg = (heightPixel < 0) ? 0u : static_cast<u32>(heightPixel);
    renderSurface->buffer = buffer;
    renderSurface->widthByte = bufWidthByte;
    renderSurface->pixelSizeByte = static_cast<int8_t>(pixelSizeByte);
    renderSurface->pad0 = 0;
    renderSurface->styleFlag = 0;
    renderSurface->pad2 = 0;
    renderSurface->width = static_cast<s32>(w_nonneg);
    renderSurface->height = static_cast<s32>(h_nonneg);
    renderSurface->sc_x0 = 0;
    renderSurface->sc_y0 = 0;
    renderSurface->sc_x1 = w_nonneg;
    renderSurface->sc_y1 = h_nonneg;
    LOG_DEBUG(Lib_Font, "RenderSurfaceInit: done");
}

s32 PS4_SYSV_ABI sceFontSetScalePixel(OrbisFontHandle fontHandle, float w, float h) {
    LOG_TRACE(Lib_Font, "called");

    if (!fontHandle) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({Param("fontHandle", fontHandle), Param("w", w), Param("h", h)}));

    auto* font = GetNativeFont(fontHandle);
    if (!font || font->magic != 0x0F02) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    u32 prev_font_lock = 0;
    if (!AcquireFontLock(font, prev_font_lock)) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    if (Internal::StyleStateSetScalePixel(font->style_frame, w, h) != 0) {
        font->cached_style.layout_cache_state = 0;
    }

    if (auto* st = Internal::TryGetState(fontHandle)) {
        st->scale_w = w;
        st->scale_h = h;
        st->scale_point_active = false;
        st->ext_scale_for_height = 0.0f;
        st->layout_cached = false;
    }
    ReleaseFontLock(font, prev_font_lock);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontSetupRenderScalePixel(OrbisFontHandle fontHandle, float w, float h) {
    LOG_TRACE(Lib_Font, "called");

    if (!fontHandle) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    LOG_DEBUG(Lib_Font, "{}",
              formatParams({Param("fontHandle", fontHandle), Param("w", w), Param("h", h)}));

    auto* font = GetNativeFont(fontHandle);
    if (!font || font->magic != 0x0F02) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    u32 prev_cached_lock = 0;
    if (!AcquireCachedStyleLock(font, prev_cached_lock)) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    s32 rc = ORBIS_FONT_ERROR_NOT_BOUND_RENDERER;
    if (font->renderer_binding.renderer != nullptr) {
        if (Internal::StyleStateSetScalePixel(&font->cached_style, w, h) != 0) {
            font->cached_style.cache_flags_and_direction &= 0xFFFF0000u;
        }
        rc = ORBIS_OK;
        if (auto* st = Internal::TryGetState(fontHandle)) {
            st->render_scale_w = w;
            st->render_scale_h = h;
            st->render_scale_point_active = false;
        }
    }

    ReleaseCachedStyleLock(font, prev_cached_lock);
    if (rc != ORBIS_OK) {
        if (rc == ORBIS_FONT_ERROR_NOT_BOUND_RENDERER) {
            LOG_ERROR(Lib_Font, "NOT_BOUND");
        } else {
            LOG_ERROR(Lib_Font, "FAILED");
        }
    }
    return rc;
}

s32 PS4_SYSV_ABI sceFontSupportExternalFonts(OrbisFontLib library, u32 fontMax, u32 formats) {
    LOG_INFO(Lib_Font, "called");
    LOG_DEBUG(Lib_Font, "{}",
              formatParams({
                  Param("library", library),
                  Param("fontMax", fontMax),
                  Param("formats", formats),
              }));

    if (!library) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    auto* lib = static_cast<Internal::FontLibOpaque*>(library);
    if (lib->magic != 0x0F01) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    u32 prev_lock_word = 0;
    if (!AcquireLibraryLock(lib, prev_lock_word)) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    const auto alloc_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontAllocFn>(lib->alloc_vtbl[0]) : nullptr;
    const auto free_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontFreeFn>(lib->alloc_vtbl[1]) : nullptr;

    if (lib->external_fonts_ctx) {
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "ALREADY_SPECIFIED");
        return ORBIS_FONT_ERROR_ALREADY_SPECIFIED;
    }

    const u32 ctx_size = (fontMax << 6) | 0x20u;
    void* ctx = Core::Recompiled::Call(alloc_fn, lib->alloc_ctx, ctx_size);
    if (!ctx) {
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "ALLOCATION_FAILED");
        return ORBIS_FONT_ERROR_ALLOCATION_FAILED;
    }
    std::memset(ctx, 0, ctx_size);

    auto* header = static_cast<Internal::FontCtxHeader*>(ctx);
    void* list_head = nullptr;
    if (fontMax != 0) {
        list_head = static_cast<u8*>(ctx) + sizeof(Internal::FontCtxHeader);
    }
    if (fontMax != 0) {
        auto* entry = static_cast<Internal::FontCtxEntry*>(list_head);
        for (u32 i = 0; i < fontMax; i++) {
            std::memset(&entry[i], 0, sizeof(entry[i]));
        }
    }

    header->lock_word = 0;
    header->max_entries = fontMax;
    header->base = list_head;

    const auto* driver =
        lib->sys_driver ? reinterpret_cast<const Internal::SysDriver*>(lib->sys_driver) : nullptr;
    const auto support_fn = driver ? driver->support_formats : nullptr;
    if (!support_fn) {
        Core::Recompiled::Call(free_fn, lib->alloc_ctx, ctx);
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    const s32 support_rc = support_fn(library, formats);
    if (support_rc != ORBIS_OK) {
        Core::Recompiled::Call(free_fn, lib->alloc_ctx, ctx);
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "SUPPORT_FAILED");
        return support_rc;
    }

    lib->external_fonts_ctx = ctx;

    auto& ls = GetLibState(library);
    ls.alloc_ctx = lib->alloc_ctx;
    ls.alloc_fn = alloc_fn;
    ls.free_fn = free_fn;
    ls.support_external = true;
    ls.external_fontMax = fontMax;
    ls.external_formats = formats;
    ls.owned_external_fonts_ctx = ctx;
    ls.owned_external_fonts_ctx_size = ctx_size;

    ReleaseLibraryLock(lib, prev_lock_word);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontSupportSystemFonts(OrbisFontLib library) {
    LOG_INFO(Lib_Font, "called");
    LOG_DEBUG(Lib_Font, "{}", formatParams({Param("library", library)}));

    if (!library) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    auto* lib = static_cast<Internal::FontLibOpaque*>(library);
    if (lib->magic != 0x0F01) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    u32 prev_lock_word = 0;
    if (!AcquireLibraryLock(lib, prev_lock_word)) {
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }

    const auto alloc_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontAllocFn>(lib->alloc_vtbl[0]) : nullptr;
    const auto free_fn =
        lib->alloc_vtbl ? reinterpret_cast<Internal::FontFreeFn>(lib->alloc_vtbl[1]) : nullptr;

    if (lib->sysfonts_ctx) {
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "ALREADY_SPECIFIED");
        return ORBIS_FONT_ERROR_ALREADY_SPECIFIED;
    }

    constexpr u32 kSysCtxSize = 0x1020;
    void* ctx = Core::Recompiled::Call(alloc_fn, lib->alloc_ctx, kSysCtxSize);
    if (!ctx) {
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "ALLOCATION_FAILED");
        return ORBIS_FONT_ERROR_ALLOCATION_FAILED;
    }
    std::memset(ctx, 0, kSysCtxSize);

    auto* header = static_cast<Internal::FontCtxHeader*>(ctx);
    header->lock_word = 0;
    header->max_entries = 0x40;
    header->base = reinterpret_cast<u8*>(ctx) + sizeof(Internal::FontCtxHeader);

    auto* entries = static_cast<Internal::FontCtxEntry*>(header->base);
    for (u32 i = 0; i < header->max_entries; i++) {
        std::memset(&entries[i], 0, sizeof(entries[i]));
    }

    const auto* driver =
        lib->sys_driver ? reinterpret_cast<const Internal::SysDriver*>(lib->sys_driver) : nullptr;
    const auto support_fn = driver ? driver->support_formats : nullptr;
    if (!support_fn) {
        Core::Recompiled::Call(free_fn, lib->alloc_ctx, ctx);
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "INVALID_LIBRARY");
        return ORBIS_FONT_ERROR_INVALID_LIBRARY;
    }
    const s32 support_rc = support_fn(library, 0x52);
    if (support_rc != ORBIS_OK) {
        Core::Recompiled::Call(free_fn, lib->alloc_ctx, ctx);
        ReleaseLibraryLock(lib, prev_lock_word);
        LOG_ERROR(Lib_Font, "SUPPORT_FAILED");
        return support_rc;
    }

    lib->sysfonts_ctx = ctx;

    auto& ls = GetLibState(library);
    ls.alloc_ctx = lib->alloc_ctx;
    ls.alloc_fn = alloc_fn;
    ls.free_fn = free_fn;
    ls.support_system = true;
    ls.owned_sysfonts_ctx = ctx;
    ls.owned_sysfonts_ctx_size = kSysCtxSize;

    ReleaseLibraryLock(lib, prev_lock_word);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceFontUnbindRenderer(OrbisFontHandle fontHandle) {
    LOG_TRACE(Lib_Font, "called");
    LOG_DEBUG(Lib_Font, "{}", formatParams({Param("fontHandle", fontHandle)}));

    auto* font = GetNativeFont(fontHandle);
    if (!font) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    u32 prev_cached_lock = 0;
    if (!AcquireCachedStyleLock(font, prev_cached_lock)) {
        LOG_ERROR(Lib_Font, "INVALID_HANDLE");
        return ORBIS_FONT_ERROR_INVALID_FONT_HANDLE;
    }

    s32 rc = ORBIS_FONT_ERROR_NOT_BOUND_RENDERER;
    if (font->renderer_binding.renderer != nullptr) {
        rc = ORBIS_OK;
        font->renderer_binding.renderer = nullptr;
        if (auto* st = Internal::TryGetState(fontHandle)) {
            st->bound_renderer = nullptr;
        }
    }

    ReleaseCachedStyleLock(font, prev_cached_lock);
    if (rc != ORBIS_OK) {
        if (rc == ORBIS_FONT_ERROR_NOT_BOUND_RENDERER) {
            LOG_ERROR(Lib_Font, "NOT_BOUND");
        } else {
            LOG_ERROR(Lib_Font, "FAILED");
        }
    }
    return rc;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("CUKn5pX-NVY", "libSceFont", 1, "libSceFont", sceFontAttachDeviceCacheBuffer);
    LIB_FUNCTION("3OdRkSjOcog", "libSceFont", 1, "libSceFont", sceFontBindRenderer);
    LIB_FUNCTION("vzHs3C8lWJk", "libSceFont", 1, "libSceFont", sceFontCloseFont);
    LIB_FUNCTION("n590hj5Oe-k", "libSceFont", 1, "libSceFont", sceFontCreateLibraryWithEdition);
    LIB_FUNCTION("WaSFJoRWXaI", "libSceFont", 1, "libSceFont", sceFontCreateRendererWithEdition);
    LIB_FUNCTION("FXP359ygujs", "libSceFont", 1, "libSceFont", sceFontDestroyLibrary);
    LIB_FUNCTION("exAxkyVLt0s", "libSceFont", 1, "libSceFont", sceFontDestroyRenderer);
    LIB_FUNCTION("L97d+3OgMlE", "libSceFont", 1, "libSceFont", sceFontGetCharGlyphMetrics);
    LIB_FUNCTION("sDuhHGNhHvE", "libSceFont", 1, "libSceFont", sceFontGetKerning);
    LIB_FUNCTION("CkVmLoCNN-8", "libSceFont", 1, "libSceFont", sceFontGetScalePixel);
    LIB_FUNCTION("whrS4oksXc4", "libSceFont", 1, "libSceFont", sceFontMemoryInit);
    LIB_FUNCTION("h6hIgxXEiEc", "libSceFont", 1, "libSceFont", sceFontMemoryTerm);
    LIB_FUNCTION("KXUpebrFk1U", "libSceFont", 1, "libSceFont", sceFontOpenFontMemory);
    LIB_FUNCTION("kAenWy1Zw5o", "libSceFont", 1, "libSceFont",
                 sceFontRenderCharGlyphImageHorizontal);
    LIB_FUNCTION("gdUCnU0gHdI", "libSceFont", 1, "libSceFont", sceFontRenderSurfaceInit);
    LIB_FUNCTION("N1EBMeGhf7E", "libSceFont", 1, "libSceFont", sceFontSetScalePixel);
    LIB_FUNCTION("6vGCkkQJOcI", "libSceFont", 1, "libSceFont", sceFontSetupRenderScalePixel);
    LIB_FUNCTION("mz2iTY0MK4A", "libSceFont", 1, "libSceFont", sceFontSupportExternalFonts);
    LIB_FUNCTION("SsRbbCiWoGw", "libSceFont", 1, "libSceFont", sceFontSupportSystemFonts);
    LIB_FUNCTION("1QjhKxrsOB8", "libSceFont", 1, "libSceFont", sceFontUnbindRenderer);
};

} // namespace Libraries::Font
