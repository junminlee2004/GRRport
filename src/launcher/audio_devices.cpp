// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_init.h>

#include "core/libraries/audio/openal_manager.h"
#include "core/port_settings.h"
#include "launcher/audio_devices.h"

namespace GrrPort::Launcher::AudioDevices {

namespace {

std::vector<std::string> SdlDevices() {
    std::vector<std::string> names;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return names;
    }
    int count = 0;
    if (SDL_AudioDeviceID* const devices = SDL_GetAudioPlaybackDevices(&count)) {
        for (int i = 0; i < count; ++i) {
            if (const char* const name = SDL_GetAudioDeviceName(devices[i])) {
                names.emplace_back(name);
            }
        }
        SDL_free(devices);
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return names;
}

} // namespace

u32 Backend() {
    return PortSettings.GetAudioBackend() == AudioBackend::OpenAL ? AudioBackend::OpenAL
                                                                  : AudioBackend::SDL;
}

Chosen Get(u32 backend) {
    if (backend == AudioBackend::OpenAL) {
        return {PortSettings.GetOpenALMainOutputDevice(),
                PortSettings.GetOpenALPadSpkOutputDevice()};
    }
    return {PortSettings.GetSDLMainOutputDevice(), PortSettings.GetSDLPadSpkOutputDevice()};
}

void Set(u32 backend, const Chosen& chosen) {
    if (backend == AudioBackend::OpenAL) {
        PortSettings.SetOpenALMainOutputDevice(chosen.main);
        PortSettings.SetOpenALPadSpkOutputDevice(chosen.pad_speaker);
    } else {
        PortSettings.SetSDLMainOutputDevice(chosen.main);
        PortSettings.SetSDLPadSpkOutputDevice(chosen.pad_speaker);
    }
}

std::vector<std::string> List(u32 backend, const Chosen& chosen) {
    std::vector<std::string> names{std::string{Default}};
    const std::vector<std::string> devices =
        backend == AudioBackend::OpenAL ? Libraries::AudioOut::OpenALDevice::GetAvailableDevices()
                                        : SdlDevices();
    names.insert(names.end(), devices.begin(), devices.end());
    for (const std::string& name : {chosen.main, chosen.pad_speaker}) {
        if (std::ranges::find(names, name) == names.end()) {
            names.push_back(name);
        }
    }
    return names;
}

} // namespace GrrPort::Launcher::AudioDevices
