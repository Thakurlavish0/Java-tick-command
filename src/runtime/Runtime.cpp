#include "Runtime.hpp"
#include "native/Sound.hpp"
#include "Log.hpp"
#include "native/Commands.hpp"
#include "native/Entity.hpp"
#include <tickcommand/Layout.hpp>
#include <algorithm>
#include <cmath>
#include <dlfcn.h>
#include <utility>

namespace tickcommand {
namespace {
thread_local bool updatingServer{};
thread_local bool updatingClient{};

struct Scope {
    bool& flag;
    bool previous;
    explicit Scope(bool& value) : flag(value), previous(value) { flag = true; }
    ~Scope() { flag = previous; }
};

bool minecraftUpdate(void* object) { return Runtime::get().update(object); }
void minecraftDestroy(void* object) { Runtime::get().destroy(object); }
void tickWorld(void* object) { Runtime::get().worldTick(object); }
void tickPlayer(void* object) { Runtime::get().playerTick(object); }
void tickLocalPlayer(void* object) { Runtime::get().localPlayerTick(object); }
void updateParticles(void* engine, float delta, bool flag) { Runtime::get().particleUpdate(engine, delta, flag); }
void tickHandHeight(void* handState, void* player) { Runtime::get().handHeightTick(handState, player); }
void tickMovement(void* systems, void* registry) { Runtime::get().movementCatchup(systems, registry); }
void tickMovementRate(void* system, void* registry) { Runtime::get().movementRateTick(system, registry); }
void timerAdvanceHook(void* timer, float delta) { Runtime::get().advanceTimer(timer, delta); }
void updateInputFrame(void* handler, float alpha) { Runtime::get().inputFrame(handler, alpha); }
void turnPlayer(void* player, TurnDelta* delta) { Runtime::get().turn(player, delta); }
void* prepareActorRender(void* animation, void* data, void* context, const NativeModelReference* model, float alpha) {
    return Runtime::get().renderSetup(animation, data, context, model, alpha);
}
void tickPlayerManager(void* object, const std::uint64_t& tick) { Runtime::get().playerManagerTick(object, tick); }
void sendPacket(void* sender, void* packet) { Runtime::get().sendCommand(sender, packet); }
void commandsDispatch(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    Runtime::get().availableCommands(dispatcher, identifier, callback, packet);
}
void correctionDispatch(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    Runtime::get().movementCorrection(dispatcher, identifier, callback, packet);
}
void movementDispatch(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    Runtime::get().movementUpdate(dispatcher, identifier, callback, packet);
}
void actorAddedDispatch(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    Runtime::get().actorAdded(dispatcher, identifier, callback, packet);
}

bool due(Clock::time_point now, Clock::time_point& previous) {
    if (previous == Clock::time_point{}) { previous = now; return true; }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - previous).count();
    if (elapsed < 50) return false;
    previous += std::chrono::milliseconds((elapsed / 50) * 50);
    return true;
}
}

Runtime& Runtime::get() {
    static auto* runtime = new Runtime;
    return *runtime;
}

bool Runtime::load() {
    std::scoped_lock lock(lifecycleMutex);
    if (loaded) return true;
    log(ANDROID_LOG_INFO, "TC-SPAWN-6 loading; borrowed render model ABI, frozen first-render initialization and gameplay clock");
    if (!image.locate()) { log(ANDROID_LOG_ERROR, "load failed: libminecraftpe.so or native unwind table unavailable"); return false; }
    if (!image.resolve(targets)) { log(ANDROID_LOG_ERROR, "load failed: native signatures or ABI guards rejected this Minecraft build"); return false; }
    if (!host.connect()) { log(ANDROID_LOG_ERROR, "load failed: preloader hook API unavailable"); return false; }
    loaded = true;
    return true;
}

bool Runtime::pin() {
    if (resident) return true;
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void*>(&minecraftUpdate), &info) || !info.dli_fname) return false;
    resident = dlopen(info.dli_fname, RTLD_NOW | RTLD_NODELETE);
    return resident != nullptr;
}

bool Runtime::installHooks() {
    if (installed) return true;
    if (!host.connect()) return false;
    const auto add = [&](Entry entry, void* replacement, void** original) {
        return host.install(reinterpret_cast<void*>(targets.entries[static_cast<std::size_t>(entry)]), replacement, original);
    };
    auto packet = targets.get<CreatePacketFn>(Entry::CreatePacket)(76);
    if (!packet) { log(ANDROID_LOG_ERROR, "hook setup: AvailableCommands packet factory failed"); return false; }
    auto* handler = read<void*>(packet.get(), layout::PacketHandler);
    const auto dispatch = method<DispatchFn>(handler, layout::DispatchSlot);
    if (!dispatch || !image.contains(reinterpret_cast<std::uintptr_t>(dispatch), 4, 5)) {
        log(ANDROID_LOG_ERROR, "hook setup: AvailableCommands dispatcher invalid"); return false;
    }
    auto correction = targets.get<CreatePacketFn>(Entry::CreatePacket)(161);
    auto* correctionHandler = correction ? read<void*>(correction.get(), layout::PacketHandler) : nullptr;
    const auto correct = method<DispatchFn>(correctionHandler, layout::DispatchSlot);
    if (!correct || correct == dispatch || !image.contains(reinterpret_cast<std::uintptr_t>(correct), 4, 5)) {
        log(ANDROID_LOG_ERROR, "hook setup: movement-correction dispatcher invalid"); return false;
    }
    auto movement = targets.get<CreatePacketFn>(Entry::CreatePacket)(19);
    auto* moveHandler = movement ? read<void*>(movement.get(), layout::PacketHandler) : nullptr;
    const auto move = method<DispatchFn>(moveHandler, layout::DispatchSlot);
    if (!move || move == dispatch || move == correct || !image.contains(reinterpret_cast<std::uintptr_t>(move), 4, 5)) {
        log(ANDROID_LOG_ERROR, "hook setup: MovePlayer dispatcher invalid"); return false;
    }
    auto actor = targets.get<CreatePacketFn>(Entry::CreatePacket)(13);
    auto* actorHandler = actor ? read<void*>(actor.get(), layout::PacketHandler) : nullptr;
    const auto added = method<DispatchFn>(actorHandler, layout::DispatchSlot);
    if (!added || added == dispatch || added == correct || added == move ||
        !image.contains(reinterpret_cast<std::uintptr_t>(added), 4, 5)) {
        log(ANDROID_LOG_ERROR, "hook setup: AddActor dispatcher invalid"); return false;
    }
    const bool complete =
        add(Entry::MinecraftUpdate, reinterpret_cast<void*>(&minecraftUpdate), reinterpret_cast<void**>(&updateOriginal)) &&
        add(Entry::MinecraftDestroy, reinterpret_cast<void*>(&minecraftDestroy), reinterpret_cast<void**>(&destroyOriginal)) &&
        add(Entry::WorldTick, reinterpret_cast<void*>(&tickWorld), reinterpret_cast<void**>(&worldTickOriginal)) &&
        add(Entry::ServerPlayerTick, reinterpret_cast<void*>(&tickPlayer), reinterpret_cast<void**>(&playerTickOriginal)) &&
        add(Entry::LocalPlayerTick, reinterpret_cast<void*>(&tickLocalPlayer), reinterpret_cast<void**>(&localTickOriginal)) &&
        host.install(reinterpret_cast<void*>(targets.movementCatchup), reinterpret_cast<void*>(&tickMovement), reinterpret_cast<void**>(&catchupOriginal)) &&
        add(Entry::PlayerMovementRate, reinterpret_cast<void*>(&tickMovementRate), reinterpret_cast<void**>(&rateOriginal)) &&
        add(Entry::TimerAdvance, reinterpret_cast<void*>(&timerAdvanceHook), reinterpret_cast<void**>(&timerOriginal)) &&
        add(Entry::InputFrame, reinterpret_cast<void*>(&updateInputFrame), reinterpret_cast<void**>(&inputFrameOriginal)) &&
        add(Entry::RenderSetup, reinterpret_cast<void*>(&prepareActorRender), reinterpret_cast<void**>(&renderSetupOriginal)) &&
        add(Entry::PlayerManagerTick, reinterpret_cast<void*>(&tickPlayerManager), reinterpret_cast<void**>(&managerOriginal)) &&
        add(Entry::SendCommand, reinterpret_cast<void*>(&sendPacket), reinterpret_cast<void**>(&sendOriginal)) &&
        host.install(reinterpret_cast<void*>(dispatch), reinterpret_cast<void*>(&commandsDispatch), reinterpret_cast<void**>(&dispatchOriginal)) &&
        host.install(reinterpret_cast<void*>(correct), reinterpret_cast<void*>(&correctionDispatch), reinterpret_cast<void**>(&correctionOriginal)) &&
        host.install(reinterpret_cast<void*>(move), reinterpret_cast<void*>(&movementDispatch), reinterpret_cast<void**>(&moveOriginal)) &&
        host.install(reinterpret_cast<void*>(added), reinterpret_cast<void*>(&actorAddedDispatch), reinterpret_cast<void**>(&actorAddedOriginal));
    if (!complete) {
        host.removeAll();
        Sound::get().forget();
        return false;
    }
    Sound::get().install(host);
    if (const auto particles = targets.entries[static_cast<std::size_t>(Entry::ParticleUpdate)]; particles) {
        if (add(Entry::ParticleUpdate, reinterpret_cast<void*>(&updateParticles), reinterpret_cast<void**>(&particleOriginal)))
            log(ANDROID_LOG_INFO, "particle time scaling hook installed address=%p", reinterpret_cast<void*>(particles));
        else log(ANDROID_LOG_WARN, "particle time scaling unavailable: hook install failed");
    }
    if (const auto handHeight = targets.entries[static_cast<std::size_t>(Entry::HandHeightTick)]; handHeight) {
        if (add(Entry::HandHeightTick, reinterpret_cast<void*>(&tickHandHeight), reinterpret_cast<void**>(&handHeightOriginal)))
            log(ANDROID_LOG_INFO, "holding animation scaling hook installed address=%p", reinterpret_cast<void*>(handHeight));
        else log(ANDROID_LOG_WARN, "holding animation scaling unavailable: hook install failed");
    }
    if (const auto turnTarget = targets.entries[static_cast<std::size_t>(Entry::LocalPlayerTurn)]; turnTarget) {
        if (add(Entry::LocalPlayerTurn, reinterpret_cast<void*>(&turnPlayer), reinterpret_cast<void**>(&turnOriginal)))
            log(ANDROID_LOG_INFO, "camera scaling hook installed address=%p", reinterpret_cast<void*>(turnTarget));
        else log(ANDROID_LOG_WARN, "camera scaling unavailable: hook install failed");
    }
    installed = true;
    log(ANDROID_LOG_INFO, "TC-SPAWN-6 hooks installed; native render model arguments stay caller-owned; logs use tag TickCommand");
    return true;
}

