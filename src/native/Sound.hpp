#pragma once

#include "runtime/Host.hpp"
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace tickcommand {
// Scales FMOD channel pitch with the tick rate so sounds slow down and speed up with the world.
// Hooks FMOD::ChannelControl::setPitch and FMOD::System::playSound, which Minecraft imports from libfmod.so
// by name, so no build-specific signature is needed. Everything here is best effort: when libfmod.so or the
// hooks are unavailable the mod keeps working without sound scaling.
class Sound {
public:
    static Sound& get();
    bool install(Host&);
    void setScale(float);
    void forget();
    int setPitch(void*, float);
    int playSound(void*, void*, void*, bool, void**);
private:
    using SetPitchFn = int (*)(void*, float);
    using PlaySoundFn = int (*)(void*, void*, void*, bool, void**);
    void apply(float);
    std::mutex mutex;
    std::unordered_map<void*, float> channels;
    std::atomic<float> scale{1.0f};
    SetPitchFn setPitchOriginal{};
    PlaySoundFn playSoundOriginal{};
    bool installed{};
};
}
