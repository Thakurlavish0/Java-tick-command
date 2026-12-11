#include "Sound.hpp"
#include "runtime/Log.hpp"
#include <algorithm>
#include <cmath>
#include <dlfcn.h>

namespace tickcommand {
namespace {
constexpr float kMinScale = 0.05f;
constexpr float kMaxScale = 5.0f;
constexpr float kMinPitch = 0.01f;
constexpr float kMaxPitch = 10.0f;
constexpr std::size_t kMaxTracked = 4096;

int setPitchHook(void* channel, float pitch) { return Sound::get().setPitch(channel, pitch); }
int playSoundHook(void* system, void* sound, void* group, bool paused, void** channel) {
    return Sound::get().playSound(system, sound, group, paused, channel);
}
int systemUpdateHook(void* system) { return Sound::get().systemUpdate(system); }

void* resolveFmodSymbol(void* handle, const char* name) {
    if (handle) {
        if (void* sym = dlsym(handle, name)) return sym;
    }
    return dlsym(RTLD_DEFAULT, name);
}
}

Sound& Sound::get() {
    static auto* sound = new Sound;
    return *sound;
}

bool Sound::ensureInstalled(Host& host) {
    if (installedFlag.load(std::memory_order_acquire)) return true;
    const auto now = std::chrono::steady_clock::now();
    {
        std::scoped_lock lock(mutex);
        if (installed) return true;
        if (lastInstallAttempt != std::chrono::steady_clock::time_point{} &&
            now - lastInstallAttempt < std::chrono::seconds(1)) {
            return false;
        }
        lastInstallAttempt = now;
    }
    return install(host);
}

bool Sound::install(Host& host) {
    std::scoped_lock lock(mutex);
    if (installed) return true;
    void* fmod = dlopen("libfmod.so", RTLD_NOW | RTLD_NOLOAD);
    void* pitch = resolveFmodSymbol(fmod, "_ZN4FMOD14ChannelControl8setPitchEf");
    void* update = resolveFmodSymbol(fmod, "_ZN4FMOD6System6updateEv");
    void* getMaster = resolveFmodSymbol(fmod, "_ZN4FMOD6System21getMasterChannelGroupEPPNS_12ChannelGroupE");
    void* play = resolveFmodSymbol(fmod, "_ZN4FMOD6System9playSoundEPNS_5SoundEPNS_12ChannelGroupEbPPNS_7ChannelE");
    if (fmod) dlclose(fmod);
    if (!pitch) {
        log(ANDROID_LOG_WARN, "sound scaling pending: libfmod.so setPitch export not found yet");
        return false;
    }
    SetPitchFn pitchOriginal{};
    if (!host.install(pitch, reinterpret_cast<void*>(&setPitchHook), reinterpret_cast<void**>(&pitchOriginal)) || !pitchOriginal) {
        log(ANDROID_LOG_WARN, "sound scaling unavailable: setPitch hook failed");
        return false;
    }
    setPitchOriginal = pitchOriginal;

    bool masterActive = false;
    if (update && getMaster) {
        SystemUpdateFn updateOrig{};
        if (host.install(update, reinterpret_cast<void*>(&systemUpdateHook), reinterpret_cast<void**>(&updateOrig)) && updateOrig) {
            systemUpdateOriginal = updateOrig;
            getMasterGroupFn = reinterpret_cast<GetMasterGroupFn>(getMaster);
            masterActive = true;
        } else {
            log(ANDROID_LOG_WARN, "sound scaling: System::update hook failed, falling back to per-channel pitch");
        }
    }
    useMasterGroup.store(masterActive, std::memory_order_release);

    if (!masterActive && play) {
        PlaySoundFn playOriginal{};
        if (host.install(play, reinterpret_cast<void*>(&playSoundHook), reinterpret_cast<void**>(&playOriginal)) && playOriginal)
            playSoundOriginal = playOriginal;
        else log(ANDROID_LOG_WARN, "sound scaling: playSound hook failed, new sounds pick up the rate on their first pitch update");
    }

    installed = true;
    installedFlag.store(true, std::memory_order_release);
    log(ANDROID_LOG_INFO, "sound scaling hooks installed (masterGroup=%d playSound=%d)",
        masterActive ? 1 : 0, playSoundOriginal != nullptr ? 1 : 0);
    return true;
}

void Sound::forget() {
    std::scoped_lock lock(mutex);
    channels.clear();
    setPitchOriginal = nullptr;
    playSoundOriginal = nullptr;
    systemUpdateOriginal = nullptr;
    getMasterGroupFn = nullptr;
    masterGroup.store(nullptr, std::memory_order_release);
    useMasterGroup.store(false, std::memory_order_release);
    masterBasePitch = 1.0f;
    appliedMasterScale = 1.0f;
    appliedMasterGroup = nullptr;
    installed = false;
    installedFlag.store(false, std::memory_order_release);
    scale.store(1.0f, std::memory_order_release);
}

void Sound::setScale(float value) {
    if (!std::isfinite(value)) value = 1.0f;
    value = std::clamp(value, kMinScale, kMaxScale);
    if (std::fabs(value - 1.0f) < 0.01f) value = 1.0f;
    const auto previous = scale.load(std::memory_order_acquire);
    if (std::fabs(value - previous) < 0.005f) return;
    scale.store(value, std::memory_order_release);
    if (!useMasterGroup.load(std::memory_order_acquire)) applyFallback(value);
}

void Sound::applyFallback(float value) {
    std::scoped_lock lock(mutex);
    if (!setPitchOriginal) return;
    for (auto it = channels.begin(); it != channels.end();) {
        const auto result = setPitchOriginal(it->first, std::clamp(it->second * value, kMinPitch, kMaxPitch));
        if (result != 0) it = channels.erase(it);
        else ++it;
    }
}

int Sound::systemUpdate(void* system) {
    const auto updateOrig = systemUpdateOriginal;
    if (!updateOrig) return 0;
    if (system && getMasterGroupFn && setPitchOriginal) {
        void* group{};
        if (getMasterGroupFn(system, &group) == 0 && group) {
            masterGroup.store(group, std::memory_order_release);
            const auto desired = scale.load(std::memory_order_acquire);
            bool needApply = false;
            float targetPitch = 1.0f;
            {
                std::scoped_lock lock(mutex);
                if (group != appliedMasterGroup || std::fabs(desired - appliedMasterScale) >= 0.005f) {
                    appliedMasterGroup = group;
                    appliedMasterScale = desired;
                    targetPitch = std::clamp(masterBasePitch * desired, kMinPitch, kMaxPitch);
                    needApply = true;
                }
            }
            if (needApply) setPitchOriginal(group, targetPitch);
        }
    }
    return updateOrig(system);
}

int Sound::setPitch(void* channel, float pitch) {
    const auto value = scale.load(std::memory_order_acquire);
    const auto original = setPitchOriginal;
    if (!original) return 0;
    if (useMasterGroup.load(std::memory_order_acquire)) {
        if (channel && channel == masterGroup.load(std::memory_order_acquire) && std::isfinite(pitch)) {
            {
                std::scoped_lock lock(mutex);
                masterBasePitch = pitch;
                appliedMasterScale = value;
            }
            return original(channel, value == 1.0f ? pitch : std::clamp(pitch * value, kMinPitch, kMaxPitch));
        }
        return original(channel, pitch);
    }
    {
        std::scoped_lock lock(mutex);
        if (channel && std::isfinite(pitch)) {
            if (channels.size() >= kMaxTracked) channels.clear();
            channels[channel] = pitch;
        }
    }
    return original(channel, value == 1.0f || !std::isfinite(pitch) ? pitch : std::clamp(pitch * value, kMinPitch, kMaxPitch));
}

int Sound::playSound(void* system, void* sound, void* group, bool paused, void** channel) {
    const auto original = playSoundOriginal;
    if (!original) return 0;
    const auto result = original(system, sound, group, paused, channel);
    if (result != 0 || !channel || !*channel) return result;
    if (useMasterGroup.load(std::memory_order_acquire)) return result;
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
    if (pitchOriginal && value != 1.0f) pitchOriginal(*channel, std::clamp(value, kMinPitch, kMaxPitch));
    return result;
}
}