bool Runtime::enable() {
    if (!load()) return false;
    std::scoped_lock lock(lifecycleMutex);
    if (active.load(std::memory_order_acquire)) return true;
    if (!pin() || !installHooks()) { log(ANDROID_LOG_ERROR, "enable failed: residency or hook installation failed"); return false; }
    epoch.fetch_add(1, std::memory_order_acq_rel);
    active.store(true, std::memory_order_release);
    log(ANDROID_LOG_INFO, "enabled epoch=%llu", static_cast<unsigned long long>(epoch.load()));
    return true;
}

bool Runtime::disable() {
    std::scoped_lock lock(lifecycleMutex);
    active.store(false, std::memory_order_release);
    renderLevel.store(nullptr, std::memory_order_release);
    setPace(1.0f, 1.0f);
    epoch.fetch_add(1, std::memory_order_acq_rel);
    log(ANDROID_LOG_INFO, "disabled; native hooks passive, timers restore on owning update");
    {
        std::scoped_lock queueLock(queueMutex);
        requests.clear();
    }
    {
        std::scoped_lock stateLock(stateMutex);
        published = {};
    }
    return true;
}

bool Runtime::unload() { return disable(); }

bool Runtime::isServer(void* minecraft) const {
    return serverInstance(minecraft) != nullptr;
}

bool Runtime::isClient(void* minecraft) const {
    return clientInstance(minecraft) != nullptr;
}

void* Runtime::callbackOwner(void* minecraft, const void* primaryVtable) const {
    const auto callbacks = read<void*>(minecraft, layout::MinecraftCallbacks);
    if (!callbacks) return nullptr;
    const auto table = read<const std::uintptr_t*>(callbacks);
    const auto address = reinterpret_cast<std::uintptr_t>(table);
    if (address < 16 || !image.contains(address - 16, 16, 4)) return nullptr;
    const auto adjustment = read<std::ptrdiff_t>(table - 2);
    if (adjustment > 0 || adjustment < -0x10000) return nullptr;
    auto* owner = static_cast<std::byte*>(callbacks) + adjustment;
    return read<const void*>(owner) == primaryVtable ? owner : nullptr;
}

void* Runtime::serverInstance(void* minecraft) const {
    auto* owner = callbackOwner(minecraft, targets.serverVtable);
    return owner && read<void*>(owner, layout::ServerMinecraft) == minecraft ? owner : nullptr;
}

void* Runtime::clientInstance(void* minecraft) const {
    auto* instance = callbackOwner(minecraft, targets.clientVtable);
    return instance && read<void*>(instance, layout::ClientMinecraft) == minecraft ? instance : nullptr;
}

void* Runtime::level(void* minecraft) const {
    const auto session = read<void*>(minecraft, layout::MinecraftSession);
    if (!session) return nullptr;
    const auto valid = read<const std::uint8_t*>(session, layout::SessionValidity);
    return valid && *valid ? read<void*>(session, layout::SessionLevel) : nullptr;
}

void* Runtime::localPlayer(void* instance) const {
    const auto get = method<void* (*)(void*)>(instance, layout::LocalPlayerSlot);
    return get ? get(instance) : nullptr;
}

void Runtime::restoreServer() {
    log(ANDROID_LOG_INFO, "server unbind mc=%p level=%p restore_rate=%.3f restore_wake=%lld",
        server.minecraft, server.level, server.savedRate, static_cast<long long>(server.savedWake));
    if (server.timer) {
        write(server.timer, layout::TimerRate, server.savedRate);
        targets.get<VoidFn>(Entry::TimerReset)(server.timer);
    }
    if (server.owner) write(server.owner, layout::ServerWakeInterval, server.savedWake);
    server = {};
    controller.reset(0);
    publish();
}

void Runtime::publish() {
    std::scoped_lock lock(stateMutex);
    published = active.load(std::memory_order_acquire) ? controller.state() : State{};
}

State Runtime::snapshot() {
    std::scoped_lock lock(stateMutex);
    return published;
}

void Runtime::feedback(Feedback value) {
    std::scoped_lock lock(messageMutex);
    if (messages.size() == 128) messages.pop_front();
    messages.emplace_back(std::move(value));
}

void Runtime::feedback(std::vector<Feedback> values) {
    for (auto& value : values) feedback(std::move(value));
}

void Runtime::flushMessages(void* instance) {
    if (!instance || !localPlayer(instance)) return;
    const auto gui = read<void*>(instance, layout::ClientGui);
    if (!gui) return;
    const auto valid = read<const std::uint8_t*>(gui, layout::GuiValidity);
    if (!valid || !*valid) return;
    std::deque<Feedback> pending;
    {
        std::scoped_lock lock(messageMutex);
        pending.swap(messages);
    }
    const auto show = targets.get<ClientMessageFn>(Entry::ClientMessage);
    const std::optional<std::string> filtered;
    for (const auto& value : pending) {
        const auto text = std::string(value.success ? "\xc2\xa7" "7" : "\xc2\xa7" "c") + value.message;
        show(gui, text, filtered, false);
    }
}

