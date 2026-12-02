#include "Sound.hpp"
#include "runtime/Log.hpp"
#include <algorithm>
#include <cmath>
#include <dlfcn.h>

namespace tickcommand {
namespace {
constexpr float kMinScale = 0.1f;
constexpr float kMaxScale = 4.0f;
constexpr float kMaxPitch = 10.0f;
constexpr std::size_t kMaxTracked = 4096;

int setPitchHook(void* channel, float pitch) { return Sound::get().setPitch(channel, pitch); }
int playSoundHook(void* system, void* sound, void* group, bool paused, void** channel) {
    return Sound::get().playSound(system, sound, group, paused, channel);
}
}

Sound& Sound::get() {
    static auto* sound = new Sound;
    return *sound;
}

bool Sound::install(Host& host) {
    std::scoped_lock lock(mutex);
    if (installed) return true;
    void* fmod = dlopen("libfmod.so", RTLD_NOW | RTLD_NOLOAD);
    if (!fmod) { log(ANDROID_LOG_WARN, "sound scaling unavailable: libfmod.so is not loaded"); return false; }
    void* pitch = dlsym(fmod, "_ZN4FMOD14ChannelControl8setPitchEf");
    void* play = dlsym(fmod, "_ZN4FMOD6System9playSoundEPNS_5SoundEPNS_12ChannelGroupEbPPNS_7ChannelE");
    dlclose(fmod);
    if (!pitch) { log(ANDROID_LOG_WARN, "sound scaling unavailable: FMOD setPitch export not found"); return false; }
    SetPitchFn pitchOriginal{};
    if (!host.install(pitch, reinterpret_cast<void*>(&setPitchHook), reinterpret_cast<void**>(&pitchOriginal)) || !pitchOriginal) {
        log(ANDROID_LOG_WARN, "sound scaling unavailable: setPitch hook failed");
        return false;
    }
    setPitchOriginal = pitchOriginal;
    if (play) {
        PlaySoundFn playOriginal{};
        if (host.install(play, reinterpret_cast<void*>(&playSoundHook), reinterpret_cast<void**>(&playOriginal)) && playOriginal)
            playSoundOriginal = playOriginal;
        else log(ANDROID_LOG_WARN, "sound scaling: playSound hook failed, new sounds pick up the rate on their first pitch update");
    }
    installed = true;
    log(ANDROID_LOG_INFO, "sound scaling hooks installed (playSound=%d)", playSoundOriginal != nullptr);
    return true;
}

void Sound::forget() {
    std::scoped_lock lock(mutex);
    channels.clear();
    setPitchOriginal = nullptr;
    playSoundOriginal = nullptr;
    installed = false;
    scale.store(1.0f, std::memory_order_release);
}

void Sound::setScale(float value) {
    if (!std::isfinite(value)) value = 1.0f;
    value = std::clamp(value, kMinScale, kMaxScale);
    if (std::fabs(value - 1.0f) < 0.01f) value = 1.0f;
    const auto previous = scale.load(std::memory_order_acquire);
    if (std::fabs(value - previous) < 0.005f) return;
    scale.store(value, std::memory_order_release);
    apply(value);
}

void Sound::apply(float value) {
    std::scoped_lock lock(mutex);
    if (!setPitchOriginal) return;
    for (auto it = channels.begin(); it != channels.end();) {
        const auto result = setPitchOriginal(it->first, std::clamp(it->second * value, 0.0f, kMaxPitch));
        if (result != 0) it = channels.erase(it);
        else ++it;
    }
}

int Sound::setPitch(void* channel, float pitch) {
    const auto value = scale.load(std::memory_order_acquire);
    SetPitchFn original{};
    {
        std::scoped_lock lock(mutex);
        original = setPitchOriginal;
        if (original && channel && std::isfinite(pitch)) {
            if (channels.size() >= kMaxTracked) channels.clear();
            channels[channel] = pitch;
        }
    }
    if (!original) return 0;
    return original(channel, value == 1.0f || !std::isfinite(pitch) ? pitch : std::clamp(pitch * value, 0.0f, kMaxPitch));
}

int Sound::playSound(void* system, void* sound, void* group, bool paused, void** channel) {
    const auto original = playSoundOriginal;
    if (!original) return 0;
    const auto result = original(system, sound, group, paused, channel);
    if (result != 0 || !channel || !*channel) return result;
    const auto value = scale.load(std::memory_order_acquire);
    SetPitchFn pitchOriginal{};
    {
        std::scoped_lock lock(mutex);
        pitchOriginal = setPitchOriginal;
        if (pitchOriginal) {
            if (channels.size() >= kMaxTracked) channels.clear();
            channels[*channel] = 1.0f;
        }
    }
    if (pitchOriginal && value != 1.0f) pitchOriginal(*channel, std::clamp(value, 0.0f, kMaxPitch));
    return result;
}
}
