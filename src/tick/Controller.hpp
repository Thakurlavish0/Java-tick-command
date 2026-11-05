#pragma once

#include "Command.hpp"
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tickcommand {
using Clock = std::chrono::steady_clock;
struct State {
    bool available{};
    bool frozen{};
    bool sprinting{};
    float rate{20};
    std::uint32_t steps{};
    std::uint32_t sprintRemaining{};
    std::uint64_t generation{};
    std::uint64_t worldTicks{};
};
struct Feedback {
    std::string message;
    bool success{true};
    int result{1};
};

class Controller {
public:
    State state() const;
    void reset(std::uint64_t);
    std::vector<Feedback> execute(const Command&);
    std::vector<Feedback> completedTick(double milliseconds);
    bool worldRuns() const;
    float serverRate() const;
private:
    std::vector<Feedback> query() const;
    Feedback finishSprint();
    State current;
    std::array<double, 100> durations{};
    std::size_t cursor{}, samples{};
    std::uint32_t sprintCompleted{};
    double sprintMilliseconds{};
    bool restoreFrozen{};
    Clock::time_point sprintStart{};
};
}