void Runtime::processCommands() {
    std::deque<Request> pending;
    {
        std::scoped_lock lock(queueMutex);
        pending.swap(requests);
    }
    const auto generation = controller.state().generation;
    for (const auto& request : pending) {
        if (!active.load(std::memory_order_acquire)) break;
        if (request.generation != generation) continue;
        const auto before = controller.state();
        feedback(controller.execute(request.command));
        const auto after = controller.state();
        log(ANDROID_LOG_INFO, "command operation=%u generation=%llu rate=%.3f frozen=%d steps=%llu sprint=%d remaining=%llu",
            static_cast<unsigned>(request.command.operation), static_cast<unsigned long long>(generation), after.rate,
            after.frozen, static_cast<unsigned long long>(after.steps), after.sprinting,
            static_cast<unsigned long long>(after.sprintRemaining));
        server.diagnostics.report = {};
        if (before.rate != after.rate || before.frozen != after.frozen || before.sprinting != after.sprinting ||
            before.steps != after.steps) {
            server.playerTimes.clear();
            server.stepPhase = 0;
        }
    }
    publish();
}

void* Runtime::systemsFor(void* currentLevel) const {
    const auto getSystems = method<void* (*)(void*)>(currentLevel, layout::EntitySystemsSlot);
    if (!getSystems || !image.contains(reinterpret_cast<std::uintptr_t>(getSystems), 4, 5)) return nullptr;
    auto* systems = getSystems(currentLevel);
    if (!systems || read<const void*>(systems) != targets.systemsVtable) return nullptr;
    if (reinterpret_cast<std::uintptr_t>(method<MovementTickFn>(systems, layout::MovementCatchupSlot)) !=
        targets.movementCatchup) return nullptr;
    return systems;
}

void* Runtime::findSystem(void* systems, std::string_view expected, Entry entry) const {
    if (!systems) return nullptr;
    auto* collection = read<void*>(systems, layout::EntitySystemsCollection);
    if (!collection || read<const void*>(collection) != targets.collectionVtable) return nullptr;
    const auto largest = method<std::uint64_t (*)(void*)>(collection, layout::LargestSystemIndexSlot);
    const auto getInfo = method<const std::string* (*)(void*, std::uint32_t)>(collection, layout::SystemInfoSlot);
    const auto getObject = method<void* (*)(void*, std::uint32_t)>(collection, layout::SystemObjectSlot);
    if (!largest || !getInfo || !getObject ||
        !image.contains(reinterpret_cast<std::uintptr_t>(largest), 4, 5) ||
        !image.contains(reinterpret_cast<std::uintptr_t>(getInfo), 4, 5) ||
        !image.contains(reinterpret_cast<std::uintptr_t>(getObject), 4, 5)) return nullptr;
    const auto last = largest(collection);
    if (last >= 16384) return nullptr;
    void* result{};
    for (std::uint32_t index = 0; index <= last; ++index) {
        const auto* name = getInfo(collection, index);
        if (!name || std::string_view(*name) != expected) continue;
        auto* system = getObject(collection, index);
        const auto invoke = method<MovementTickFn>(system, layout::SystemInvokeSlot);
        const auto tick = method<MovementTickFn>(system, layout::SystemTickSlot);
        const auto single = method<SingleTickFn>(system, layout::SystemSingleTickSlot);
        if (reinterpret_cast<std::uintptr_t>(invoke) !=
            targets.entries[static_cast<std::size_t>(entry)] || !tick || !single ||
            !image.contains(reinterpret_cast<std::uintptr_t>(tick), 4, 5) ||
            !image.contains(reinterpret_cast<std::uintptr_t>(single), 4, 5) || result) return nullptr;
        result = system;
    }
    return result;
}

bool Runtime::bindMovement(void* currentLevel, void*& registry, void*& movementRate) {
    movementRate = findSystem(systemsFor(currentLevel), "PlayerMovementRateSystem", Entry::PlayerMovementRate);
    if (!movementRate) return false;
    targets.get<ForEachPlayerFn>(Entry::ForEachPlayer)(currentLevel, [&](Player& player) {
        auto* actor = std::addressof(player);
        if (read<void*>(actor, layout::ActorLevel) != currentLevel) return true;
        auto* candidate = read<void*>(actor, layout::ActorRegistry);
        if (!candidate || read<void*>(actor, layout::ActorEnTTRegistry) !=
            static_cast<std::byte*>(candidate) + layout::EntityRegistryData) return true;
        registry = candidate;
        return false;
    });
    return registry != nullptr;
}

bool Runtime::bindClientMovement() {
    if (!client.player || read<void*>(client.player, layout::ActorLevel) != client.level) return false;
    auto* registry = read<void*>(client.player, layout::ActorRegistry);
    if (!registry || read<void*>(client.player, layout::ActorEnTTRegistry) !=
        static_cast<std::byte*>(registry) + layout::EntityRegistryData) return false;
    auto* systems = systemsFor(client.level);
    auto* bob = findSystem(systems, "PlayerTickBobSystem", Entry::PlayerBob);
    auto* passenger = findSystem(systems, "PlayerTickBobPassengerSystem", Entry::PlayerBobPassenger);
    auto* input = findSystem(systems, "SendPlayerInputPacketSystem", Entry::SendPlayerInput);
    auto* itemUse = findSystem(systems, "ItemUseTickDurationSystem", Entry::ItemUseDuration);
    if (!systems || !bob || !passenger || !input || !itemUse) {
        log(ANDROID_LOG_ERROR, "client movement bind rejected level=%p player=%p systems=%p bob=%p passenger_bob=%p input=%p item_use=%p",
            client.level, client.player, systems, bob, passenger, input, itemUse);
        return false;
    }
    client.registry = registry;
    client.systems = systems;
    client.bob = bob;
    client.bobPassenger = passenger;
    client.sendInput = input;
    client.itemUse = itemUse;
    log(ANDROID_LOG_INFO, "client movement bound level=%p player=%p registry=%p systems=%p bob=%p passenger_bob=%p input=%p item_use=%p",
        client.level, client.player, registry, systems, bob, passenger, input, itemUse);
    return true;
}

bool Runtime::markActor(void* actor, void* pool, bool movement) {
    if (!actor || read<void*>(actor, layout::ActorLevel) != client.level ||
        read<void*>(actor, layout::ActorRegistry) != client.registry ||
        read<void*>(actor, layout::ActorEnTTRegistry) !=
            static_cast<std::byte*>(client.registry) + layout::EntityRegistryData) return false;
    const auto entity = read<std::uint32_t>(actor, layout::ActorEntity);
    if (!containsEntity(pool, entity)) {
        const auto push = method<FlagPushFn>(pool, layout::StoragePushSlot);
        if (!push || !image.contains(reinterpret_cast<std::uintptr_t>(push), 4, 5)) return false;
        push(pool, &entity, false, nullptr);
    }
    const bool marked = containsEntity(pool, entity);
    if (marked && movement) ++client.diagnostics.marked;
    return marked;
}

