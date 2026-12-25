// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hidapi.h>
#include <SDL3/SDL_stdinc.h>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "common/thread.h"
#include "core/emulator_settings.h"
#include "core/libraries/audio/audioout.h"
#include "input/controller.h"
#include "input/pad_speaker.h"
#include "input/sbc_encoder.h"

namespace Input::PadSpeaker {

namespace {

using Clock = std::chrono::steady_clock;

/// Input past 100 ms at 48 kHz drops its oldest samples, so the pad keeps time with the picture.
constexpr size_t MaxBuffered = 4800;

struct Lane {
    Lane(SDL_Gamepad* pad_, SDL_hid_device* hid_) : pad{pad_}, hid{hid_} {}

    ~Lane() {
        if (thread.joinable()) {
            thread.request_stop();
            thread.join();
        }
        SDL_hid_close(hid);
    }

    SDL_Gamepad* const pad;
    SDL_hid_device* const hid;
    /// Guarded by the registry's mutex.
    bool streaming = false;
    std::atomic<bool> failed{false};
    std::jthread thread;

    /// Guards the members below it, which the stream thread reads.
    std::mutex mutex;
    /// Mono input at 48 kHz, oldest first.
    std::vector<float> samples;
    /// DualShock 4 report bytes: rumble at bytes 6 and 7, and the lightbar once known.
    std::array<u8, 2> rumble{};
    std::optional<std::array<u8, 3>> led;
    bool effects_changed = false;
};

struct Registry {
    std::mutex mutex;
    std::vector<std::unique_ptr<Lane>> lanes;

    Lane* Find(SDL_Gamepad* pad) {
        const auto it = std::ranges::find_if(
            lanes, [pad](const std::unique_ptr<Lane>& lane) { return lane->pad == pad; });
        return it == lanes.end() ? nullptr : it->get();
    }
};

Registry& GetRegistry() {
    // Never destroyed: stream threads run until the process ends.
    static auto* const registry = new Registry;
    return *registry;
}

bool IsWirelessDualShock4(SDL_Gamepad* pad) {
    constexpr u16 SonyVendor = 0x054C;
    const u16 product = SDL_GetGamepadProduct(pad);
    return SDL_GetGamepadConnectionState(pad) == SDL_JOYSTICK_CONNECTION_WIRELESS &&
           SDL_GetGamepadVendor(pad) == SonyVendor && (product == 0x05C4 || product == 0x09CC);
}

#if defined(__linux__) && !defined(__ANDROID__)
/// The physical path of the pad behind a hidraw node, as the node's uevent names it.
std::optional<std::string> PhysicalPath(std::string_view path) {
    const std::string node{path.substr(path.rfind('/') + 1)};
    std::ifstream uevent{"/sys/class/hidraw/" + node + "/device/uevent"};
    for (std::string line; std::getline(uevent, line);) {
        if (line.starts_with("HID_PHYS=")) {
            return line.substr(9);
        }
    }
    return std::nullopt;
}

/// The kernel's Bluetooth HID and BlueZ name a Bluetooth pad's physical path after the adapter's
/// address. A pad that another program makes may take Bluetooth's bus without one: it has no
/// speaker, and it rejects the audio reports.
bool IsBluetoothAddress(std::string_view phys) {
    constexpr size_t Length = 17; // 6 bytes in hexadecimal, a colon between each
    if (phys.size() < Length) {
        return false;
    }
    for (size_t i = 0; i < Length; ++i) {
        const auto c = static_cast<unsigned char>(phys[i]);
        if (i % 3 == 2 ? c != ':' : std::isxdigit(c) == 0) {
            return false;
        }
    }
    return true;
}
#endif

/// The pad speaker port plays on the pad while its output device is the default one.
bool PlaysOnPad() {
    const std::string device = EmulatorSettings.GetAudioBackend() == AudioBackend::OpenAL
                                   ? EmulatorSettings.GetOpenALPadSpkOutputDevice()
                                   : EmulatorSettings.GetSDLPadSpkOutputDevice();
    return device.empty() || device == "Default Device";
}

bool TakesEffects(const Lane& lane) {
    return lane.streaming && !lane.failed;
}

/// Bluetooth output reports end in a CRC-32 of the HID header byte 0xA2 and the report.
template <size_t N>
void Seal(std::array<u8, N>& report) {
    constexpr u8 Header = 0xA2;
    const u32 crc = SDL_crc32(SDL_crc32(0, &Header, 1), report.data(), N - 4);
    for (size_t i = 0; i < 4; ++i) {
        report[N - 4 + i] = static_cast<u8>(crc >> (8 * i));
    }
}

/// Writes reports to the pad. A stream ends after two seconds of failed writes.
struct Writer {
    SDL_hid_device* hid;
    Clock::time_point last_ok = Clock::now();

