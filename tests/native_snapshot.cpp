#include "../src/native_snapshot.hpp"

#include <array>
#include <cstdlib>
#include <cstring>

using namespace QuestBook::Native;
void Check(bool ok) { if (!ok) std::abort(); }

int main() {
    // Verified layout: table capacity is bytes, bucket count is elements,
    // handles/instance IDs are distinct from pointers to their live objects.
    std::array<unsigned char, 256> heap{};
    auto put = [&](auto address, auto value) {
        std::memcpy(heap.data() + address, &value, sizeof value);
    };
    auto read = [&](std::uint32_t address, void* out, std::size_t size) {
        if (!address || address >= heap.size() || size > heap.size() - address) return false;
        std::memcpy(out, heap.data() + address, size);
        return true;
    };
    put(4, LeGoArray{32, 16, 2});
    put(40, std::uint32_t{56}); // bucket 2
    put(56, LeGoArray{80, 8, 4});
    put(80, 112);
    put(84, std::uint32_t{1337});
    put(88, 444);
    put(92, std::uint32_t{120});
    put(120, LeGoArray{160, 4, 3});
    put(160, 45);
    put(164, 41);
    put(168, 50);
    Check(ReadHandle(4, 6, 444, read) == 120);
    Check(ReadHandle(4, 0x80000006u, 112, read) == 1337);
    Check(!ReadHandle(4, 6, 333, read));
    Check(!ReadHandle(4, 7, 444, read));
    Check(!ReadHandle(4, 6, 0, read));
    const auto array = ReadArray(120, read);
    Check(array && *array == std::vector<int>{45, 41, 50});

    put(56, LeGoArray{80, 8, 7}); // incomplete key/value pair
    Check(!ReadHandle(4, 6, 444, read));
    put(56, LeGoArray{UINT32_MAX - 2, 8, 4});
    Check(!ReadHandle(4, 6, 444, read));
    put(4, LeGoArray{UINT32_MAX - 2, 16, 2});
    Check(!ReadHandle(4, 6, 444, read));
    put(4, LeGoArray{32, 15, 2});
    Check(!ReadHandle(4, 6, 444, read));
    put(120, LeGoArray{252, 4, 3}); // truncated buffer
    Check(!ReadArray(120, read));
    put(120, LeGoArray{160, 5000, 5000});
    Check(!ReadArray(120, read));
    put(120, LeGoArray{0, 0, 0});
    Check(ReadArray(120, read)->empty());
}