void Runtime::maintainLocalMovement() {
    auto* instance = clientInstance(client.minecraft);
    if (!instance || localPlayer(instance) != client.player) { client.movementReady = false; return; }
    const auto* loading = component(client.player, entityHash("LoadingStateComponent"), layout::LoadingStateSize);
    const auto* dimension = component(client.player, entityHash("DimensionStateComponent"), layout::DimensionStateSize);
    if (!loading || read<int>(loading) != 0x10 || !dimension || read<int>(dimension) != 0) return;
    auto* pool = targets.get<FlagPoolFn>(Entry::MovementFlagPool)(
        static_cast<std::byte*>(client.registry) + layout::EntityRegistryData,
        entityHash("ActorMovementTickNeededComponent"));
    auto* ticked = targets.get<FlagPoolFn>(Entry::ActorTickedPool)(
        static_cast<std::byte*>(client.registry) + layout::EntityRegistryData, entityHash("ActorTickedComponent"));
    if (!pool || read<const void*>(pool) != targets.movementFlagVtable ||
        !ticked || read<const void*>(ticked) != targets.tickedFlagVtable || !markActor(client.player, pool, true)) {
        client.movementReady = false;
        log(ANDROID_LOG_ERROR, "client movement flag failed player=%p pool=%p; binding will be retried", client.player, pool);
        return;
    }
    std::array<void*, 16> visited{};
    std::size_t count{};
    auto* actor = client.player;
    while (count < visited.size()) {
        visited[count++] = actor;
        actor = targets.get<GetVehicleFn>(Entry::GetVehicle)(actor);
        if (!actor || std::find(visited.begin(), visited.begin() + count, actor) != visited.begin() + count) break;
        if (!markActor(actor, pool, true)) break;
    }
    for (auto index = count; index > 0; --index) {
        auto* current = visited[index - 1];
        const auto slot = index < count ? layout::ActorPassengerTickSlot : layout::ActorNormalTickSlot;
        const auto tick = method<VoidFn>(current, slot);
        if (!tick || !image.contains(reinterpret_cast<std::uintptr_t>(tick), 4, 5)) {
            client.movementReady = false;
            log(ANDROID_LOG_ERROR, "client player callback rejected actor=%p slot=%zu", current, slot);
            return;
        }
        tick(current);
        if (localPlayer(instance) != client.player) { client.movementReady = false; return; }
        if (!markActor(current, ticked, false)) {
            client.movementReady = false;
            log(ANDROID_LOG_ERROR, "client ActorTicked flag insertion failed actor=%p", current);
            return;
        }
    }
    tickItemUse(client.player, client.registry, client.itemUse, client.diagnostics);
    movementCatchup(client.systems, client.registry);
    if (localPlayer(instance) != client.player) { client.movementReady = false; return; }
    auto* context = static_cast<std::byte*>(client.player) + layout::ActorContext;
    method<SingleTickFn>(client.bob, layout::SystemSingleTickSlot)(client.bob, client.registry, context);
    method<SingleTickFn>(client.bobPassenger, layout::SystemSingleTickSlot)(client.bobPassenger, client.registry, context);
    ++client.diagnostics.bob;
    method<SingleTickFn>(client.sendInput, layout::SystemSingleTickSlot)(client.sendInput, client.registry, context);
    ++client.diagnostics.input;
}

void Runtime::maintainPlayers(void* currentLevel, bool onServer) {
    auto& diagnostics = onServer ? server.diagnostics : client.diagnostics;
    ++diagnostics.maintenance;
    if (onServer) {
        const auto tick = method<MovementTickFn>(server.movementRate, layout::SystemTickSlot);
        if (tick && server.registry) tick(server.movementRate, server.registry);
    }
    const auto getTick = method<const std::uint64_t* (*)(void*)>(currentLevel, layout::CurrentTickSlot);
    if (!getTick) return;
    const auto currentTick = getTick(currentLevel);
    if (!currentTick) return;
    const auto manager = read<void*>(currentLevel, layout::LevelPlayerManager);
    if (manager) {
        if (onServer) server.lastManager = Clock::now();
        managerOriginal(manager, *currentTick);
        ++diagnostics.manager;
    }
    if (onServer) maintainServerPlayers();
    else if (client.movementReady) maintainLocalMovement();
}

void Runtime::tickItemUse(void* player, void* registry, void* system, Diagnostics& diagnostics) {
    if (!player || !registry || !system || read<void*>(player, layout::ActorRegistry) != registry) return;
    if (component(player, entityHash("ItemInUseTicksDuringMovementComponent"), 0)) return;
    if (!component(player, entityHash("ActorTickNeededComponent"), 0)) {
        auto* item = component(player, entityHash("ItemInUseComponent"), layout::ItemInUseSize);
        if (item) {
            const auto remaining = read<int>(item, layout::ItemInUseDuration);
            if (remaining > 0) {
                write(item, layout::ItemInUseDuration, remaining - 1);
                ++diagnostics.itemFallback;
            }
        }
        return;
    }
    method<SingleTickFn>(system, layout::SystemSingleTickSlot)(
        system, registry, static_cast<std::byte*>(player) + layout::ActorContext);
    ++diagnostics.itemUse;
}

void Runtime::maintainServerPlayers() {
    targets.get<ForEachPlayerFn>(Entry::ForEachPlayer)(server.level, [&](Player& player) {
        auto* actor = std::addressof(player);
        if (read<void*>(actor, layout::ActorLevel) != server.level ||
            read<void*>(actor, layout::ActorRegistry) != server.registry) return true;
        const auto vehicle = targets.get<GetVehicleFn>(Entry::GetVehicle)(actor);
        const auto tick = method<VoidFn>(actor, vehicle ? layout::ActorPassengerTickSlot : layout::ActorNormalTickSlot);
        if (tick && image.contains(reinterpret_cast<std::uintptr_t>(tick), 4, 5)) tick(actor);
        tickItemUse(actor, server.registry, server.itemUse, server.diagnostics);
        return true;
    });
}

bool Runtime::update(void* minecraft) {
    if (isServer(minecraft)) {
        Scope scope(updatingServer);
        auto* currentLevel = level(minecraft);
        const auto currentSession = read<void*>(minecraft, layout::MinecraftSession);
        const auto currentEpoch = epoch.load(std::memory_order_acquire);
        const bool enabled = active.load(std::memory_order_acquire) && !commandCollision.load(std::memory_order_acquire);
        if (server.minecraft && (!enabled || server.minecraft != minecraft || server.session != currentSession ||
            server.level != currentLevel || server.epoch != currentEpoch)) restoreServer();
        if (!enabled || !currentLevel || read<const void*>(currentLevel) != targets.serverLevelVtable)
            return updateOriginal(minecraft);
        if (!server.minecraft) {
            auto* timer = read<void*>(minecraft, layout::MinecraftSimTimer);
            auto* owner = serverInstance(minecraft);
            if (!timer || !owner) return updateOriginal(minecraft);
            const auto savedRate = read<float>(timer, layout::TimerRate);
            const auto savedWake = read<std::int64_t>(owner, layout::ServerWakeInterval);
            if (!std::isfinite(savedRate) || savedRate <= 0 || savedRate > 10000 || savedWake < 0 || savedWake > 1000000)
                return updateOriginal(minecraft);
            void* registry{};
            void* movementRate{};
            auto* itemUse = findSystem(systemsFor(currentLevel), "ItemUseTickDurationSystem", Entry::ItemUseDuration);
            if (!bindMovement(currentLevel, registry, movementRate) || !itemUse) {
                const auto now = Clock::now();
                if (server.diagnostics.bindAttempt == Clock::time_point{} ||
                    now - server.diagnostics.bindAttempt >= std::chrono::seconds(5)) {
                    server.diagnostics.bindAttempt = now;
                    log(ANDROID_LOG_WARN, "server movement bind pending mc=%p level=%p systems=%p registry=%p rate_system=%p",
                        minecraft, currentLevel, systemsFor(currentLevel), registry, movementRate);
                }
                return updateOriginal(minecraft);
            }
            server.minecraft = minecraft;
            server.session = currentSession;
            server.level = currentLevel;
            server.owner = owner;
            server.timer = timer;
            server.savedRate = savedRate;
            server.savedWake = savedWake;
            server.epoch = currentEpoch;
            server.registry = registry;
            server.movementRate = movementRate;
            server.itemUse = itemUse;
            controller.reset(++nextGeneration);
            log(ANDROID_LOG_INFO, "server bound generation=%llu mc=%p level=%p timer=%p registry=%p rate_system=%p saved_rate=%.3f wake=%lld",
                static_cast<unsigned long long>(nextGeneration), minecraft, currentLevel, timer, registry, movementRate,
                savedRate, static_cast<long long>(savedWake));
            publish();
        }
        ++server.diagnostics.updates;
        processCommands();
        auto state = controller.state();
        const auto desiredRate = controller.serverRate();
        if (read<float>(server.timer, layout::TimerRate) != desiredRate) {
            write(server.timer, layout::TimerRate, desiredRate);
            targets.get<VoidFn>(Entry::TimerReset)(server.timer);
            write(server.timer, layout::TimerTicks, 0);
        }
        const auto wake = state.sprinting ? std::int64_t{0} :
            std::min(server.savedWake, static_cast<std::int64_t>(std::max(1.0, 1000000.0 / desiredRate)));
        write(server.owner, layout::ServerWakeInterval, wake);
        const bool paused = read<float>(server.timer, layout::TimerStepping) >= 0;
        if (!paused && state.sprinting) {
            write(server.timer, layout::TimerTicks, 1);
            write(server.timer, layout::TimerAlpha, 0.0f);
            write(server.timer, layout::TimerPassedTime, 0.0f);
            write(server.timer, layout::TimerOverflow, 0.0f);
        }
        const auto result = updateOriginal(minecraft);
        publish();
        report(true);
        return result;
    }
    if (isClient(minecraft)) {
        Scope scope(updatingClient);
        auto* instance = clientInstance(minecraft);
        auto* currentLevel = level(minecraft);
        const auto state = snapshot();
        auto* player = localPlayer(instance);
        const bool local = active.load(std::memory_order_acquire) && state.available && currentLevel && player;
        if (client.minecraft && (!local || client.minecraft != minecraft || client.level != currentLevel ||
            client.player != player || client.generation != state.generation)) {
            renderLevel.store(nullptr, std::memory_order_release);
            log(ANDROID_LOG_INFO, "client unbind mc=%p level=%p player=%p", client.minecraft, client.level, client.player);
            client = {};
        }
        if (local && !client.minecraft) {
            client.minecraft = minecraft;
            client.level = currentLevel;
            client.generation = state.generation;
            client.observedWorldTicks = state.worldTicks;
            client.player = player;
            client.timer = read<void*>(minecraft, layout::MinecraftSimTimer);
            if (client.timer) {
                client.nativeAlpha = read<float>(client.timer, layout::TimerAlpha);
                client.phase = client.nativeAlpha;
            }
            authInputPackets.store(0, std::memory_order_relaxed);
            movePackets.store(0, std::memory_order_relaxed);
            corrections.store(0, std::memory_order_relaxed);
            receivedMoves.store(0, std::memory_order_relaxed);
            receivedTeleports.store(0, std::memory_order_relaxed);
            spawnPackets.store(0, std::memory_order_relaxed);
            handledSpawns.store(0, std::memory_order_relaxed);
            renderBootstraps.store(0, std::memory_order_relaxed);
            readyBootstraps.store(0, std::memory_order_relaxed);
            bootstrapMessages.store(0, std::memory_order_relaxed);
            renderGeneration.store(state.generation, std::memory_order_release);
            renderLevel.store(currentLevel, std::memory_order_release);
            log(ANDROID_LOG_INFO, "client bound generation=%llu mc=%p level=%p player=%p timer=%p",
                static_cast<unsigned long long>(state.generation), minecraft, currentLevel, player,
                read<void*>(minecraft, layout::MinecraftSimTimer));
        }
        if (local) {
            ++client.diagnostics.updates;
            const auto now = Clock::now();
            if (!client.movementReady && (client.diagnostics.bindAttempt == Clock::time_point{} ||
                now - client.diagnostics.bindAttempt >= std::chrono::seconds(5))) {
                const bool first = client.diagnostics.bindAttempt == Clock::time_point{};
                client.diagnostics.bindAttempt = now;
                client.movementReady = bindClientMovement();
                if (!client.movementReady && first)
                    feedback({"Client movement bindings are unavailable; see the TickCommand Android logs.", false, 0});
            }
        }
        const auto result = updateOriginal(minecraft);
        flushMessages(instance);
        if (local) report(false);
        return result;
    }
    return updateOriginal(minecraft);
}

