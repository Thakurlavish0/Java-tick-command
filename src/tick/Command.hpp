#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace tickcommand {
enum class Operation { Query, Rate, Freeze, Unfreeze, Step, StepStop, Sprint, SprintStop };
struct Command {
    Operation operation{Operation::Query};
    float rate{20};
    std::uint32_t ticks{1};
};
struct ParsedCommand {
    bool recognized{};
    bool valid{};
    Command command;
    std::string error;
};
ParsedCommand parseCommand(std::string_view);
std::string_view usage();
}
