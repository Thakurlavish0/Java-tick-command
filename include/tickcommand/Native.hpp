#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace tickcommand {
enum class Entry : std::size_t {
    MinecraftUpdate,
    MinecraftDestroy,
    WorldTick,
    ServerPlayerTick,
    SendCommand,
    CreatePacket,
    ClientMessage,
    ForEachPlayer,
    PlayerManagerTick,
    PlayerMovementRate,
    TimerReset,
    LocalPlayerTick,
    MovementFlagPool,
    GetVehicle,
    PlayerBob,
    PlayerBobPassenger,
    SendPlayerInput,
    ActorTickedPool,
    ItemUseDuration,
    TimerAdvance,
    InputFrame,
    RenderSetup,
    EnsureClientAnimation,
    RenderControllers,
    ParticleUpdate,
    HandHeightTick,
    LocalPlayerTurn,
    Count
};

inline constexpr std::array<std::string_view, static_cast<std::size_t>(Entry::Count)> EntryNames{
    "MinecraftUpdate", "MinecraftDestroy", "WorldTick", "ServerPlayerTick", "SendCommand", "CreatePacket",
    "ClientMessage", "ForEachPlayer", "PlayerManagerTick", "PlayerMovementRate", "TimerReset", "LocalPlayerTick",
    "MovementFlagPool", "GetVehicle", "PlayerBob", "PlayerBobPassenger", "SendPlayerInput", "ActorTickedPool",
    "ItemUseDuration", "TimerAdvance", "InputFrame", "RenderSetup", "EnsureClientAnimation", "RenderControllers",
    "ParticleUpdate", "HandHeightTick", "LocalPlayerTurn"
};

struct Targets {
    std::array<std::uintptr_t, static_cast<std::size_t>(Entry::Count)> entries{};
    const void* serverVtable{};
    const void* serverLevelVtable{};
    const void* clientVtable{};
    const void* systemsVtable{};
    const void* collectionVtable{};
    const void* movementFlagVtable{};
    const void* tickedFlagVtable{};
    const void* clientAnimationVtable{};
    std::uintptr_t movementCatchup{};
    template<class F> F get(Entry entry) const {
        return reinterpret_cast<F>(entries[static_cast<std::size_t>(entry)]);
    }
};

using MinecraftUpdateFn = bool (*)(void*);
using VoidFn = void (*)(void*);
using ParticleUpdateFn = void (*)(void*, float, bool);
using HandHeightTickFn = void (*)(void*, void*);
using FrameFn = void (*)(void*, float);
using SendCommandFn = void (*)(void*, void*);
using CreatePacketFn = std::shared_ptr<void> (*)(int);
using ClientMessageFn = void (*)(void*, const std::string&, const std::optional<std::string>&, bool);
class Player;
using PlayerVisitor = std::function<bool(Player&)>;
using ForEachPlayerFn = void (*)(void*, PlayerVisitor);
using PlayerManagerTickFn = void (*)(void*, const std::uint64_t&);
using MovementTickFn = void (*)(void*, void*);
using SingleTickFn = void (*)(void*, void*, void*);
using FlagPoolFn = void* (*)(void*, std::uint32_t);
using FlagPushFn = void* (*)(void*, const std::uint32_t*, bool, const void*);
using GetVehicleFn = void* (*)(void*);
using DispatchFn = void (*)(void*, void*, void*, std::shared_ptr<void>&);
struct NativeModelReference {
    const void* object;
    const void* control;
};
struct TurnDelta { float x, y; };
using TurnFn = void (*)(void*, TurnDelta*);
using RenderSetupFn = void* (*)(void*, void*, void*, const NativeModelReference*, float);
using RenderControllersFn = void (*)(void*, const NativeModelReference*, void*);

template<class T> T read(const void* object, std::size_t offset = 0) {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(value));
    return value;
}

template<class T> void write(void* object, std::size_t offset, const T& value) {
    std::memcpy(static_cast<std::byte*>(object) + offset, &value, sizeof(value));
}

template<class F> F method(const void* object, std::size_t slot) {
    if (!object) return nullptr;
    const auto table = read<const void* const*>(object);
    return table ? reinterpret_cast<F>(const_cast<void*>(table[slot])) : nullptr;
}

static_assert(sizeof(void*) == 8);
static_assert(sizeof(std::string) == 24);
static_assert(sizeof(std::optional<std::string>) == 32);
static_assert(sizeof(std::shared_ptr<void>) == 16);
static_assert(sizeof(NativeModelReference) == 16);
static_assert(offsetof(NativeModelReference, object) == 0);
static_assert(offsetof(NativeModelReference, control) == 8);
static_assert(sizeof(PlayerVisitor) == 48);
}