void Runtime::worldTick(void* currentLevel) {
    if (!active.load(std::memory_order_acquire)) { worldTickOriginal(currentLevel); return; }
    if (updatingServer && currentLevel == server.level) {
        if (!controller.worldRuns()) {
            server.stepPhase = 0;
            ++server.diagnostics.skipped;
            maintainPlayers(currentLevel, true);
            return;
        }
        const auto state = controller.state();
        if (state.frozen && state.steps && state.rate < 20.0f) {
            server.stepPhase += state.rate;
            if (server.stepPhase + 0.000001 < 20.0) {
                ++server.diagnostics.skipped;
                maintainPlayers(currentLevel, true);
                return;
            }
            server.stepPhase = std::max(0.0, server.stepPhase - 20.0);
        } else server.stepPhase = 0;
        const auto begin = Clock::now();
        worldTickOriginal(currentLevel);
        ++server.diagnostics.world;
        const auto duration = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
        feedback(controller.completedTick(duration));
        publish();
        return;
    }
    if (updatingClient && currentLevel == client.level) {
        const auto state = snapshot();
        if (state.available && client.movementReady && !state.sprinting && state.frozen) {
            if (client.observedWorldTicks == state.worldTicks) {
                ++client.diagnostics.skipped;
                maintainPlayers(currentLevel, false);
                return;
            }
        }
        client.observedWorldTicks = state.worldTicks;
        ++client.diagnostics.world;
    }
    worldTickOriginal(currentLevel);
}

void Runtime::playerTick(void* player) {
    if (active.load(std::memory_order_acquire) && updatingServer &&
        read<void*>(player, layout::ActorLevel) == server.level) {
        const auto state = controller.state();
        if (controller.serverRate() > 20 || state.sprinting) {
            if (!due(Clock::now(), server.playerTimes[player])) { ++server.diagnostics.normalSkipped; return; }
            if (server.playerTimes.size() > 2048) server.playerTimes.clear();
        }
    }
    if (updatingServer && server.minecraft && read<void*>(player, layout::ActorLevel) == server.level)
        ++server.diagnostics.normal;
    playerTickOriginal(player);
}

void Runtime::setPace(float soundScale, float particles) {
    Sound::get().ensureInstalled(host);
    Sound::get().setScale(soundScale);
    if (!std::isfinite(particles)) particles = 1.0f;
    particleScale.store(std::clamp(particles, 0.0f, 5.0f), std::memory_order_release);
    if (!std::isfinite(soundScale)) soundScale = 1.0f;
    handScale.store(std::clamp(soundScale, 0.05f, 5.0f), std::memory_order_release);
}

