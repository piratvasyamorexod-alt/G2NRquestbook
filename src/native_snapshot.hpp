#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace QuestBook::Native {

struct LeGoArray {
    std::uint32_t data;
    int capacity;
    int count;
};
static_assert(sizeof(LeGoArray) == 12);

inline std::optional<std::uint32_t> AddAddress(std::uint32_t address, std::size_t offset) {
    if (!address || offset > UINT32_MAX - address) return {};
    return address + static_cast<std::uint32_t>(offset);
}

template<class Read>
std::optional<std::uint32_t> ReadHandle(std::uint32_t address, std::uint32_t hash, int handle, Read read) {
    if (!address || handle <= 0) return {};
    LeGoArray table{};
    if (!read(address, &table, sizeof table)
        || table.capacity < 4 || table.capacity > 4 * (1 << 20) || table.capacity % 4) return {};
    const auto index = (hash & 0x7FFFFFFFu) % (table.capacity / 4);
    const auto bucketAddress = AddAddress(table.data, index * 4);
    std::uint32_t bucket = 0;
    if (!bucketAddress || !read(*bucketAddress, &bucket, sizeof bucket) || !bucket) return {};
    LeGoArray pairs{};
    if (!read(bucket, &pairs, sizeof pairs) || pairs.count <= 0 || pairs.count > 4096
        || pairs.count > pairs.capacity || pairs.count % 2) return {};
    struct Pair { int key; std::uint32_t value; };
    static_assert(sizeof(Pair) == 8);
    for (int i = 0; i < pairs.count / 2; ++i) {
        const auto candidate = AddAddress(pairs.data, sizeof(Pair) * i);
        Pair pair{};
        if (!candidate || !read(*candidate, &pair, sizeof pair)) return {};
        if (pair.key == handle) return pair.value;
    }
    return {};
}

template<class Read>
std::optional<std::vector<int>> ReadArray(std::uint32_t address, Read read) {
    LeGoArray table{};
    if (!address || !read(address, &table, sizeof table) || table.count < 0
        || table.count > 4096 || table.count > table.capacity) return {};
    std::vector<int> values(table.count);
    if (!values.empty() && (!table.data || !read(table.data, values.data(), values.size() * sizeof(int)))) return {};
    return values;
}

} // namespace QuestBook::Native
