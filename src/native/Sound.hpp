#pragma once

#include "runtime/Host.hpp"
#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace tickcommand {
// Scales FMOD audio playback speed/pitch with the tick rate so sounds slow down and speed up with the world.
// Primary path hooks FMOD::System::update + FMOD::ChannelControl::setPitch and scales the Master ChannelGroup
// pitch on FMOD's own update thread, covering 100% of active, looping, streamed, and fire-and-forget sounds
// without double-scaling. Falls back to per-channel setPitch/playSound if System::update or
// getMasterChannelGroup is unavailable, and lazily retries hooking if libfmod.so loads after mod init.
class Sound {
public:
    static Sound& get();
    bool install(Host&);
    bool ensureInstalled(Host&);
    void setScale(float);
    void forget();
    int setPitch(void*, float);
    int playSound(void*, void*, void*, bool, void**);
    int systemUpdate(void*);
private:
    using SetPitchFn = int (*)(void*, float);
    using PlaySoundFn = int (*)(void*, void*, void*, bool, void**);
    using SystemUpdateFn = int (*)(void*);
    using GetMasterGroupFn = int (*)(void*, void**);
    void applyFallback(float);
    std::mutex mutex;
    std::unordered_map<void*, float> channels;
    std::atomic<float> scale{1.0f};
    std::atomic<bool> installedFlag{};
    std::atomic<bool> useMasterGroup{};
    std::atomic<void*> masterGroup{};
    float masterBasePitch{1.0f};
    float appliedMasterScale{1.0f};
    void* appliedMasterGroup{};
    std::chrono::steady_clock::time_point lastInstallAttempt{};
    SetPitchFn setPitchOriginal{};
    PlaySoundFn playSoundOriginal{};
    SystemUpdateFn systemUpdateOriginal{};
    GetMasterGroupFn getMasterGroupFn{};
    bool installed{};
};
}