void Runtime::handHeightTick(void* handState, void* player) {
    const auto original = handHeightOriginal;
    if (!original) return;
    const auto pace = handScale.load(std::memory_order_acquire);
    if (!handState || !player || !active.load(std::memory_order_acquire) ||
        player != client.player || !std::isfinite(pace) || std::abs(pace - 1.0f) < 0.001f) {
        client.lastHandTick = Clock::time_point{};
        original(handState, player);
        return;
    }
    const auto now = Clock::now();
    double dt = 0.05;
    if (client.lastHandTick != Clock::time_point{}) {
        dt = std::chrono::duration<double>(now - client.lastHandTick).count();
    }
    client.lastHandTick = now;
    dt = std::clamp(dt, 0.001, pace < 1.0f ? 1.5 : 0.25);
    const double factor = std::clamp(dt * 20.0 * static_cast<double>(pace), 0.01, 8.0);
    if (std::abs(factor - 1.0) <= 0.02) {
        original(handState, player);
        return;
    }
    const auto runSubStep = [&](double sub) {
        const float oldMain = read<float>(handState, layout::HandMainHeight);
        const float oldOff = read<float>(handState, layout::HandOffHeight);
        const float step = static_cast<float>(0.4 * sub);
        const bool guardMain = std::isfinite(oldMain) && oldMain >= 0.1f && (oldMain - step) >= 0.1f;
        const bool guardOff = std::isfinite(oldOff) && oldOff >= 0.1f && (oldOff - step) >= 0.1f;
        const float tempMain = guardMain ? std::max(oldMain, 0.6f) : oldMain;
        const float tempOff = guardOff ? std::max(oldOff, 0.6f) : oldOff;
        if (guardMain) write(handState, layout::HandMainHeight, tempMain);
        if (guardOff) write(handState, layout::HandOffHeight, tempOff);
        original(handState, player);
        const float afterMain = read<float>(handState, layout::HandMainHeight);
        const float afterOff = read<float>(handState, layout::HandOffHeight);
        const auto computeScaled = [&](float orig, float temp, float after) {
            if (!std::isfinite(orig) || !std::isfinite(after)) return after;
            if (after < temp - 1e-6f) return std::max(0.0f, orig - step);
            if (after > temp + 1e-6f) return std::min(1.0f, orig + step);
            return orig;
        };
        write(handState, layout::HandMainOldHeight, oldMain);
        write(handState, layout::HandMainHeight, computeScaled(oldMain, tempMain, afterMain));
        write(handState, layout::HandOffOldHeight, oldOff);
        write(handState, layout::HandOffHeight, computeScaled(oldOff, tempOff, afterOff));
    };
    if (factor < 1.0) {
        runSubStep(factor);
        return;
    }
    const float startMain = read<float>(handState, layout::HandMainHeight);
    const float startOff = read<float>(handState, layout::HandOffHeight);
    const int whole = static_cast<int>(std::floor(factor));
    const double frac = factor - static_cast<double>(whole);
    bool mainReversed = false, offReversed = false;
    int mainDir = 0, offDir = 0;
    const auto trackDir = [](float before, float after, int& dir, bool& reversed) {
        const int d = (after > before + 1e-6f) ? 1 : (after < before - 1e-6f ? -1 : 0);
        if (d != 0) {
            if (dir != 0 && d != dir) reversed = true;
            dir = d;
        }
    };
    for (int i = 0; i < whole; ++i) {
        const float bM = read<float>(handState, layout::HandMainHeight);
        const float bO = read<float>(handState, layout::HandOffHeight);
        original(handState, player);
        trackDir(bM, read<float>(handState, layout::HandMainHeight), mainDir, mainReversed);
        trackDir(bO, read<float>(handState, layout::HandOffHeight), offDir, offReversed);
    }
    if (frac > 0.01) {
        const float bM = read<float>(handState, layout::HandMainHeight);
        const float bO = read<float>(handState, layout::HandOffHeight);
        runSubStep(frac);
        trackDir(bM, read<float>(handState, layout::HandMainHeight), mainDir, mainReversed);
        trackDir(bO, read<float>(handState, layout::HandOffHeight), offDir, offReversed);
    }
    if (!mainReversed && std::isfinite(startMain)) write(handState, layout::HandMainOldHeight, startMain);
    if (!offReversed && std::isfinite(startOff)) write(handState, layout::HandOffOldHeight, startOff);
}

void Runtime::particleUpdate(void* engine, float delta, bool flag) {
    const auto original = particleOriginal;
    if (!original) return;
    const auto scale = particleScale.load(std::memory_order_acquire);
    if (!flag && scale <= 0.0001f) {
        original(engine, 0.0f, true);
        return;
    }
    if (engine && !flag && scale != 1.0f &&
        read<std::uint8_t>(engine, layout::ParticleHasLastTime) != 0) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto prev = read<std::int64_t>(engine, layout::ParticleLastTime);
        const auto elapsed = now - prev;
        if (elapsed > 0 && elapsed < 2000000000LL) {
            const auto scaled = static_cast<std::int64_t>(static_cast<double>(elapsed) * static_cast<double>(scale));
            write<std::int64_t>(engine, layout::ParticleLastTime, now - scaled);
        }
    }
    original(engine, scale != 1.0f && std::isfinite(delta) ? delta * scale : delta, flag);
}

void Runtime::localPlayerTick(void* player) {
    if (updatingClient && player == client.player) ++client.diagnostics.normal;
    localTickOriginal(player);
}

void Runtime::movementCatchup(void* systems, void* registry) {
    if (updatingServer && registry == server.registry) ++server.diagnostics.catchup;
    if (updatingClient && registry == client.registry) ++client.diagnostics.catchup;
    catchupOriginal(systems, registry);
}

void Runtime::movementRateTick(void* system, void* registry) {
    if (updatingServer && system == server.movementRate) ++server.diagnostics.rate;
    rateOriginal(system, registry);
}

void Runtime::advanceTimer(void* timer, float delta) {
    timerOriginal(timer, delta);
    if (timer != client.timer || !client.minecraft) return;
    const auto alpha = read<float>(timer, layout::TimerAlpha);
    const auto ticks = read<int>(timer, layout::TimerTicks);
    const auto nativeRate = read<float>(timer, layout::TimerRate);
    const auto stepping = read<float>(timer, layout::TimerStepping);
    const auto previous = std::isfinite(client.nativeAlpha) ? client.nativeAlpha : alpha;
    const auto elapsed = std::clamp(static_cast<double>(ticks) + alpha - previous, 0.0, 20.0);
    client.nativeAlpha = alpha;
    if (!std::isfinite(alpha) || !std::isfinite(nativeRate) || nativeRate <= 0 ||
        !active.load(std::memory_order_acquire)) { client.slowClock = false; setPace(1.0f, 1.0f); return; }
    const auto state = snapshot();
    if (!state.available || state.generation != client.generation || !client.movementReady || stepping >= 0) {
        client.slowClock = false;
        client.phase = alpha;
        client.inputHandler = nullptr;
        setPace(1.0f, 1.0f);
        return;
    }
    client.inputClock += elapsed * 20.0 / nativeRate;
    const auto rate = state.frozen || state.sprinting ? 20.0f : std::min(20.0f, state.rate);
    {
        const auto pace = state.frozen ? 1.0f :
            (state.sprinting ? std::max(2.0f, state.rate / nativeRate) : state.rate / nativeRate);
        setPace(pace, state.frozen ? 0.0f : pace);
    }
    ++client.diagnostics.timerFrames;
    if (rate >= nativeRate) {
        client.slowClock = false;
        client.phase = alpha;
        client.clockRate = rate;
        client.inputHandler = nullptr;
        client.diagnostics.gameplayTicks += static_cast<std::uint64_t>(std::max(0, ticks));
        return;
    }
    if (!client.slowClock) client.phase = std::clamp(static_cast<double>(alpha) - elapsed, 0.0, 1.0) * rate / nativeRate;
    if (!client.slowClock || client.clockRate != rate)
        log(ANDROID_LOG_INFO, "client clock rate=%.3f native_rate=%.3f phase=%.5f frozen=%d", rate, nativeRate, client.phase, state.frozen);
    client.slowClock = true;
    client.clockRate = rate;
    client.phase += elapsed * rate / nativeRate;
    const auto dueTicks = static_cast<int>(std::floor(client.phase + 0.0000001));
    client.phase = std::clamp(client.phase - dueTicks, 0.0, 0.9999999);
    write(timer, layout::TimerTicks, dueTicks);
    write(timer, layout::TimerAlpha, static_cast<float>(client.phase));
    client.diagnostics.gameplayTicks += static_cast<std::uint64_t>(dueTicks);
}

void Runtime::inputFrame(void* handler, float alpha) {
    if (active.load(std::memory_order_acquire) && client.slowClock && client.minecraft &&
        read<void*>(handler, layout::InputClient) == clientInstance(client.minecraft)) {
        if (client.inputHandler == handler) {
            const auto elapsed = std::clamp(client.inputClock - client.lastInputClock, 0.0, 3.0);
            const auto previous = read<float>(handler, layout::InputSmoothTime);
            const auto tick = read<int>(handler, layout::InputTickCount);
            const auto adjusted = previous + static_cast<float>(elapsed) - static_cast<float>(tick);
            if (std::isfinite(adjusted)) alpha = adjusted;
        }
        client.inputHandler = handler;
        client.lastInputClock = client.inputClock;
        ++client.diagnostics.lookFrames;
    }
    inputFrameOriginal(handler, alpha);
}

void Runtime::turn(void* player, TurnDelta* delta) {
    const auto original = turnOriginal;
    if (!original) return;
    const auto scale = std::min(1.0f, handScale.load(std::memory_order_acquire));
    if (!delta || !active.load(std::memory_order_acquire) || player != client.player || scale >= 0.999f) {
        original(player, delta);
        return;
    }
    TurnDelta scaled{delta->x * scale, delta->y * scale};
    original(player, &scaled);
}

