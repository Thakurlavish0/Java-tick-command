#include "Image.hpp"
#include "runtime/Log.hpp"
#include <tickcommand/Patterns.hpp>
#include <tickcommand/Layout.hpp>
#include <algorithm>
#include <array>
#include <elf.h>
#include <link.h>

namespace tickcommand {
namespace {
constexpr std::string_view ServerInstanceSlot0Pattern =
    "FF 03 03 D1 FD 7B 06 A9 FC 6F 07 A9 FA 67 08 A9 "
    "F8 5F 09 A9 F6 57 0A A9 F4 4F 0B A9 FD 83 01 91 "
    "5A D0 3B D5 ?? ?? ?? B0 29 E1 1C 91 48 17 40 F9";
constexpr std::string_view ServerSubTickPattern =
    "FF 83 03 D1 FD 7B 0A A9 F8 5F 0B A9 F6 57 0C A9 "
    "F4 4F 0D A9 FD 83 02 91 56 D0 3B D5 F3 03 00 AA "
    "C8 16 40 F9 A8 83 1F F8 ?? ?? ?? F0 08 C1 0F 91";
constexpr std::string_view MovementCatchupPattern =
    "FF 83 03 D1 FD 7B 0C A9 F4 4F 0D A9 FD 03 03 91 "
    "54 D0 3B D5 ?? ?? ?? F0 88 16 40 F9 A8 83 1F F8 "
    "?? ?? ?? F0 08 A1 20 91";
constexpr std::string_view EntitySystemsCollectionCreatePattern =
    "?? ?? ?? A9 ?? ?? ?? F9 ?? ?? ?? A9 ?? ?? ?? A9 "
    "?? ?? ?? 91 ?? ?? ?? 52 F6 03 08 AA ?? ?? ?? 94 "
    "?? ?? ?? 6F ?? ?? ?? ?? ?? ?? ?? 91 F3 03 00 AA";

std::vector<std::int16_t> bytePattern(std::string_view text) {
    std::vector<std::int16_t> result;
    const auto hex = [](char value) -> int {
        if (value >= '0' && value <= '9') return value - '0';
        if (value >= 'A' && value <= 'F') return value - 'A' + 10;
        if (value >= 'a' && value <= 'f') return value - 'a' + 10;
        return -1;
    };
    std::size_t position = 0;
    while (position < text.size()) {
        position = text.find_first_not_of(" \t\r\n", position);
        if (position == text.npos) break;
        auto end = text.find_first_of(" \t\r\n", position);
        if (end == text.npos) end = text.size();
        const auto token = text.substr(position, end - position);
        if (token == "?" || token == "??") result.push_back(-1);
        else {
            if (token.size() != 2 || hex(token[0]) < 0 || hex(token[1]) < 0) return {};
            result.push_back(static_cast<std::int16_t>(hex(token[0]) * 16 + hex(token[1])));
        }
        if (result.size() > 4096) return {};
        position = end;
    }
    return result;
}
}
bool Image::locate() {
    segments.clear();
    unwindHeader = unwindTable = unwindCount = 0;
    dl_iterate_phdr([](dl_phdr_info* info, std::size_t, void* argument) {
        std::string_view name(info->dlpi_name ? info->dlpi_name : "");
        name.remove_prefix(name.find_last_of('/') == name.npos ? 0 : name.find_last_of('/') + 1);
        if (name != "libminecraftpe.so") return 0;
        log(ANDROID_LOG_INFO, "Minecraft image loaded base=%p file=%s", reinterpret_cast<void*>(info->dlpi_addr), info->dlpi_name);
        auto& image = *static_cast<Image*>(argument);
        for (std::size_t index = 0; index < info->dlpi_phnum; ++index) {
            const auto& header = info->dlpi_phdr[index];
            if (header.p_type == PT_GNU_EH_FRAME) image.unwindHeader = info->dlpi_addr + header.p_vaddr;
            if (header.p_type != PT_LOAD || !(header.p_flags & PF_R)) continue;
            const auto begin = info->dlpi_addr + header.p_vaddr;
            if (header.p_memsz && begin + header.p_memsz > begin)
                image.segments.push_back({begin, begin + header.p_memsz, header.p_flags});
        }
        return 1;
    }, this);
    if (unwindHeader && contains(unwindHeader, 12, PF_R) &&
        read<std::uint32_t>(reinterpret_cast<const void*>(unwindHeader)) == 0x3b031b01u) {
        const auto count = read<std::uint32_t>(reinterpret_cast<const void*>(unwindHeader + 8));
        if (count && count <= 0x1000000 && contains(unwindHeader + 12, static_cast<std::size_t>(count) * 8, PF_R)) {
            unwindTable = unwindHeader + 12;
            unwindCount = count;
        }
    }
    return !segments.empty();
}

bool Image::contains(std::uintptr_t address, std::size_t bytes, unsigned flags) const {
    for (const auto& segment : segments)
        if ((segment.flags & flags) == flags && address >= segment.begin &&
            address <= segment.end && bytes <= segment.end - address) return true;
    return false;
}

bool Image::matches(std::uintptr_t address, std::span<const std::int16_t> pattern) const {
    if ((address & 3) || !contains(address, pattern.size(), PF_R | PF_X)) return false;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(address);
    for (std::size_t index = 0; index < pattern.size(); ++index)
        if (pattern[index] >= 0 && bytes[index] != pattern[index]) return false;
    return true;
}

std::uintptr_t Image::functionEntry(std::uintptr_t anchor, std::size_t length) const {
    if (!unwindTable || !unwindCount || !contains(anchor, length, PF_R | PF_X)) return 0;
    const auto entry = [&](std::size_t index) {
        return static_cast<std::uintptr_t>(static_cast<std::intptr_t>(unwindHeader) +
            read<std::int32_t>(reinterpret_cast<const void*>(unwindTable + index * 8)));
    };
    std::size_t first = 0, last = unwindCount;
    while (first < last) {
        const auto middle = first + (last - first) / 2;
        if (entry(middle) <= anchor) first = middle + 1;
        else last = middle;
    }
    if (!first) return 0;
    const auto begin = entry(first - 1);
    if (!contains(begin, 4, PF_R | PF_X) || anchor - begin > 4096) return 0;
    if (first < unwindCount && anchor + length > entry(first)) return 0;
    return begin;
}

std::size_t Image::scan(std::span<const std::int16_t> pattern, std::uintptr_t& result) const {
    std::size_t anchorStart = 0, anchorLength = 0, start = 0;
    for (std::size_t index = 0; index <= pattern.size(); ++index) {
        if (index < pattern.size() && pattern[index] >= 0) continue;
        if (index - start > anchorLength) { anchorStart = start; anchorLength = index - start; }
        start = index + 1;
    }
    if (!anchorLength) return 0;
    std::vector<std::uint8_t> anchor;
    for (std::size_t index = 0; index < anchorLength; ++index) anchor.push_back(static_cast<std::uint8_t>(pattern[anchorStart + index]));
    std::size_t count = 0;
    for (const auto& segment : segments) {
        if (!(segment.flags & PF_X) || segment.end - segment.begin < pattern.size()) continue;
        auto cursor = segment.begin + anchorStart;
        const auto last = segment.end - pattern.size() + anchorStart;
        while (cursor <= last) {
            const auto* found = static_cast<const std::uint8_t*>(std::memchr(reinterpret_cast<const void*>(cursor), anchor[0], last - cursor + 1));
            if (!found) break;
            const auto position = reinterpret_cast<std::uintptr_t>(found);
            const auto candidate = position - anchorStart;
            if (!(candidate & 3) && std::memcmp(found, anchor.data(), anchor.size()) == 0 && matches(candidate, pattern)) {
                result = candidate;
                if (++count == 2) return count;
            }
            cursor = position + 1;
        }
    }
    return count;
}

bool Image::isPrimaryVtable(std::uintptr_t table) const {
    if (table < 16 || (table & 7)) return false;
    bool inData = false;
    for (const auto& segment : segments) {
        if (segment.flags & PF_X) continue;
        if (table - 16 >= segment.begin && table <= segment.end && segment.end - table >= 16) {
            inData = true;
            break;
        }
    }
    if (!inData) return false;
    const auto offsetToTop = read<std::uintptr_t>(reinterpret_cast<const void*>(table - 16));
    const auto rtti = read<std::uintptr_t>(reinterpret_cast<const void*>(table - 8));
    if (offsetToTop != 0) return false;
    if (rtti != 0 && !contains(rtti, 16, PF_R)) return false;
    const auto slot0 = read<std::uintptr_t>(reinterpret_cast<const void*>(table + 0));
    const auto slot1 = read<std::uintptr_t>(reinterpret_cast<const void*>(table + 8));
    return contains(slot0, 4, PF_R | PF_X) && contains(slot1, 4, PF_R | PF_X);
}

std::uintptr_t Image::vtableBySlot(std::size_t slot, std::uintptr_t target) const {
    if (!target) return 0;
    const auto byteOffset = slot * 8;
    std::uintptr_t result = 0;
    for (const auto& segment : segments) {
        if ((segment.flags & PF_X) || segment.end - segment.begin < byteOffset + 24) continue;
        for (auto address = (segment.begin + 7) & ~std::uintptr_t(7); address <= segment.end - 8; address += 8) {
            if (read<std::uintptr_t>(reinterpret_cast<const void*>(address)) != target) continue;
            if (address < segment.begin + byteOffset + 16) continue;
            const auto table = address - byteOffset;
            if (!isPrimaryVtable(table)) continue;
            if (result && result != table) return 0;
            result = table;
        }
    }
    return result;
}

bool Image::hasVtableSlot(std::size_t slot, std::uintptr_t target) const {
    if (!target) return false;
    const auto byteOffset = slot * 8;
    for (const auto& segment : segments) {
        if ((segment.flags & PF_X) || segment.end - segment.begin < byteOffset + 24) continue;
        for (auto address = (segment.begin + 7) & ~std::uintptr_t(7); address <= segment.end - 8; address += 8) {
            if (read<std::uintptr_t>(reinterpret_cast<const void*>(address)) != target) continue;
            if (address < segment.begin + byteOffset + 16) continue;
            if (isPrimaryVtable(address - byteOffset)) return true;
        }
    }
    return false;
}

std::uintptr_t Image::vtableFromFunction(std::uintptr_t function, std::size_t limit) const {
    if (!function) return 0;
    std::array<std::uintptr_t, 32> pages{};
    std::array<bool, 32> hasPage{};
    std::uintptr_t result = 0;
    for (std::size_t offset = 0; offset + 4 <= limit; offset += 4) {
        const auto address = function + offset;
        if (!contains(address, 4, PF_R | PF_X) || functionEntry(address, 4) != function) break;
        const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(address));
        if ((word & 0x9f000000u) == 0x90000000u) {
            const auto rd = word & 31u;
            std::int64_t imm = (((word >> 5) & 0x7ffffu) << 2) | ((word >> 29) & 3u);
            if (imm & 0x100000) imm -= 0x200000;
            pages[rd] = static_cast<std::uintptr_t>(
                static_cast<std::int64_t>(address & ~std::uintptr_t(0xfff)) + (imm << 12));
            hasPage[rd] = true;
        } else if ((word & 0xffc00000u) == 0x91000000u) {
            const auto rd = word & 31u;
            const auto rn = (word >> 5) & 31u;
            const auto imm12 = (word >> 10) & 0xfffu;
            if (hasPage[rn]) {
                const auto candidate = pages[rn] + imm12;
                if (isPrimaryVtable(candidate)) result = candidate;
                else if (isPrimaryVtable(candidate + 16)) result = candidate + 16;
            }
            if (rd != rn) hasPage[rd] = false;
        }
    }
    return result;
}

