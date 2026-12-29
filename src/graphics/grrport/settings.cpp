// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/string_util.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::Settings {

namespace {

using json = nlohmann::json;

constexpr const char* Section = "GRRport";

std::mutex g_mutex;
std::optional<Values> g_values;

std::filesystem::path ConfigPath() {
    return Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "config.json";
}

json ReadConfig() {
    std::ifstream in{ConfigPath()};
    if (!in.good()) {
        return json::object();
    }
    json root = json::parse(in, nullptr, false);
    return root.is_object() ? root : json::object();
}

bool ReadBool(const json& section, const char* key, bool fallback) {
    const auto it = section.find(key);
    return it != section.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

u32 ReadU32(const json& section, const char* key, u32 fallback) {
    const auto it = section.find(key);
    return it != section.end() && it->is_number_unsigned() ? it->get<u32>() : fallback;
}

// A text; none reads as empty.
std::string ReadText(const json& section, const char* key) {
    const auto it = section.find(key);
    return it != section.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

constexpr std::pair<VSync, std::string_view> VSyncNames[] = {
    {VSync::Off, "off"},
    {VSync::DoubleBuffered, "double"},
    {VSync::TripleBuffered, "triple"},
};

constexpr std::pair<Quality, std::string_view> QualityNames[] = {
    {Quality::Max, "max"},       {Quality::High, "high"}, {Quality::Original, "original"},
    {Quality::Medium, "medium"}, {Quality::Low, "low"},   {Quality::Lowest, "lowest"},
    {Quality::Off, "off"},
};

constexpr std::pair<Upscaler, std::string_view> UpscalerNames[] = {
    {Upscaler::Off, "off"},   {Upscaler::Fsr3, "fsr3"}, {Upscaler::Fsr4, "fsr4"},
    {Upscaler::Dlss, "dlss"}, {Upscaler::Xess, "xess"}, {Upscaler::Sgsr2, "sgsr2"},
    {Upscaler::Fsr1, "fsr1"},
};

constexpr std::pair<UpscaleQuality, std::string_view> UpscaleQualityNames[] = {
    {UpscaleQuality::Native, "native"},
    {UpscaleQuality::Quality, "quality"},
    {UpscaleQuality::Balanced, "balanced"},
    {UpscaleQuality::Performance, "performance"},
    {UpscaleQuality::UltraPerformance, "ultra_performance"},
};

constexpr std::pair<FrameGeneration, std::string_view> FrameGenerationNames[] = {
    {FrameGeneration::Off, "off"},
    {FrameGeneration::Fsr314, "fsr314"},
    {FrameGeneration::Fsr316, "fsr316"},
};

constexpr std::pair<LowLatency, std::string_view> LowLatencyNames[] = {
    {LowLatency::Off, "off"},
    {LowLatency::Reflex, "reflex"},
    {LowLatency::AntiLag2, "anti_lag_2"},
    {LowLatency::Universal, "universal"},
};

// The choice whose name the section holds; a name the table lacks leaves the value.
template <typename Choice, size_t N>
void ReadName(const json& section, const char* key,
              const std::pair<Choice, std::string_view> (&names)[N], Choice& value) {
    const std::string stored = ReadText(section, key);
    for (const auto& [choice, name] : names) {
        if (stored == name) {
            value = choice;
        }
    }
}

// The choice's name; one the table lacks gives none, which reads as the default.
template <typename Choice, size_t N>
std::string NameOf(const std::pair<Choice, std::string_view> (&names)[N], Choice value) {
    for (const auto& [choice, name] : names) {
        if (choice == value) {
            return std::string(name);
        }
    }
    return {};
}

void ReadGraphics(const json& section, Graphics& graphics) {
    ReadName(section, "shadow_quality", QualityNames, graphics.shadows);
    // Older configs hold a switch.
    if (!ReadBool(section, "ambient_occlusion", true)) {
        graphics.ambient_occlusion = Quality::Off;
    }
    ReadName(section, "ambient_occlusion", QualityNames, graphics.ambient_occlusion);
    graphics.depth_of_field = ReadBool(section, "depth_of_field", graphics.depth_of_field);
    graphics.bloom = ReadBool(section, "bloom", graphics.bloom);
    graphics.antialiasing = ReadBool(section, "antialiasing", graphics.antialiasing);
    graphics.outlines = ReadBool(section, "outlines", graphics.outlines);
    graphics.distortion = ReadBool(section, "distortion", graphics.distortion);
    graphics.half_resolution_particles =
        ReadBool(section, "half_resolution_particles", graphics.half_resolution_particles);
    const auto choice = [&](const char* key, std::span<const u32> choices, u32& value) {
        const u32 stored = ReadU32(section, key, value);
        if (std::ranges::contains(choices, stored)) {
            value = stored;
        }
    };
    choice("anisotropic_filtering", AnisotropyLevels, graphics.anisotropic_filtering);
    // Older configs hold one distance for both.
    choice("detail_distance", DetailLevels, graphics.near_environment_detail);
    choice("detail_distance", DetailLevels, graphics.character_detail);
    choice("near_environment_detail", DetailLevels, graphics.near_environment_detail);
    choice("character_detail", DetailLevels, graphics.character_detail);
    choice("far_environment_detail", FarDetailLevels, graphics.far_environment_detail);
    choice("object_distance", DetailLevels, graphics.object_distance);
    ReadName(section, "pedestrian_density", QualityNames, graphics.pedestrian_density);
    choice("field_of_view", FieldOfViewLevels, graphics.field_of_view);
    choice("screen_shake", ScreenShakeLevels, graphics.screen_shake);
    ReadName(section, "upscaler", UpscalerNames, graphics.upscaler);
    ReadName(section, "upscale_quality", UpscaleQualityNames, graphics.upscale_quality);
    choice("upscale_sharpening", UpscaleSharpeningLevels, graphics.upscale_sharpening);
    ReadName(section, "frame_generation", FrameGenerationNames, graphics.frame_generation);
    ReadName(section, "low_latency", LowLatencyNames, graphics.low_latency);
}

void ReadGame(const json& section, Game& game) {
    game.frame_rate = ReadU32(section, "frame_rate", game.frame_rate);
    if (const auto aspect = section.find("aspect");
        aspect != section.end() && aspect->is_string()) {
        game.aspect = aspect->get<std::string>();
    }
    if (const auto size = section.find("render_size"); size != section.end() && size->is_string()) {
        game.render_size = size->get<std::string>();
    }
    if (const auto vita = section.find("vita_menus"); vita != section.end() && vita->is_boolean()) {
        game.vita_menus = vita->get<bool>();
    }
    if (const auto slide = section.find("slide_motion_steering");
        slide != section.end() && slide->is_boolean()) {
        game.slide_motion = slide->get<bool>();
    }
    if (const auto prompts = section.find("button_prompts");
        prompts != section.end() && prompts->is_string()) {
        game.button_prompts = prompts->get<std::string>();
    }
    if (const auto extras = section.find("extras");
        extras != section.end() && extras->is_object()) {
        for (const auto& [name, on] : extras->items()) {
            if (on.is_boolean()) {
                game.extras.emplace(name, on.get<bool>());
            }
        }
    }
}

// The button prompts as GR2Fork's section names them, for a file from before GRRport had its own
// setting. "off" is the game's own prompts there.
void ReadOldPrompts(const json& root, Game& game) {
    const auto fork = root.find("GR2Fork");
    if (fork == root.end() || !fork->is_object()) {
        return;
    }
    if (const auto layout = fork->find("grrPromptLayout");
        layout != fork->end() && layout->is_string()) {
        const std::string name = Common::ToLower(layout->get<std::string>());
        game.button_prompts = name == "off" ? "playstation" : name;
    }
}

Values FromJson(const json& root) {
    Values values;
    ReadOldPrompts(root, values.game);
    const auto it = root.find(Section);
    if (it == root.end() || !it->is_object()) {
        return values;
    }
    const json& section = *it;
    ReadGame(section, values.game);
    ReadGraphics(section, values.graphics);
    values.texture_streaming_mb =
        ReadU32(section, "texture_streaming_mb", values.texture_streaming_mb);
    Display& display = values.display;
    display.fullscreen = ReadBool(section, "fullscreen", display.fullscreen);
    display.exclusive = ReadBool(section, "exclusive_fullscreen", display.exclusive);
    if (const auto monitor = section.find("monitor");
        monitor != section.end() && monitor->is_array() && monitor->size() == 2 &&
        (*monitor)[0].is_number_integer() && (*monitor)[1].is_number_integer()) {
        display.monitor = Point{(*monitor)[0].get<s32>(), (*monitor)[1].get<s32>()};
    }
    display.automatic_size = ReadBool(section, "automatic_size", display.automatic_size);
    display.width = ReadU32(section, "width", display.width);
    display.height = ReadU32(section, "height", display.height);
    display.refresh_rate = ReadU32(section, "refresh_rate", display.refresh_rate);
    display.gpu_crash_catcher = ReadBool(section, "gpu_crash_catcher", display.gpu_crash_catcher);
    ReadName(section, "vsync", VSyncNames, display.vsync);
    display.hdr = ReadBool(section, "hdr", display.hdr);
    display.hdr_peak_nits = ReadU32(section, "hdr_peak_nits", display.hdr_peak_nits);
    display.hdr_paper_white_nits =
        ReadU32(section, "hdr_paper_white_nits", display.hdr_paper_white_nits);
    Proxy& proxy = values.proxy;
    proxy.host = ReadText(section, "proxy_host");
    // A number that is no port counts as not set.
    if (const u32 port = ReadU32(section, "proxy_port", proxy.port); port >= 1 && port <= 65535) {
        proxy.port = port;
    }
    proxy.username = ReadText(section, "proxy_username");
    proxy.password = ReadText(section, "proxy_password");
    return values;
}

json ToJson(const Values& values) {
    const Display& display = values.display;
    const Graphics& graphics = values.graphics;
    const Game& game = values.game;
    json extras = json::object();
    for (const auto& [name, on] : game.extras) {
        extras[name] = on;
    }
    return json{
        {"fullscreen", display.fullscreen},
        {"exclusive_fullscreen", display.exclusive},
        {"monitor",
         display.monitor ? json::array({display.monitor->x, display.monitor->y}) : json(nullptr)},
        {"automatic_size", display.automatic_size},
        {"width", display.width},
        {"height", display.height},
        {"refresh_rate", display.refresh_rate},
        {"vsync", NameOf(VSyncNames, display.vsync)},
        {"hdr", display.hdr},
        {"hdr_peak_nits", display.hdr_peak_nits},
        {"hdr_paper_white_nits", display.hdr_paper_white_nits},
        {"gpu_crash_catcher", display.gpu_crash_catcher},
        {"frame_rate", game.frame_rate},
        {"aspect", game.aspect},
        {"render_size", game.render_size},
        {"vita_menus", game.vita_menus},
        {"slide_motion_steering", game.slide_motion},
        {"button_prompts", game.button_prompts},
        {"extras", std::move(extras)},
        {"texture_streaming_mb", values.texture_streaming_mb},
        {"shadow_quality", NameOf(QualityNames, graphics.shadows)},
        {"ambient_occlusion", NameOf(QualityNames, graphics.ambient_occlusion)},
        {"depth_of_field", graphics.depth_of_field},
        {"bloom", graphics.bloom},
        {"antialiasing", graphics.antialiasing},
        {"outlines", graphics.outlines},
        {"distortion", graphics.distortion},
        {"half_resolution_particles", graphics.half_resolution_particles},
        {"anisotropic_filtering", graphics.anisotropic_filtering},
        {"near_environment_detail", graphics.near_environment_detail},
        {"character_detail", graphics.character_detail},
        {"far_environment_detail", graphics.far_environment_detail},
        {"object_distance", graphics.object_distance},
        {"pedestrian_density", NameOf(QualityNames, graphics.pedestrian_density)},
        {"field_of_view", graphics.field_of_view},
        {"screen_shake", graphics.screen_shake},
        {"upscaler", NameOf(UpscalerNames, graphics.upscaler)},
        {"upscale_quality", NameOf(UpscaleQualityNames, graphics.upscale_quality)},
        {"upscale_sharpening", graphics.upscale_sharpening},
        {"frame_generation", NameOf(FrameGenerationNames, graphics.frame_generation)},
        {"low_latency", NameOf(LowLatencyNames, graphics.low_latency)},
        {"proxy_host", values.proxy.host},
        {"proxy_port", values.proxy.port},
        {"proxy_username", values.proxy.username},
        {"proxy_password", values.proxy.password},
    };
}

const Values& Loaded() {
    if (!g_values) {
        g_values = FromJson(ReadConfig());
    }
    return *g_values;
}

bool Write(const Values& values) {
    g_values = values;
    json root = ReadConfig();
    root[Section] = ToJson(values);
    return Common::FS::WriteWholeFile(ConfigPath(),
                                      root.dump(4, ' ', false, json::error_handler_t::replace));
}

} // namespace

Values WithPreset(Values values, const Preset& preset) {
    Graphics& graphics = values.graphics;
    graphics.shadows = preset.shadows;
    graphics.ambient_occlusion = preset.ambient_occlusion;
    graphics.depth_of_field = preset.depth_of_field;
    graphics.bloom = preset.bloom;
    graphics.antialiasing = preset.antialiasing;
    graphics.outlines = preset.outlines;
    graphics.distortion = preset.distortion;
    graphics.half_resolution_particles = preset.half_resolution_particles;
    graphics.anisotropic_filtering = preset.anisotropic_filtering;
    graphics.near_environment_detail = preset.near_environment_detail;
    graphics.character_detail = preset.character_detail;
    graphics.far_environment_detail = preset.far_environment_detail;
    graphics.object_distance = preset.object_distance;
    graphics.pedestrian_density = preset.pedestrian_density;
    values.texture_streaming_mb = preset.texture_streaming_mb;
    if (!preset.aspect.empty()) {
        values.game.aspect = preset.aspect;
        values.game.render_size = preset.render_size;
    }
    if (preset.handheld) {
        values.display.vsync = VSync::Off;
    }
    return values;
}

size_t MatchPreset(const Values& values) {
    const auto matches = [&](const Preset& preset) {
        const Values set = WithPreset(values, preset);
        return set.graphics == values.graphics && set.game.aspect == values.game.aspect &&
               set.game.render_size == values.game.render_size &&
               set.texture_streaming_mb == values.texture_streaming_mb;
    };
    return std::ranges::find_if(Presets, matches) - Presets.begin();
}

Values Get() {
    std::scoped_lock lock{g_mutex};
    return Loaded();
}

Graphics LiveGraphics() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next_look{};
    static std::filesystem::file_time_type seen{};
    std::scoped_lock lock{g_mutex};
    if (const auto now = Clock::now(); now >= next_look) {
        next_look = now + std::chrono::seconds{1};
        std::error_code error;
        const auto written = std::filesystem::last_write_time(ConfigPath(), error);
        if (!error && written != seen) {
            const json root = ReadConfig();
            // A file still being written does not parse: the next look reads it.
            if (!root.empty()) {
                const bool first = seen == std::filesystem::file_time_type{};
                seen = written;
                Values values = Loaded();
                values.graphics = FromJson(root).graphics;
                g_values = values;
                if (!first) {
                    LOG_INFO(Config, "GRRport: took the graphics settings of config.json");
                }
            }
        }
    }
    return Loaded().graphics;
}

VSync LiveVSync() {
    std::scoped_lock lock{g_mutex};
    return Loaded().display.vsync;
}

bool Set(const Values& values) {
    std::scoped_lock lock{g_mutex};
    return Write(values);
}

std::string Describe() {
    std::scoped_lock lock{g_mutex};
    json settings = ToJson(Loaded());
    // Players give their logs to others.
    for (const char* own : {"proxy_host", "proxy_username", "proxy_password"}) {
        if (const auto it = settings.find(own); it != settings.end() && *it != "") {
            *it = "set";
        }
    }
    return settings.dump(-1, ' ', false, json::error_handler_t::replace);
}

} // namespace GrrPort::Settings