void Runtime::playerManagerTick(void* manager, const std::uint64_t& tick) {
    if (active.load(std::memory_order_acquire) && updatingServer && server.level &&
        manager == read<void*>(server.level, layout::LevelPlayerManager)) {
        const auto state = controller.state();
        if ((controller.serverRate() > 20 || state.sprinting) && !due(Clock::now(), server.lastManager)) return;
    }
    if (updatingServer && server.level && manager == read<void*>(server.level, layout::LevelPlayerManager))
        ++server.diagnostics.manager;
    if (updatingClient && client.level && manager == read<void*>(client.level, layout::LevelPlayerManager))
        ++client.diagnostics.manager;
    managerOriginal(manager, tick);
}

void Runtime::sendCommand(void* sender, void* packet) {
    if (active.load(std::memory_order_acquire) && !commandCollision.load(std::memory_order_acquire) && packet) {
        const auto getId = method<int (*)(const void*)>(packet, layout::PacketIdSlot);
        const auto id = getId ? getId(packet) : -1;
        if (id == 144) authInputPackets.fetch_add(1, std::memory_order_relaxed);
        if (id == 19) movePackets.fetch_add(1, std::memory_order_relaxed);
        if (id == 77) {
            const auto& text = *reinterpret_cast<const std::string*>(static_cast<const std::byte*>(packet) + layout::PacketPayload);
            const auto parsed = parseCommand(text);
            if (parsed.recognized) {
                if (!parsed.valid) feedback({parsed.error, false, 0});
                else {
                    const auto state = snapshot();
                    if (!state.available) feedback({"/tick only works in a local world hosted on this device.", false, 0});
                    else {
                        std::scoped_lock lock(queueMutex);
                        if (requests.size() < 128) {
                            requests.push_back({parsed.command, state.generation});
                            log(ANDROID_LOG_INFO, "command queued operation=%u generation=%llu",
                                static_cast<unsigned>(parsed.command.operation), static_cast<unsigned long long>(state.generation));
                        }
                        else feedback({"Too many pending tick commands.", false, 0});
                    }
                }
                return;
            }
        }
    }
    sendOriginal(sender, packet);
}

void Runtime::availableCommands(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    const auto getId = packet ? method<int (*)(const void*)>(packet.get(), layout::PacketIdSlot) : nullptr;
    if (active.load(std::memory_order_acquire) && getId && getId(packet.get()) == 76) {
        try {
            const auto result = injectCommands(packet.get());
            log(ANDROID_LOG_INFO, "AvailableCommands injection result=%u", static_cast<unsigned>(result));
            commandCollision.store(result == CommandInjection::Existing, std::memory_order_release);
            if (result == CommandInjection::Existing) feedback({"Another command already owns /tick; Tick Command is inactive in this session.", false, 0});
        } catch (...) {
            log(ANDROID_LOG_ERROR, "AvailableCommands injection threw an exception");
            feedback({"Tick command suggestions could not be added.", false, 0});
        }
    }
    dispatchOriginal(dispatcher, identifier, callback, packet);
}

void Runtime::movementCorrection(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    if (active.load(std::memory_order_acquire) && packet) corrections.fetch_add(1, std::memory_order_relaxed);
    correctionOriginal(dispatcher, identifier, callback, packet);
}

void Runtime::movementUpdate(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    if (active.load(std::memory_order_acquire) && packet) {
        receivedMoves.fetch_add(1, std::memory_order_relaxed);
        if (read<std::uint8_t>(packet.get(), layout::MovePlayerMode) == 2)
            receivedTeleports.fetch_add(1, std::memory_order_relaxed);
    }
    moveOriginal(dispatcher, identifier, callback, packet);
}

void Runtime::actorAdded(void* dispatcher, void* identifier, void* callback, std::shared_ptr<void>& packet) {
    const auto observed = active.load(std::memory_order_acquire) && packet &&
        renderLevel.load(std::memory_order_acquire) != nullptr;
    actorAddedOriginal(dispatcher, identifier, callback, packet);
    if (!observed || !packet) return;
    spawnPackets.fetch_add(1, std::memory_order_relaxed);
    if (read<std::uint8_t>(packet.get(), layout::PacketHandled))
        handledSpawns.fetch_add(1, std::memory_order_relaxed);
}

void* Runtime::renderSetup(void* animation, void* data, void* context, const NativeModelReference* model, float alpha) {
    auto* params = renderSetupOriginal(animation, data, context, model, alpha);
    if (!params || !model || !data || !active.load(std::memory_order_acquire)) return params;
    const auto state = snapshot();
    if (!state.available || !state.frozen || state.sprinting ||
        state.generation != renderGeneration.load(std::memory_order_acquire)) return params;
    const auto* modelObject = read<NativeModelReference>(model).object;
    if (!modelObject || read<const void*>(animation) != targets.clientAnimationVtable) return params;
    auto* boundLevel = renderLevel.load(std::memory_order_acquire);
    auto* actor = read<void*>(data);
    if (!actor || !boundLevel || read<void*>(actor, layout::ActorLevel) != boundLevel ||
        read<std::uint32_t>(actor, layout::ActorTickCount) != 0) return params;
    const auto controllerCount = [&] {
        const auto begin = read<std::uintptr_t>(animation, layout::AnimationRenderControllers);
        const auto end = read<std::uintptr_t>(animation, layout::AnimationRenderControllersEnd);
        if (!begin || end < begin || (end - begin) % layout::RenderControllerSize ||
            (end - begin) / layout::RenderControllerSize > 65536) return std::size_t{};
        return static_cast<std::size_t>((end - begin) / layout::RenderControllerSize);
    };
    const bool initialized = read<std::uint8_t>(animation, layout::AnimationInitialized) != 0;
    const auto before = controllerCount();
    if (initialized && read<const void*>(animation, layout::AnimationLastModel) == modelObject && before) return params;
    renderBootstraps.fetch_add(1, std::memory_order_relaxed);
    targets.get<VoidFn>(Entry::EnsureClientAnimation)(animation);
    const bool initializedAfter = read<std::uint8_t>(animation, layout::AnimationInitialized) != 0;
    const bool modelReady = initializedAfter && read<const void*>(animation, layout::AnimationLastModel) == modelObject;
    if (modelReady) targets.get<RenderControllersFn>(Entry::RenderControllers)(animation, model, params);
    const auto after = controllerCount();
    if (modelReady && after) readyBootstraps.fetch_add(1, std::memory_order_relaxed);
    if (bootstrapMessages.fetch_add(1, std::memory_order_relaxed) < 32) {
        const auto* vector = read<const void*>(actor, layout::ActorState);
        const auto position = vector ? read<std::array<float, 9>>(vector) : std::array<float, 9>{};
        log(modelReady && after ? ANDROID_LOG_INFO : ANDROID_LOG_WARN,
            "frozen spawn render entity=%08x actor=%p initialized=%d->%d controllers=%zu->%zu model_ready=%d age=%u world_total=%llu pos=(%.4f,%.4f,%.4f) velocity=(%.4f,%.4f,%.4f)",
            read<std::uint32_t>(actor, layout::ActorEntity), actor, initialized, initializedAfter, before, after, modelReady,
            read<std::uint32_t>(actor, layout::ActorTickCount), static_cast<unsigned long long>(state.worldTicks),
            position[0], position[1], position[2], position[6], position[7], position[8]);
    }
    return params;
}

