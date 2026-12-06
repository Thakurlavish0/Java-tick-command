#include "Image.hpp"
#include "runtime/Log.hpp"
#include <tickcommand/Patterns.hpp>
#include <tickcommand/Layout.hpp>
#include <algorithm>
#include <elf.h>
#include <link.h>

namespace tickcommand {
namespace {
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

std::uintptr_t Image::vtable(std::string_view name) const {
    std::vector<std::uintptr_t> names, types;
    for (const auto& segment : segments) {
        if (segment.end - segment.begin < name.size() + 1) continue;
        auto cursor = segment.begin;
        const auto last = segment.end - name.size() - 1;
        while (cursor <= last) {
            const auto* found = static_cast<const char*>(std::memchr(reinterpret_cast<const void*>(cursor), name.front(), last - cursor + 1));
            if (!found) break;
            const auto address = reinterpret_cast<std::uintptr_t>(found);
            if (!std::memcmp(found, name.data(), name.size()) && found[name.size()] == 0) names.push_back(address);
            cursor = address + 1;
        }
    }
    if (names.empty()) return 0;
    for (const auto& segment : segments) {
        if (segment.flags & PF_X || segment.end - segment.begin < 16) continue;
        for (auto address = (segment.begin + 7) & ~std::uintptr_t(7); address <= segment.end - 8; address += 8) {
            const auto value = read<std::uintptr_t>(reinterpret_cast<const void*>(address));
            if (std::find(names.begin(), names.end(), value) != names.end() && contains(address - 8, 16, PF_R)) types.push_back(address - 8);
        }
    }
    if (types.empty()) return 0;
    std::uintptr_t result = 0;
    for (const auto& segment : segments) {
        if (segment.flags & PF_X || segment.end - segment.begin < 16) continue;
        for (auto address = (segment.begin + 7) & ~std::uintptr_t(7); address <= segment.end - 8; address += 8) {
            const auto value = read<std::uintptr_t>(reinterpret_cast<const void*>(address));
            if (std::find(types.begin(), types.end(), value) == types.end() || !contains(address - 8, 16, PF_R) || read<std::uintptr_t>(reinterpret_cast<const void*>(address - 8))) continue;
            const auto table = address + 8;
            if (!contains(table, 16, PF_R)) continue;
            const auto fill = read<std::uintptr_t>(reinterpret_cast<const void*>(table + 0));
            const auto clip = read<std::uintptr_t>(reinterpret_cast<const void*>(table + 8));
            if (!contains(fill, 4, PF_R | PF_X) || !contains(clip, 4, PF_R | PF_X)) continue;
            if (result && result != table) return 0;
            result = table;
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
    const auto server = vtable("14ServerInstance");
    const auto serverLevel = vtable("11ServerLevel");
    const auto client = vtable("14ClientInstance");
    const auto minecraft = vtable("9Minecraft");
    const auto serverPlayer = vtable("12ServerPlayer");
    const auto localPlayer = vtable("11LocalPlayer");
    const auto systems = vtable("13EntitySystems");
    const auto collection = vtable("N12_GLOBAL__N_127EntitySystemsCollectionAnon30DefaultEntitySystemsCollectionE");
    const auto movementFlag = vtable("N4entt13basic_storageI32ActorMovementTickNeededComponent8EntityIdNSt6__ndk19allocatorIS1_EEEE");
    const auto tickedFlag = vtable("N4entt13basic_storageI20ActorTickedComponent8EntityIdNSt6__ndk19allocatorIS1_EEEE");
    const auto clientAnimation = vtable("24ClientAnimationComponent");
    const auto actor = vtable("5Actor");
    if (!server || !serverLevel || !client || !minecraft || !serverPlayer || !localPlayer || !systems || !collection ||
        !movementFlag || !tickedFlag || !clientAnimation || !actor) {
        log(ANDROID_LOG_ERROR, "native RTTI guard rejected: required primary vtable missing or ambiguous"); return false;
    }
    if (!contains(serverLevel, (layout::ServerSubTickSlot + 1) * 8, PF_R) ||
        !contains(serverPlayer, (layout::ActorNormalTickSlot + 1) * 8, PF_R) ||
        !contains(localPlayer, (layout::ActorNormalTickSlot + 1) * 8, PF_R) ||
        !contains(client, (layout::GuiGetterSlot + 1) * 8, PF_R) ||
        !contains(systems, 6 * 8, PF_R) || !contains(collection, (layout::SystemObjectSlot + 1) * 8, PF_R) ||
        !contains(clientAnimation, (layout::EnsureClientAnimationSlot + 1) * 8, PF_R) ||
        !contains(actor, 27 * 8, PF_R)) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(serverLevel + layout::WorldTickSlot * 8)) !=
        candidate.entries[static_cast<std::size_t>(Entry::WorldTick)]) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(serverPlayer + layout::ActorNormalTickSlot * 8)) !=
        candidate.entries[static_cast<std::size_t>(Entry::ServerPlayerTick)]) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(localPlayer + layout::ActorNormalTickSlot * 8)) !=
        candidate.entries[static_cast<std::size_t>(Entry::LocalPlayerTick)]) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(minecraft)) !=
        candidate.entries[static_cast<std::size_t>(Entry::MinecraftDestroy)]) return false;
    if (read<std::uintptr_t>(reinterpret_cast<const void*>(clientAnimation + layout::EnsureClientAnimationSlot * 8)) !=
        candidate.entries[static_cast<std::size_t>(Entry::EnsureClientAnimation)]) return false;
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
    for (const auto member : {layout::MinecraftCallbacks, layout::MinecraftSession,
        layout::MinecraftSimTimer, layout::MinecraftRealTimer})
        if (!usesLoad(addressOf(Entry::MinecraftUpdate), member, 8, 4096)) return false;
    if (!usesLoad(addressOf(Entry::WorldTick), layout::LevelClientSide, 1, 1024) ||
        !usesLoad(addressOf(Entry::ForEachPlayer), layout::LevelPlayers, 8, 512) ||
        !usesLoad(addressOf(Entry::PlayerMovementRate), 0x18, 8, 4096) ||
        !usesLoad(addressOf(Entry::TimerReset), 0x60, 8, 128) ||
        !usesLoad(addressOf(Entry::TimerAdvance), 0x60, 8, 128) ||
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
    const auto actorBaseTick = read<std::uintptr_t>(reinterpret_cast<const void*>(actor + 26 * 8));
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
    bool serverCaller{}, clientCaller{};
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
            if (member == layout::ClientMinecraft) clientCaller = true;
            if (member == layout::ServerMinecraft) {
                const auto owner = functionEntry(address, 4);
                if (owner && usesLoad(owner, layout::ServerWakeInterval, 8, 4096)) serverCaller = true;
            }
        }
    }
    if (!serverCaller || !clientCaller) return false;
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
        if (!capturesTime || !usesLoad(particle, 0xb8, 8, 4096)) {
            log(ANDROID_LOG_WARN, "particle time scaling disabled: ParticleUpdate guard rejected");
            particle = 0;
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