    template <size_t N>
    bool Send(const std::array<u8, N>& report) {
        if (SDL_hid_write(hid, report.data(), N) >= 0) {
            last_ok = Clock::now();
            return true;
        }
        return Clock::now() - last_ok < std::chrono::seconds(2);
    }
};

/// Sleeps to the next tick. After a stall it starts again from now rather than send a burst.
void WaitTick(Clock::time_point& next, Clock::duration period) {
    next += period;
    const auto now = Clock::now();
    if (now > next + period) {
        next = now;
    }
    if (next > now) {
        Common::AccurateSleep(next - now, nullptr, false);
    }
}

/// Takes one tick of input, or silence while less has come.
template <size_t N>
void Take(Lane& lane, std::array<float, N>& input) {
    if (lane.samples.size() < N) {
        input.fill(0.0f);
        return;
    }
    std::copy_n(lane.samples.begin(), N, input.begin());
    lane.samples.erase(lane.samples.begin(), lane.samples.begin() + N);
}

/// Report 0x11 turns the DualShock 4's speaker on and carries its rumble and lightbar.
std::array<u8, 78> DualShock4Control(const Lane& lane) {
    std::array<u8, 78> report{};
    report[0] = 0x11;
    report[1] = 0xC4;                   // HID with CRC, input every 4 ms as SDL sets it
    report[2] = 0xA0;                   // audio on
    report[3] = lane.led ? 0x83 : 0x81; // rumble, speaker volume, lightbar once known
    report[6] = lane.rumble[0];
    report[7] = lane.rumble[1];
    if (lane.led) {
        std::ranges::copy(*lane.led, report.begin() + 8);
    }
    report[24] = 0x4F; // speaker volume, the pad's top step
    Seal(report);
    return report;
}

/// Report 0x17 carries four SBC frames, 16 ms at 32 kHz, to the speaker.
void DualShock4Audio(std::array<u8, 462>& report, SbcEncoder& encoder,
                     const std::array<float, 512>& mono, u16 frame_number) {
    report.fill(0);
    report[0] = 0x17;
    report[1] = 0x44; // stream, input every 4 ms
    report[2] = 0xA0; // audio on, input reports go on
    report[3] = static_cast<u8>(frame_number);
    report[4] = static_cast<u8>(frame_number >> 8);
    report[5] = 0x02; // speaker
    for (int f = 0; f < 4; ++f) {
        const float* samples = mono.data() + f * SbcEncoder::FrameSamples;
        encoder.Encode(samples, samples, report.data() + 6 + f * SbcEncoder::FrameBytes);
    }
    Seal(report);
}

void RunDualShock4(Lane& lane, const std::stop_token& stop) {
    Common::SetCurrentThreadName("GRRport:PadSpeaker");
    constexpr auto Period = std::chrono::milliseconds(16);
    SbcEncoder encoder;
    std::array<float, 768> input{};
    std::array<float, 512> mono{};
    std::array<u8, 462> audio{};
    u16 frame_number = 0;
    Writer writer{lane.hid};
    auto next = Clock::now();
    // SDL answers the pad's first full input report with a report that turns the speaker off, so
    // the control report goes out once more after a second.
    constexpr int ControlAgain = 64;
    // Ticks -2 and -1 send silence at once, so the pad holds 32 ms in hand for a late write.
    for (int tick = -2; !stop.stop_requested(); ++tick) {
        const bool lead = tick < 0;
        if (tick > 0) {
            WaitTick(next, Period);
        }
        std::optional<std::array<u8, 78>> control;
        {
            std::scoped_lock lock{lane.mutex};
            if (lane.effects_changed || tick == ControlAgain) {
                control = DualShock4Control(lane);
                lane.effects_changed = false;
            }
            if (lead) {
                input.fill(0.0f);
            } else {
                Take(lane, input);
            }
        }
        // 768 samples at 48 kHz become 512 at 32 kHz by linear interpolation.
        for (int m = 0; m < 256; ++m) {
            mono[2 * m] = input[3 * m];
            mono[2 * m + 1] = (input[3 * m + 1] + input[3 * m + 2]) / 2;
        }
        DualShock4Audio(audio, encoder, mono, frame_number);
        frame_number += 4;
        if ((control && !writer.Send(*control)) || !writer.Send(audio)) {
            LOG_WARNING(Input, "Pad speaker stream stopped: {}", SDL_GetError());
            lane.failed = true;
            return;
        }
    }
    // The loop sees the stop only between ticks, so effects changed after the last tick took them
    // go out now: the pad keeps the last rumble it got.
    std::scoped_lock lock{lane.mutex};
    if (lane.effects_changed) {
        writer.Send(DualShock4Control(lane));
    }
}

/// Starts the stream on the first pad speaker samples. The registry's mutex is held.
void Start(Lane& lane) {
    lane.streaming = true;
    // SDL's rumble stops, so SDL sends no report that turns the speaker off.
    SDL_RumbleGamepad(lane.pad, 0, 0, 0);
    {
        std::scoped_lock lock{lane.mutex};
        lane.effects_changed = true;
    }
    lane.thread = std::jthread{[&lane](std::stop_token stop) { RunDualShock4(lane, stop); }};
}

/// Mixes the port's buffer to mono at the port's volume and the volume slider.
void Push(Lane& lane, const Libraries::AudioOut::PortOut& port) {
    const auto& format = port.format_info;
    const u32 stride = format.num_channels;
    const u32 mixed = std::min(stride, 2u); // front left and right
    float gain = 0.0f;
    for (u32 ch = 0; ch < stride; ++ch) {
        gain = std::max(gain, static_cast<float>(port.volume[ch]) /
                                  Libraries::AudioOut::ORBIS_AUDIO_OUT_VOLUME_0DB);
    }
    gain *= EmulatorSettings.GetVolumeSlider() * 0.01f / mixed;

    std::scoped_lock lock{lane.mutex};
    for (u32 frame = 0; frame < port.buffer_frames; ++frame) {
        float sum = 0.0f;
        for (u32 ch = 0; ch < mixed; ++ch) {
            const u32 at = frame * stride + ch;
            sum += format.is_float ? static_cast<const float*>(port.output_buffer)[at]
                                   : static_cast<const s16*>(port.output_buffer)[at] / 32768.0f;
        }
        lane.samples.push_back(sum * gain);
    }
    if (lane.samples.size() > MaxBuffered) {
        lane.samples.erase(lane.samples.begin(),
                           lane.samples.end() - static_cast<std::ptrdiff_t>(MaxBuffered));
    }
}

} // Anonymous namespace

void Attach(SDL_Gamepad* pad) {
    if (!IsWirelessDualShock4(pad)) {
        return;
    }
    const char* path = SDL_GetGamepadPath(pad);
#if defined(__linux__) && !defined(__ANDROID__)
    if (const auto phys = path ? PhysicalPath(path) : std::nullopt;
        phys && !IsBluetoothAddress(*phys)) {
        LOG_INFO(Input, "No pad speaker stream for {}: it is not on a Bluetooth adapter ({})",
                 SDL_GetGamepadName(pad), *phys);
        return;
    }
#endif
    SDL_hid_device* hid = path ? SDL_hid_open_path(path) : nullptr;
    if (!hid) {
        LOG_WARNING(Input, "No pad speaker stream for {}: {}", SDL_GetGamepadName(pad),
                    SDL_GetError());
        return;
    }
    LOG_INFO(Input, "Pad speaker sound can play on {}", SDL_GetGamepadName(pad));
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    registry.lanes.push_back(std::make_unique<Lane>(pad, hid));
}

void Detach(SDL_Gamepad* pad) {
    std::unique_ptr<Lane> lane;
    {
        auto& registry = GetRegistry();
        std::scoped_lock lock{registry.mutex};
        const auto it = std::ranges::find_if(
            registry.lanes, [pad](const std::unique_ptr<Lane>& l) { return l->pad == pad; });
        if (it == registry.lanes.end()) {
            return;
        }
        lane = std::move(*it);
        registry.lanes.erase(it);
    }
    // The lane's destructor ends its thread and closes its handle, outside the registry's lock.
}

bool Output(const Libraries::AudioOut::PortOut& port) {
    if (port.type != Libraries::AudioOut::OrbisAudioOutPort::PadSpk || !PlaysOnPad()) {
        return false;
    }
    const GameControllers& controllers = *Common::Singleton<GameControllers>::Instance();
    SDL_Gamepad* pad = nullptr;
    for (size_t i = 0; i < 4 && !pad; ++i) {
        if (controllers[i]->user_id == port.userId) {
            pad = controllers[i]->m_sdl_gamepad;
        }
    }
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    Lane* lane = registry.Find(pad);
    if (!lane || lane->failed) {
        return false;
    }
    if (!lane->streaming) {
        Start(*lane);
    }
    Push(*lane, port);
    return true;
}

bool Play(SDL_Gamepad* pad, std::span<const float> samples) {
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    Lane* lane = registry.Find(pad);
    if (!lane || lane->failed) {
        return false;
    }
    if (!lane->streaming) {
        Start(*lane);
    }
    std::scoped_lock lane_lock{lane->mutex};
    lane->samples.assign(samples.begin(), samples.end());
    return true;
}

bool Rumble(SDL_Gamepad* pad, u16 low, u16 high, u32 duration_ms) {
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    if (Lane* lane = registry.Find(pad); lane) {
        std::scoped_lock lane_lock{lane->mutex};
        // SDL's DualShock 4 layout: the high frequency motor at byte 6, the low one at byte 7.
        const std::array<u8, 2> rumble{static_cast<u8>(high >> 8), static_cast<u8>(low >> 8)};
        lane->effects_changed |= rumble != lane->rumble;
        lane->rumble = rumble;
        if (TakesEffects(*lane)) {
            return true;
        }
    }
    return SDL_RumbleGamepad(pad, low, high, duration_ms);
}

bool SetLed(SDL_Gamepad* pad, u8 r, u8 g, u8 b) {
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    if (Lane* lane = registry.Find(pad); lane) {
        std::scoped_lock lane_lock{lane->mutex};
        const std::array<u8, 3> led{r, g, b};
        lane->effects_changed |= lane->led != led;
        lane->led = led;
        if (TakesEffects(*lane)) {
            return true;
        }
    }
    return SDL_SetGamepadLED(pad, r, g, b);
}

} // namespace Input::PadSpeaker