void Runtime::reportPlayer(void* player, const char* side) {
    if (!player) return;
    const auto* vector = read<const void*>(player, layout::ActorState);
    const auto position = vector ? read<std::array<float, 9>>(vector) : std::array<float, 9>{};
    auto* movement = component(player, entityHash("ServerPlayerMovementComponent"), layout::MovementComponentSize);
    auto* loading = component(player, entityHash("LoadingStateComponent"), layout::LoadingStateSize);
    auto* dimension = component(player, entityHash("DimensionStateComponent"), layout::DimensionStateSize);
    auto* input = component(player, entityHash("MoveInputComponent"), layout::MoveInputSize);
    auto* itemUse = component(player, entityHash("ItemInUseComponent"), layout::ItemInUseSize);
    log(ANDROID_LOG_INFO, "%s player=%p entity=%08x pos=(%.4f,%.4f,%.4f) previous=(%.4f,%.4f,%.4f) velocity=(%.4f,%.4f,%.4f) loading=%d dimension=%d movement_flag=%d ticked=%d input_flags=%04x credits=%lld queued=%lld item_remaining=%d item_movement=%d",
        side, player, read<std::uint32_t>(player, layout::ActorEntity), position[0], position[1], position[2],
        position[3], position[4], position[5], position[6], position[7], position[8],
        loading ? read<int>(loading) : -1, dimension ? read<int>(dimension) : -1,
        component(player, entityHash("ActorMovementTickNeededComponent"), 0) != nullptr,
        component(player, entityHash("ActorTickedComponent"), 0) != nullptr,
        input ? static_cast<unsigned>(read<std::uint16_t>(input, layout::MoveInputFlags)) : 0,
        movement ? static_cast<long long>(read<std::uint64_t>(movement, layout::MovementCredits)) : -1,
        movement ? static_cast<long long>(read<std::uint64_t>(movement, layout::MovementQueueSize)) : -1,
        itemUse ? read<int>(itemUse, layout::ItemInUseDuration) : -1,
        component(player, entityHash("ItemInUseTicksDuringMovementComponent"), 0) != nullptr);
}

void Runtime::report(bool onServer) {
    auto& diagnostics = onServer ? server.diagnostics : client.diagnostics;
    const auto now = Clock::now();
    if (diagnostics.report == Clock::time_point{}) { diagnostics.report = now; return; }
    const auto seconds = std::chrono::duration<double>(now - diagnostics.report).count();
    if (seconds < 1.0) return;
    const auto state = onServer ? controller.state() : snapshot();
    auto* minecraft = onServer ? server.minecraft : client.minecraft;
    auto* timer = minecraft ? read<void*>(minecraft, layout::MinecraftSimTimer) : nullptr;
    log(ANDROID_LOG_INFO, "%s window=%.3fs generation=%llu rate=%.3f frozen=%d steps=%llu sprint=%d world_total=%llu timer_rate=%.3f timer_ticks=%d alpha=%.4f stepping=%.3f updates=%llu world=%llu skipped=%llu maintenance=%llu manager=%llu rate_calls=%llu catchup=%llu normal=%llu normal_skipped=%llu marked=%llu bob=%llu input_service=%llu item_service=%llu item_fallback=%llu timer_frames=%llu gameplay_ticks=%llu look_frames=%llu ready=%d",
        onServer ? "server" : "client", seconds, static_cast<unsigned long long>(state.generation), state.rate,
        state.frozen, static_cast<unsigned long long>(state.steps), state.sprinting,
        static_cast<unsigned long long>(state.worldTicks), timer ? read<float>(timer, layout::TimerRate) : -1.0,
        timer ? read<int>(timer, layout::TimerTicks) : -1, timer ? read<float>(timer, layout::TimerAlpha) : -1.0,
        timer ? read<float>(timer, layout::TimerStepping) : -1.0,
        static_cast<unsigned long long>(diagnostics.updates), static_cast<unsigned long long>(diagnostics.world),
        static_cast<unsigned long long>(diagnostics.skipped), static_cast<unsigned long long>(diagnostics.maintenance),
        static_cast<unsigned long long>(diagnostics.manager), static_cast<unsigned long long>(diagnostics.rate),
        static_cast<unsigned long long>(diagnostics.catchup), static_cast<unsigned long long>(diagnostics.normal),
        static_cast<unsigned long long>(diagnostics.normalSkipped), static_cast<unsigned long long>(diagnostics.marked),
        static_cast<unsigned long long>(diagnostics.bob), static_cast<unsigned long long>(diagnostics.input),
        static_cast<unsigned long long>(diagnostics.itemUse), static_cast<unsigned long long>(diagnostics.itemFallback),
        static_cast<unsigned long long>(diagnostics.timerFrames),
        static_cast<unsigned long long>(diagnostics.gameplayTicks), static_cast<unsigned long long>(diagnostics.lookFrames),
        onServer || client.movementReady);
    if (onServer) {
        auto* session = read<void*>(minecraft, layout::MinecraftSession);
        auto* network = session ? read<void*>(session, layout::SessionServerNetwork) : nullptr;
        const auto* networkValid = network ? read<const std::uint8_t*>(network, layout::NetworkLevelValidity) : nullptr;
        log(ANDROID_LOG_INFO, "server catchup_gates token=%d network=%p network_valid=%d selector=%p wake_us=%lld item_system=%p",
            session ? read<std::uint8_t>(session, layout::SessionTokenEngaged) : 0, network,
            networkValid ? *networkValid : -1, read<void*>(minecraft, layout::MinecraftCatchupSelector),
            static_cast<long long>(read<std::int64_t>(server.owner, layout::ServerWakeInterval)), server.itemUse);
        targets.get<ForEachPlayerFn>(Entry::ForEachPlayer)(server.level, [&](Player& player) {
            auto* actor = std::addressof(player);
            if (read<void*>(actor, layout::ActorLevel) != server.level) return true;
            reportPlayer(actor, "server");
            return false;
        });
    } else {
        log(ANDROID_LOG_INFO, "client clocks gameplay_rate=%.3f slow=%d native_alpha=%.5f render_alpha=%.5f accumulator=%.5f input_clock=%.5f item_system=%p",
            client.clockRate, client.slowClock, client.nativeAlpha, client.phase,
            timer ? read<float>(timer, layout::TimerPassedTime) : -1.0, client.inputClock, client.itemUse);
        const auto input = authInputPackets.exchange(0, std::memory_order_relaxed);
        const auto moves = movePackets.exchange(0, std::memory_order_relaxed);
        const auto corrected = corrections.exchange(0, std::memory_order_relaxed);
        const auto incoming = receivedMoves.exchange(0, std::memory_order_relaxed);
        const auto teleports = receivedTeleports.exchange(0, std::memory_order_relaxed);
        const auto spawns = spawnPackets.exchange(0, std::memory_order_relaxed);
        const auto handled = handledSpawns.exchange(0, std::memory_order_relaxed);
        const auto bootstraps = renderBootstraps.exchange(0, std::memory_order_relaxed);
        const auto ready = readyBootstraps.exchange(0, std::memory_order_relaxed);
        log(ANDROID_LOG_INFO, "client spawn_service add_actor=%llu handled=%llu render_bootstrap=%llu render_ready=%llu",
            static_cast<unsigned long long>(spawns), static_cast<unsigned long long>(handled),
            static_cast<unsigned long long>(bootstraps), static_cast<unsigned long long>(ready));
        log(ANDROID_LOG_INFO, "client packets auth_input=%llu move_player_out=%llu corrections=%llu move_player_in=%llu teleports=%llu auth_per_second=%.2f",
            static_cast<unsigned long long>(input), static_cast<unsigned long long>(moves),
            static_cast<unsigned long long>(corrected), static_cast<unsigned long long>(incoming),
            static_cast<unsigned long long>(teleports), input / seconds);
        auto* instance = client.minecraft ? clientInstance(client.minecraft) : nullptr;
        if (instance && localPlayer(instance) == client.player) reportPlayer(client.player, "client");
        if (diagnostics.maintenance && !diagnostics.normal)
            log(ANDROID_LOG_WARN, "client movement maintenance ran but LocalPlayer::normalTick was not reached");
        if (diagnostics.input && !input && !moves)
            log(ANDROID_LOG_WARN, "client input service ran but no player input packet was observed");
    }
    const auto bindAttempt = diagnostics.bindAttempt;
    diagnostics = {};
    diagnostics.report = now;
    diagnostics.bindAttempt = bindAttempt;
}

void Runtime::destroy(void* minecraft) {
    if (minecraft == server.minecraft) {
        log(ANDROID_LOG_INFO, "server Minecraft destroyed mc=%p level=%p", minecraft, server.level);
        server = {};
        controller.reset(0);
        publish();
    }
    if (minecraft == client.minecraft) {
        renderLevel.store(nullptr, std::memory_order_release);
        setPace(1.0f, 1.0f);
        log(ANDROID_LOG_INFO, "client Minecraft destroyed mc=%p level=%p", minecraft, client.level);
        client = {};
    }
    destroyOriginal(minecraft);
}
}
