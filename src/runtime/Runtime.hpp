#pragma once

#include "Host.hpp"
#include "native/Image.hpp"
#include "tick/Controller.hpp"
#include <atomic>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace tickcommand {
class Runtime {
public:
    static Runtime& get();
    bool load();
    bool enable();
    bool disable();
    bool unload();
    bool update(void*);
    void destroy(void*);
    void worldTick(void*);
    void playerTick(void*);
    void localPlayerTick(void*);
    void particleUpdate(void*, float, bool);
    void handHeightTick(void*, void*);
    void setPace(float soundScale, float particleScale);
    void movementCatchup(void*, void*);
    void movementRateTick(void*, void*);
    void advanceTimer(void*, float);
    void inputFrame(void*, float);
    void turn(void*, TurnDelta*);
    void playerManagerTick(void*, const std::uint64_t&);
    void sendCommand(void*, void*);
    void availableCommands(void*, void*, void*, std::shared_ptr<void>&);
    void movementCorrection(void*, void*, void*, std::shared_ptr<void>&);
    void movementUpdate(void*, void*, void*, std::shared_ptr<void>&);
    void actorAdded(void*, void*, void*, std::shared_ptr<void>&);
    void* renderSetup(void*, void*, void*, const NativeModelReference*, float);
private:
    struct Diagnostics {
        Clock::time_point report{}, bindAttempt{};
        std::uint64_t updates{}, world{}, skipped{}, maintenance{}, manager{}, rate{}, catchup{}, normal{},
            marked{}, bob{}, input{}, itemUse{}, itemFallback{}, timerFrames{}, gameplayTicks{}, lookFrames{}, normalSkipped{};
    };
    struct Server {
        void* minecraft{};
        void* session{};
        void* level{};
        void* owner{};
        void* timer{};
        float savedRate{20};
        std::int64_t savedWake{};
        std::uint64_t epoch{};
        void* registry{};
        void* movementRate{};
        void* itemUse{};
        double stepPhase{};
        Clock::time_point lastManager{};
        std::unordered_map<void*, Clock::time_point> playerTimes;
        Diagnostics diagnostics;
    };
    struct Client {
        void* minecraft{};
        void* level{};
        std::uint64_t generation{}, observedWorldTicks{};
        void* player{};
        void* registry{};
        void* systems{};
        void* bob{};
        void* bobPassenger{};
        void* sendInput{};
        void* itemUse{};
        void* timer{};
        float nativeAlpha{};
        float clockRate{20};
        double phase{}, inputClock{}, lastInputClock{};
        void* inputHandler{};
        bool slowClock{};
        bool movementReady{};
        Clock::time_point lastHandTick{};
        Diagnostics diagnostics;
    };
    struct Request { Command command; std::uint64_t generation; };
    void* level(void*) const;
    void restoreServer();
    void publish();
    State snapshot();
    void processCommands();
    void feedback(std::vector<Feedback>);
    void feedback(Feedback);
    void flushMessages(void*);
    void maintainPlayers(void*, bool);
    bool bindMovement(void*, void*&, void*&);
    bool bindClientMovement();
    void* systemsFor(void*) const;
    void* findSystem(void*, std::string_view, Entry) const;
    bool markActor(void*, void*, bool);
    void maintainLocalMovement();
    void maintainServerPlayers();
    void tickItemUse(void*, void*, void*, Diagnostics&);
    void report(bool);
    void reportPlayer(void*, const char*);
    void* localPlayer(void*) const;
    bool isServer(void*) const;
    bool isClient(void*) const;
    void* callbackOwner(void*, const void*) const;
    void* serverInstance(void*) const;
    void* clientInstance(void*) const;
    bool installHooks();
    bool pin();
    std::mutex lifecycleMutex;
    std::mutex stateMutex;
    std::mutex queueMutex;
    std::mutex messageMutex;
    std::atomic<bool> active{};
    std::atomic<float> particleScale{1.0f};
    std::atomic<float> handScale{1.0f};
    std::atomic<bool> commandCollision{};
    std::atomic<std::uint64_t> epoch{1};
    std::atomic<std::uint64_t> authInputPackets{}, movePackets{}, corrections{};
    std::atomic<std::uint64_t> receivedMoves{}, receivedTeleports{};
    std::atomic<void*> renderLevel{};
    std::atomic<std::uint64_t> renderGeneration{};
    std::atomic<std::uint64_t> spawnPackets{}, handledSpawns{}, renderBootstraps{}, readyBootstraps{}, bootstrapMessages{};
    std::uint64_t nextGeneration{};
    State published;
    std::deque<Request> requests;
    std::deque<Feedback> messages;
    Image image;
    Host host;
    Targets targets;
    Controller controller;
    Server server;
    Client client;
    bool loaded{}, installed{};
    void* resident{};
    MinecraftUpdateFn updateOriginal{};
    VoidFn destroyOriginal{};
    VoidFn worldTickOriginal{};
    VoidFn playerTickOriginal{};
    VoidFn localTickOriginal{};
    MovementTickFn catchupOriginal{};
    MovementTickFn rateOriginal{};
    ParticleUpdateFn particleOriginal{};
    HandHeightTickFn handHeightOriginal{};
    FrameFn timerOriginal{};
    FrameFn inputFrameOriginal{};
    TurnFn turnOriginal{};
    RenderSetupFn renderSetupOriginal{};
    PlayerManagerTickFn managerOriginal{};
    SendCommandFn sendOriginal{};
    DispatchFn dispatchOriginal{};
    DispatchFn correctionOriginal{};
    DispatchFn moveOriginal{};
    DispatchFn actorAddedOriginal{};
};
}
