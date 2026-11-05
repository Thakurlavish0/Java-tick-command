#include "Controller.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <numeric>
#include <sstream>

namespace tickcommand {
namespace {
std::string decimal(double value, int precision = 2) {
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}
}

State Controller::state() const { return current; }
bool Controller::worldRuns() const { return current.sprinting || !current.frozen || current.steps; }
float Controller::serverRate() const {
    if (current.sprinting || (current.frozen && !current.steps)) return 20.0f;
    return current.frozen ? std::max(20.0f, current.rate) : current.rate;
}

void Controller::reset(std::uint64_t generation) {
    current = {};
    current.available = generation != 0;
    current.generation = generation;
    durations.fill(0);
    cursor = samples = sprintCompleted = 0;
    sprintMilliseconds = 0;
    restoreFrozen = false;
    sprintStart = {};
}

std::vector<Feedback> Controller::query() const {
    const auto count = static_cast<std::ptrdiff_t>(samples);
    const auto average = samples ? std::accumulate(durations.begin(), durations.begin() + count, 0.0) / samples : 0;
    const auto target = 1000.0 / current.rate;
    std::string status;
    if (current.sprinting) status = "The game is sprinting (" + std::to_string(current.sprintRemaining) + " ticks remaining).";
    else if (current.frozen && current.steps) status = "The game is stepping (" + std::to_string(current.steps) + " ticks remaining).";
    else if (current.frozen) status = "The game is frozen.";
    else if (samples && average > target) status = "The game is running, but cannot keep up with the target tick rate.";
    else status = "The game is running normally.";
    std::vector<Feedback> output{{std::move(status), true, static_cast<int>(current.rate)}};
    output.push_back({"Target: " + decimal(current.rate) + " TPS (" + decimal(target) +
        " ms/tick). Average: " + decimal(average) + " ms/tick.", true, static_cast<int>(current.rate)});
    if (samples) {
        auto sorted = durations;
        std::sort(sorted.begin(), sorted.begin() + count);
        const auto percentile = [&](double value) {
            const auto index = std::min(samples - 1, static_cast<std::size_t>(std::ceil(samples * value)) - 1);
            return decimal(sorted[index]);
        };
        output.push_back({"Tick times (" + std::to_string(samples) + " samples): p50 " + percentile(0.50) +
            " ms, p95 " + percentile(0.95) + " ms, p99 " + percentile(0.99) + " ms.", true, static_cast<int>(current.rate)});
    } else output.push_back({"Tick timings are available after the first world tick.", true, static_cast<int>(current.rate)});
    return output;
}

Feedback Controller::finishSprint() {
    const auto elapsed = std::chrono::duration<double>(Clock::now() - sprintStart).count();
    const auto tps = elapsed > 0 ? sprintCompleted / elapsed : 0;
    const auto mspt = sprintCompleted ? sprintMilliseconds / sprintCompleted : 0;
    current.sprinting = false;
    current.sprintRemaining = 0;
    current.frozen = restoreFrozen;
    current.steps = 0;
    return {"Sprint completed: " + std::to_string(sprintCompleted) + " ticks, " + decimal(tps) +
        " TPS, " + decimal(mspt) + " ms/tick.", true, 1};
}

std::vector<Feedback> Controller::execute(const Command& command) {
    if (command.operation == Operation::Query) return query();
    std::vector<Feedback> output;
    switch (command.operation) {
        case Operation::Rate:
            current.rate = command.rate;
            output.push_back({"Tick rate set to " + decimal(current.rate) + " TPS.", true, static_cast<int>(current.rate)});
            break;
        case Operation::Freeze:
        case Operation::Unfreeze:
            if (current.sprinting) output.push_back(finishSprint());
            current.frozen = command.operation == Operation::Freeze;
            current.steps = 0;
            output.push_back({current.frozen ? "The game is frozen." : "The game is running normally.", true, current.frozen ? 1 : 0});
            break;
        case Operation::Step:
            if (!current.frozen || current.sprinting) output.push_back({"The game must be frozen before stepping.", false, 0});
            else {
                current.steps = command.ticks;
                output.push_back({"Stepping " + std::to_string(command.ticks) + " tick(s)."});
            }
            break;
        case Operation::StepStop:
            if (!current.steps) output.push_back({"No tick step is in progress.", false, 0});
            else {
                current.steps = 0;
                output.push_back({"Interrupted the current tick step."});
            }
            break;
        case Operation::Sprint:
            if (current.sprinting) output.push_back(finishSprint());
            restoreFrozen = current.frozen;
            current.frozen = false;
            current.steps = 0;
            current.sprinting = true;
            current.sprintRemaining = command.ticks;
            sprintCompleted = 0;
            sprintMilliseconds = 0;
            sprintStart = Clock::now();
            output.push_back({"Sprinting " + std::to_string(command.ticks) + " tick(s)."});
            break;
        case Operation::SprintStop:
            if (!current.sprinting) output.push_back({"No tick sprint is in progress.", false, 0});
            else {
                output.push_back({"Interrupted the current tick sprint."});
                output.push_back(finishSprint());
            }
            break;
        case Operation::Query: break;
    }
    return output;
}

std::vector<Feedback> Controller::completedTick(double milliseconds) {
    ++current.worldTicks;
    if (!std::isfinite(milliseconds) || milliseconds < 0) milliseconds = 0;
    durations[cursor] = milliseconds;
    cursor = (cursor + 1) % durations.size();
    samples = std::min(samples + 1, durations.size());
    if (current.steps) --current.steps;
    if (current.sprinting) {
        ++sprintCompleted;
        sprintMilliseconds += milliseconds;
        if (current.sprintRemaining) --current.sprintRemaining;
        if (!current.sprintRemaining) return {finishSprint()};
    }
    return {};
}
}
