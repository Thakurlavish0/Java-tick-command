#include "Entity.hpp"
#include <tickcommand/Layout.hpp>

namespace tickcommand {
void* storage(const void* registry, std::uint32_t hash) {
    if (!registry) return nullptr;
    const auto begin = read<std::uintptr_t>(registry, layout::RegistryBuckets);
    const auto end = read<std::uintptr_t>(registry, layout::RegistryBucketsEnd);
    const auto nodes = read<std::uintptr_t>(registry, layout::RegistryNodes);
    const auto nodesEnd = read<std::uintptr_t>(registry, layout::RegistryNodesEnd);
    if (!begin || end <= begin || !nodes || nodesEnd < nodes || (end - begin) % 8 ||
        (nodesEnd - nodes) % layout::RegistryNodeStride) return nullptr;
    const auto buckets = (end - begin) / 8;
    const auto count = (nodesEnd - nodes) / layout::RegistryNodeStride;
    if (buckets > 1048576 || (buckets & (buckets - 1)) || count > 65536) return nullptr;
    auto index = read<std::uint64_t>(reinterpret_cast<const void*>(begin + (hash & (buckets - 1)) * 8));
    for (std::size_t visited = 0; index < count && visited < count; ++visited) {
        const auto* node = reinterpret_cast<const void*>(nodes + index * layout::RegistryNodeStride);
        if (read<std::uint32_t>(node, layout::RegistryNodeKey) == hash)
            return read<void*>(node, layout::RegistryNodeStorage);
        index = read<std::uint64_t>(node);
    }
    return nullptr;
}

bool containsEntity(const void* pool, std::uint32_t entity) {
    if (!pool) return false;
    const auto begin = read<std::uintptr_t>(pool, layout::StorageSparse);
    const auto end = read<std::uintptr_t>(pool, layout::StorageSparseEnd);
    if (!begin || end <= begin || (end - begin) % 8 || (end - begin) / 8 > 128) return false;
    const auto page = (entity & 0x3ffffu) >> 11;
    if (page >= (end - begin) / 8) return false;
    const auto* sparse = read<const std::uint32_t*>(reinterpret_cast<const void*>(begin + page * 8));
    return sparse && (sparse[entity & 2047] ^ (entity & 0xfffc0000u)) < 0x3ffffu;
}

void* component(const void* actor, std::uint32_t hash, std::size_t stride) {
    if (!actor) return nullptr;
    const auto entity = read<std::uint32_t>(actor, layout::ActorEntity);
    auto* pool = storage(read<const void*>(actor, layout::ActorEnTTRegistry), hash);
    if (!containsEntity(pool, entity)) return nullptr;
    if (!stride) return pool;
    const auto* sparse = read<const std::uint32_t* const*>(pool, layout::StorageSparse);
    const auto packed = sparse[(entity & 0x3ffffu) >> 11][entity & 2047] & 0x3ffffu;
    const auto* pages = read<std::byte* const*>(pool, layout::StoragePages);
    if (!pages || !pages[packed >> 7]) return nullptr;
    return pages[packed >> 7] + (packed & 127) * stride;
}
}
