#include "Command.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <vector>

namespace tickcommand {
namespace {
bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool number(std::string_view input, float& value) {
    if (input.empty()) return false;
    auto index = input.front() == '-' ? std::size_t{1} : std::size_t{0};
    bool digit = false;
    bool dot = false;
    for (; index < input.size(); ++index) {
        const auto c = input[index];
        if (c >= '0' && c <= '9') digit = true;
        else if (c == '.' && !dot) dot = true;
        else return false;
    }
    if (!digit) return false;
    const std::string text(input);
    char* end{};
    value = std::strtof(text.c_str(), &end);
    return end == text.c_str() + text.size();
}

bool time(std::string_view input, std::uint32_t& ticks) {
    float multiplier = 1;
    if (!input.empty()) {
        switch (input.back()) {
            case 'd': multiplier = 24000; input.remove_suffix(1); break;
            case 's': multiplier = 20; input.remove_suffix(1); break;
            case 't': input.remove_suffix(1); break;
            default: break;
        }
    }
    float value{};
    if (!number(input, value) || std::isnan(value)) return false;
    const float converted = value * multiplier;
    if (converted < 0.5f) return false;
    constexpr auto maximum = std::numeric_limits<std::int32_t>::max();
    if (converted >= static_cast<float>(maximum)) ticks = maximum;
    else ticks = static_cast<std::uint32_t>(std::floor(static_cast<double>(converted) + 0.5));
    return ticks != 0;
}
}

std::string_view usage() {
    return "/tick query | rate <1..10000> | freeze | unfreeze | step [time|stop] | sprint [time|stop]";
}

ParsedCommand parseCommand(std::string_view input) {
    ParsedCommand result;
    while (!input.empty() && space(input.front())) input.remove_prefix(1);
    if (!input.empty() && input.front() == '/') input.remove_prefix(1);
    const auto rootEnd = input.find_first_of(" \t\r\n");
    const auto root = input.substr(0, rootEnd);
    if (root != "tick") return result;
    result.recognized = true;
    result.error = std::string(usage());
    if (input.size() > 4096 || rootEnd == input.npos) return result;
    input.remove_prefix(rootEnd);
    std::vector<std::string_view> words;
    while (!input.empty()) {
        while (!input.empty() && space(input.front())) input.remove_prefix(1);
        if (input.empty()) break;
        const auto end = input.find_first_of(" \t\r\n");
        words.push_back(input.substr(0, end));
        if (words.size() > 2) return result;
        if (end == input.npos) break;
        input.remove_prefix(end);
    }
    if (words.empty()) return result;
    const auto action = words[0];
    if (words.size() == 1) {
        if (action == "query") result.command.operation = Operation::Query;
        else if (action == "freeze") result.command.operation = Operation::Freeze;
        else if (action == "unfreeze") result.command.operation = Operation::Unfreeze;
        else if (action == "step") result.command.operation = Operation::Step;
        else if (action == "sprint") result.command.operation = Operation::Sprint;
        else return result;
    } else if (action == "rate") {
        result.command.operation = Operation::Rate;
        if (!number(words[1], result.command.rate) || !std::isfinite(result.command.rate) ||
            result.command.rate < 1 || result.command.rate > 10000) {
            result.error = "Tick rate must be a number from 1 to 10000.";
            return result;
        }
    } else if (action == "step" || action == "sprint") {
        if (words[1] == "stop") result.command.operation = action == "step" ? Operation::StepStop : Operation::SprintStop;
        else {
            result.command.operation = action == "step" ? Operation::Step : Operation::Sprint;
            if (!time(words[1], result.command.ticks)) {
                result.error = "Time must round to at least one tick. Use ticks, t, s or d.";
                return result;
            }
        }
    } else return result;
    result.valid = true;
    result.error.clear();
    return result;
}
}
