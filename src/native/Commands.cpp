#include "Commands.hpp"
#include <tickcommand/Layout.hpp>
#include <tickcommand/Native.hpp>
#include <algorithm>
#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

namespace tickcommand {
namespace {
struct Enumeration {
    std::string name;
    std::vector<std::uint32_t> values;
};
struct Parameter {
    std::string name;
    std::uint32_t type{};
    bool optional{};
    std::uint8_t options{};
    std::uint16_t padding{};
};
struct Overload {
    std::vector<Parameter> parameters;
    bool chaining{};
    std::array<std::byte, 7> padding{};
};
struct Definition {
    std::string name;
    std::string description;
    std::uint16_t flags{};
    std::uint8_t permission{};
    std::array<std::byte, 5> padding{};
    std::vector<Overload> overloads;
    std::vector<std::uint32_t> chained;
    std::int32_t alias{-1};
    std::array<std::byte, 4> tail{};
};
static_assert(sizeof(Enumeration) == 0x30);
static_assert(sizeof(Parameter) == 0x20);
static_assert(offsetof(Parameter, type) == 0x18);
static_assert(offsetof(Parameter, options) == 0x1d);
static_assert(sizeof(Overload) == 0x20);
static_assert(offsetof(Overload, chaining) == 0x18);
static_assert(sizeof(Definition) == 0x70);
static_assert(offsetof(Definition, flags) == 0x30);
static_assert(offsetof(Definition, permission) == 0x32);
static_assert(offsetof(Definition, overloads) == 0x38);
static_assert(offsetof(Definition, chained) == 0x50);
static_assert(offsetof(Definition, alias) == 0x68);
}

CommandInjection injectCommands(void* packet) {
    if (!packet) return CommandInjection::Invalid;
    auto* payload = static_cast<std::byte*>(packet) + layout::PacketPayload;
    auto& values = *reinterpret_cast<std::vector<std::string>*>(payload + layout::CommandEnumValues);
    auto& enums = *reinterpret_cast<std::vector<Enumeration>*>(payload + layout::CommandEnums);
    auto& commands = *reinterpret_cast<std::vector<Definition>*>(payload + layout::Commands);
    if (values.size() > 1000000 || enums.size() > 100000 || commands.size() > 100000) return CommandInjection::Invalid;
    if (std::any_of(enums.begin(), enums.end(), [](const auto& item) { return item.name == "TickCommandSimple"; }))
        return CommandInjection::Repeated;
    if (std::any_of(commands.begin(), commands.end(), [](const auto& item) { return item.name == "tick"; }))
        return CommandInjection::Existing;
    auto extendedValues = values;
    auto extendedEnums = enums;
    auto extendedCommands = commands;
    const auto enumeration = [&](std::string name, std::initializer_list<std::string_view> literals) {
        Enumeration entry;
        entry.name = std::move(name);
        for (auto literal : literals) {
            entry.values.push_back(static_cast<std::uint32_t>(extendedValues.size()));
            extendedValues.emplace_back(literal);
        }
        const auto index = static_cast<std::uint32_t>(extendedEnums.size());
        extendedEnums.emplace_back(std::move(entry));
        return 0x300000u | index;
    };
    const auto simple = enumeration("TickCommandSimple", {"query", "freeze", "unfreeze"});
    const auto rate = enumeration("TickCommandRate", {"rate"});
    const auto step = enumeration("TickCommandStep", {"step"});
    const auto sprint = enumeration("TickCommandSprint", {"sprint"});
    const auto stop = enumeration("TickCommandStop", {"stop"});
    Definition command;
    command.name = "tick";
    command.description = "Query or control ticking in a local world";
    command.flags = (1u << 1u) | (1u << 3u) | (1u << 5u) | (1u << 7u);
    const auto parameter = [](std::string name, std::uint32_t type, bool optional = false) {
        Parameter result;
        result.name = std::move(name);
        result.type = type;
        result.optional = optional;
        result.options = (type & 0x200000u) ? 1 : 0;
        return result;
    };
    const auto overload = [&](std::initializer_list<Parameter> parameters) {
        Overload entry;
        entry.parameters.assign(parameters);
        command.overloads.emplace_back(std::move(entry));
    };
    overload({parameter("action", simple)});
    overload({parameter("rate", rate), parameter("rate", 0x100002u)});
    overload({parameter("step", step), parameter("time", 0x100046u, true)});
    overload({parameter("step", step), parameter("stop", stop)});
    overload({parameter("sprint", sprint), parameter("time", 0x100046u, true)});
    overload({parameter("sprint", sprint), parameter("stop", stop)});
    extendedCommands.emplace_back(std::move(command));
    values.swap(extendedValues);
    enums.swap(extendedEnums);
    commands.swap(extendedCommands);
    return CommandInjection::Added;
}
}