bool Image::resolve(Targets& output) {
    if (!unwindTable) return false;
    Targets candidate;
    for (const auto& source : Patterns) {
        const auto name = EntryNames[static_cast<std::size_t>(source.entry)];
        const bool optional = source.entry >= Entry::ParticleUpdate;
        const auto pattern = bytePattern(source.bytes);
        if (pattern.empty()) return false;
        std::uintptr_t match{};
        const auto matches = scan(pattern, match);
        if (matches != 1) {
            log(optional ? ANDROID_LOG_WARN : ANDROID_LOG_ERROR, "signature rejected entry=%.*s matches=%zu expected=1", static_cast<int>(name.size()), name.data(), matches);
            if (optional) continue;
            return false;
        }
        auto entry = functionEntry(match, pattern.size());
        if (!entry) {
            log(ANDROID_LOG_ERROR, "signature unwind rejected entry=%zu anchor=%p", static_cast<std::size_t>(source.entry), reinterpret_cast<void*>(match));
            if (optional) continue;
            return false;
        }
        if (source.callOffset >= 0) {
            const auto offset = static_cast<std::size_t>(source.callOffset);
            if (offset > pattern.size() || pattern.size() - offset < 4) return false;
            const auto call = match + offset;
            const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(call));
            if ((word & 0xfc000000u) != 0x94000000u) return false;
            std::int64_t displacement = word & 0x03ffffffu;
            if (displacement & 0x02000000) displacement -= 0x04000000;
            entry = static_cast<std::uintptr_t>(static_cast<std::int64_t>(call) + displacement * 4);
            if (functionEntry(entry, 4) != entry) return false;
        }
        auto& slot = candidate.entries[static_cast<std::size_t>(source.entry)];
        if (slot) return false;
        slot = entry;
        log(ANDROID_LOG_INFO, "signature resolved entry=%.*s address=%p anchor=%p bytes=%zu",
            static_cast<int>(name.size()), name.data(), reinterpret_cast<void*>(entry), reinterpret_cast<void*>(match), pattern.size());
    }
    for (std::size_t index = 0; index < candidate.entries.size(); ++index)
        if (!candidate.entries[index] && static_cast<Entry>(index) < Entry::ParticleUpdate) return false;
    const auto usesLoad = [&](std::uintptr_t function, std::size_t member, std::size_t scale, std::size_t limit) {
        for (std::size_t offset = 0; offset + 4 <= limit; offset += 4) {
            const auto address = function + offset;
            if (!contains(address, 4, PF_R | PF_X) || functionEntry(address, 4) != function) break;
            const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(address));
            const auto kind = scale == 8 ? 0xf9400000u : 0x39400000u;
            if ((word & 0xffc00000u) == kind && ((word >> 10) & 0xfffu) * scale == member) return true;
            if (scale == 8 && (word & 0xffc00000u) == 0xa9400000u &&
                ((word >> 15) & 0x7fu) * 8 == member) return true;
        }
        return false;
    };
    const auto addressOf = [&](Entry entry) { return candidate.entries[static_cast<std::size_t>(entry)]; };
    const auto resolveAnchor = [&](std::string_view text) -> std::uintptr_t {
        const auto pattern = bytePattern(text);
        if (pattern.empty()) return 0;
        std::uintptr_t match{};
        if (scan(pattern, match) != 1) return 0;
        return functionEntry(match, pattern.size());
    };
    bool serverCaller{}, clientCaller{};
    std::uintptr_t clientUpdater{};
    for (const auto& segment : segments) {
        if (!(segment.flags & PF_X) || segment.end - segment.begin < 8) continue;
        for (auto address = (segment.begin + 7) & ~std::uintptr_t(3); address <= segment.end - 4; address += 4) {
            const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(address));
            if ((word & 0xfc000000u) != 0x94000000u) continue;
            std::int64_t displacement = word & 0x03ffffffu;
            if (displacement & 0x02000000) displacement -= 0x04000000;
            const auto destination = static_cast<std::uintptr_t>(static_cast<std::int64_t>(address) + displacement * 4);
            if (destination != addressOf(Entry::MinecraftUpdate)) continue;
            const auto load = read<std::uint32_t>(reinterpret_cast<const void*>(address - 4));
            if ((load & 0xffc0001fu) != 0xf9400000u) continue;
            const auto member = ((load >> 10) & 0xfffu) * 8;
            if (member == layout::ClientMinecraft) {
                clientCaller = true;
                if (const auto owner = functionEntry(address, 4)) clientUpdater = owner;
            }
            if (member == layout::ServerMinecraft) {
                const auto owner = functionEntry(address, 4);
                if (owner && usesLoad(owner, layout::ServerWakeInterval, 8, 4096)) serverCaller = true;
            }
        }
    }
    if (!serverCaller || !clientCaller || !clientUpdater) return false;
    const auto serverSlot0 = resolveAnchor(ServerInstanceSlot0Pattern);
    const auto serverSubTick = resolveAnchor(ServerSubTickPattern);
    const auto catchupAnchor = resolveAnchor(MovementCatchupPattern);
    const auto collectionCreate = resolveAnchor(EntitySystemsCollectionCreatePattern);
    const auto server = vtableBySlot(0, serverSlot0);
    const auto serverLevel = vtableBySlot(layout::ServerSubTickSlot, serverSubTick);
    const auto client = vtableBySlot(11, clientUpdater);
    const auto minecraft = vtableBySlot(0, addressOf(Entry::MinecraftDestroy));
    const auto localPlayer = vtableBySlot(layout::ActorNormalTickSlot, addressOf(Entry::LocalPlayerTick));
    const auto systems = vtableBySlot(layout::MovementCatchupSlot, catchupAnchor);
    const auto collection = vtableFromFunction(collectionCreate, 256);
    const auto movementFlag = vtableFromFunction(addressOf(Entry::MovementFlagPool), 512);
    const auto tickedFlag = vtableFromFunction(addressOf(Entry::ActorTickedPool), 512);
    const auto clientAnimation = vtableBySlot(layout::EnsureClientAnimationSlot, addressOf(Entry::EnsureClientAnimation));
    if (!server || !serverLevel || !client || !minecraft || !localPlayer || !systems || !collection ||
        !movementFlag || !tickedFlag || !clientAnimation ||
        !hasVtableSlot(layout::ActorNormalTickSlot, addressOf(Entry::ServerPlayerTick))) {
        log(ANDROID_LOG_ERROR, "native vtable guard rejected: required primary vtable missing or ambiguous"); return false;
    }
    if (!contains(serverLevel, (layout::ServerSubTickSlot + 1) * 8, PF_R) ||
        !contains(localPlayer, 27 * 8, PF_R) ||
        !contains(client, (layout::GuiGetterSlot + 1) * 8, PF_R) ||
        !contains(systems, 6 * 8, PF_R) || !contains(collection, (layout::SystemObjectSlot + 1) * 8, PF_R) ||
        !contains(clientAnimation, (layout::EnsureClientAnimationSlot + 1) * 8, PF_R)) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(serverLevel + layout::WorldTickSlot * 8)) !=
        addressOf(Entry::WorldTick)) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(localPlayer + layout::ActorNormalTickSlot * 8)) !=
        addressOf(Entry::LocalPlayerTick)) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(minecraft)) !=
        addressOf(Entry::MinecraftDestroy)) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(clientAnimation + layout::EnsureClientAnimationSlot * 8)) !=
        addressOf(Entry::EnsureClientAnimation)) return false;
    for (const auto member : {layout::MinecraftCallbacks, layout::MinecraftSession,
        layout::MinecraftSimTimer, layout::MinecraftRealTimer})
        if (!usesLoad(addressOf(Entry::MinecraftUpdate), member, 8, 4096)) return false;
    if (!usesLoad(addressOf(Entry::WorldTick), layout::LevelClientSide, 1, 1024) ||
        !usesLoad(addressOf(Entry::ForEachPlayer), layout::LevelPlayers, 8, 512) ||
        !usesLoad(addressOf(Entry::PlayerMovementRate), 0x18, 8, 4096) ||
        !usesLoad(addressOf(Entry::TimerReset), 0x50, 8, 128) ||
        !usesLoad(addressOf(Entry::TimerAdvance), 0x50, 8, 128) ||
        !usesLoad(addressOf(Entry::InputFrame), layout::InputClient, 8, 1024) ||
        !usesLoad(addressOf(Entry::EnsureClientAnimation), layout::AnimationLastModel, 8, 512) ||
        !usesLoad(addressOf(Entry::RenderControllers), layout::AnimationRenderControllers, 8, 256) ||
        !usesLoad(addressOf(Entry::RenderControllers), layout::AnimationRenderControllersEnd, 8, 256)) return false;
    bool initializedLayout{};
    const auto ensureAnimation = addressOf(Entry::EnsureClientAnimation);
    for (std::size_t offset = 0; offset < 256; offset += 4) {
        const auto call = ensureAnimation + offset;
        if (!contains(call, 4, PF_R | PF_X) || functionEntry(call, 4) != ensureAnimation) break;
        const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(call));
        if ((word & 0xfc000000u) != 0x94000000u) continue;
        std::int64_t displacement = word & 0x03ffffffu;
        if (displacement & 0x02000000) displacement -= 0x04000000;
        const auto getter = static_cast<std::uintptr_t>(static_cast<std::int64_t>(call) + displacement * 4);
        if (!contains(getter, 8, PF_R | PF_X)) continue;
        if (read<std::uint32_t>(reinterpret_cast<const void*>(getter)) ==
            (0x39400000u | (static_cast<std::uint32_t>(layout::AnimationInitialized) << 10)) &&
            read<std::uint32_t>(reinterpret_cast<const void*>(getter + 4)) == 0xd65f03c0u) initializedLayout = true;
    }
    if (!initializedLayout) return false;
    const auto actorBaseTick = read<std::uintptr_t>(reinterpret_cast<const void*>(localPlayer + 26 * 8));
    bool actorAgeLayout{};
    for (std::size_t offset = 0; offset < 4096; offset += 4) {
        const auto address = actorBaseTick + offset;
        if (!contains(address, 4, PF_R | PF_X) || functionEntry(address, 4) != actorBaseTick) break;
        const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(address));
        if ((word & 0xffc00000u) == 0xb9400000u &&
            ((word >> 10) & 0xfffu) * 4 == layout::ActorTickCount) actorAgeLayout = true;
    }
    if (!actorAgeLayout) return false;
    const auto scalarAccess = [&](Entry entry, std::size_t member, std::uint32_t opcode) {
        const auto function = addressOf(entry);
        for (std::size_t offset = 0; offset < 4096; offset += 4) {
            const auto address = function + offset;
            if (!contains(address, 4, PF_R | PF_X) || functionEntry(address, 4) != function) break;
            const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(address));
            if ((word & 0xffc00000u) == opcode && ((word >> 10) & 0xfffu) * 4 == member) return true;
        }
        return false;
    };
    if (!scalarAccess(Entry::TimerAdvance, layout::TimerPassedTime, 0xbd400000u) ||
        !scalarAccess(Entry::TimerAdvance, layout::TimerAlpha, 0xbd000000u) ||
        !scalarAccess(Entry::TimerAdvance, layout::TimerTicks, 0xb9000000u) ||
        !scalarAccess(Entry::InputFrame, layout::InputSmoothTime, 0xbd000000u) ||
        !scalarAccess(Entry::InputFrame, layout::InputTickCount, 0xb9400000u)) return false;
    const auto systemsGetter = read<std::uintptr_t>(reinterpret_cast<const void*>(serverLevel + layout::EntitySystemsSlot * 8));
    const auto catchup = read<std::uintptr_t>(reinterpret_cast<const void*>(systems + 4 * 8));
    if (!usesLoad(systemsGetter, layout::LevelSystemsManager, 8, 32) ||
        !usesLoad(catchup, layout::EntitySystemsCollection, 8, 512)) return false;
    const auto guiGetter = read<std::uintptr_t>(reinterpret_cast<const void*>(client + layout::GuiGetterSlot * 8));
    if (!usesLoad(guiGetter, layout::ClientGui, 8, 128) ||
        !usesLoad(guiGetter, layout::GuiValidity, 8, 128)) return false;
    const auto subTick = read<std::uintptr_t>(reinterpret_cast<const void*>(serverLevel + layout::ServerSubTickSlot * 8));
    bool managerLayout{};
    for (std::size_t offset = 0; offset < 4096; offset += 4) {
        const auto call = subTick + offset;
        if (!contains(call, 4, PF_R | PF_X) || functionEntry(call, 4) != subTick) break;
        const auto word = read<std::uint32_t>(reinterpret_cast<const void*>(call));
        if ((word & 0xfc000000u) != 0x94000000u) continue;
        std::int64_t displacement = word & 0x03ffffffu;
        if (displacement & 0x02000000) displacement -= 0x04000000;
        const auto callee = static_cast<std::uintptr_t>(static_cast<std::int64_t>(call) + displacement * 4);
        if (usesLoad(callee, layout::LevelPlayerManager, 8, 4096)) managerLayout = true;
    }
    if (!managerLayout) return false;
    if (auto& particle = candidate.entries[static_cast<std::size_t>(Entry::ParticleUpdate)]; particle) {
        bool capturesTime{};
        for (std::size_t offset = 0; offset < 80; offset += 4) {
            if (!contains(particle + offset, 4, PF_R | PF_X) || functionEntry(particle + offset, 4) != particle) break;
            if (read<std::uint32_t>(reinterpret_cast<const void*>(particle + offset)) == 0x1e204008u) { capturesTime = true; break; }
        }
        if (!capturesTime || !usesLoad(particle, 0xb8, 8, 4096) ||
            !usesLoad(particle, layout::ParticleHasLastTime, 1, 512) ||
            !usesLoad(particle, layout::ParticleLastTime, 8, 512)) {
            log(ANDROID_LOG_WARN, "particle time scaling disabled: ParticleUpdate guard rejected");
            particle = 0;
        }
    }
    if (auto& handHeight = candidate.entries[static_cast<std::size_t>(Entry::HandHeightTick)]; handHeight) {
        if (!scalarAccess(Entry::HandHeightTick, layout::HandMainHeight, 0xbd400000u) ||
            !scalarAccess(Entry::HandHeightTick, layout::HandMainOldHeight, 0xbd000000u) ||
            !scalarAccess(Entry::HandHeightTick, layout::HandOffHeight, 0xbd400000u) ||
            !scalarAccess(Entry::HandHeightTick, layout::HandOffOldHeight, 0xbd000000u)) {
            log(ANDROID_LOG_WARN, "holding animation scaling disabled: HandHeightTick guard rejected");
            handHeight = 0;
        }
    }
    candidate.serverVtable = reinterpret_cast<const void*>(server);
    candidate.serverLevelVtable = reinterpret_cast<const void*>(serverLevel);
    candidate.clientVtable = reinterpret_cast<const void*>(client);
    candidate.systemsVtable = reinterpret_cast<const void*>(systems);
    candidate.collectionVtable = reinterpret_cast<const void*>(collection);
    candidate.movementFlagVtable = reinterpret_cast<const void*>(movementFlag);
    candidate.tickedFlagVtable = reinterpret_cast<const void*>(tickedFlag);
    candidate.clientAnimationVtable = reinterpret_cast<const void*>(clientAnimation);
    candidate.movementCatchup = catchup;
    output = candidate;
    log(ANDROID_LOG_INFO, "native ABI guards accepted; %zu signatures, movement, timers, commands and client render initialization", candidate.entries.size());
    return true;
}
}
