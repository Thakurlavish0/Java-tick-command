#pragma once

#include <tickcommand/Native.hpp>

namespace tickcommand {
constexpr std::uint32_t entityHash(std::string_view name) {
    std::uint32_t value = 2166136261u;
    for (const unsigned char byte : name) value = (value ^ byte) * 16777619u;
    return value;
}
void* storage(const void*, std::uint32_t);
bool containsEntity(const void*, std::uint32_t);
void* component(const void*, std::uint32_t, std::size_t);
}
