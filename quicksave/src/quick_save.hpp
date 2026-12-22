#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace G2NRQuickSave {

inline std::filesystem::path ResolveProfilePath(const std::filesystem::path& configured,
                                               const std::filesystem::path& gameRoot) {
    if (configured.empty()) return {};
    if (configured.is_absolute()) return configured.lexically_normal();
    // Reject drive-relative C:foo: Windows would consult its per-drive cwd.
    // A ZenGin root-relative path is instead rooted under DIR_ROOT.
    if (configured.has_root_name() || !gameRoot.is_absolute()) return {};
    const auto relative = configured.relative_path();
    if (relative.empty()) return {};
    return (gameRoot / relative).lexically_normal();
}

class MenuVisit {
    const void* open = nullptr;
    int initialRow = -1;
    bool pending = false;
    bool seeded = false;
public:
    void Open(const void* menu, int row) {
        open = menu;
        initialRow = row;
        pending = menu != nullptr;
        seeded = false;
    }
    bool TakeInitial(const void* menu, int row, bool inputAlreadyStarted) {
        if (!menu || menu != open || !pending) return false;
        pending = false;
        return row == initialRow && !inputAlreadyStarted;
    }
    void RecordSeed(const void* menu, bool changed) {
        if (menu && menu == open && changed) seeded = true;
    }
    bool Seeded(const void* menu) const { return menu && menu == open && seeded; }
    void Close(const void* menu) { if (menu && menu == open) Open(nullptr, -1); }
};

struct ConfirmedRow {
    int index;
    int slot;
};

// Normal HandleAction uses the active row, while ForceSelAction may pass
// an explicit one. Neither path may substitute the disk-most-recent slot.
template<class Item, class RowAt, class NativeSlotFrom>
std::optional<ConfirmedRow> ResolveConfirmedRow(int count, int activeIndex, const Item* explicitRow,
                                                RowAt rowAt, NativeSlotFrom nativeSlotFrom) {
    const auto at = [&](int i) -> std::optional<ConfirmedRow> {
        if (i < 0 || i >= count) return std::nullopt;
        auto* item = rowAt(i);
        if (!item) return std::nullopt;
        const auto slot = nativeSlotFrom(item);
        if (!slot) return std::nullopt;
        return ConfirmedRow{i, *slot};
    };
    if (!explicitRow) return at(activeIndex);
    for (int i = 0; i < count; ++i) {
        if (rowAt(i) == explicitRow) return at(i);
    }
    return std::nullopt; // explicit but alien row; never substitute active row
}

inline void CommitConfirmedRow(ConfirmedRow row, int& nativeIndex, int& nativeSlot) {
    nativeIndex = row.index;
    nativeSlot = row.slot;
}

struct FileStamp {
    std::uint64_t time = 0;
    std::uint64_t size = 0;

    constexpr bool operator==(const FileStamp& b) const { return time == b.time && size == b.size; }
    constexpr bool operator!=(const FileStamp& b) const { return !(*this == b); }
};

struct SaveStamp {
    FileStamp info; // saveinfo.sav, committed by the outer manager write
    FileStamp data; // savedat.sav, committed by the game save
    FileStamp head; // savehdr.sav: native current world header

    constexpr bool Complete() const { return info.time && info.size && data.time && data.size && head.time && head.size; }
    constexpr bool operator==(const SaveStamp& b) const { return info == b.info && data == b.data && head == b.head; }
};

constexpr bool VerifiedWrite(const SaveStamp& before, const SaveStamp& after) {
    // The engine API returns void. Old files, partial writes and metadata-only
    // writes must never be treated as successful advances.
    return after.Complete() && before.info != after.info && before.data != after.data && before.head != after.head;
}

struct Slot {
    int id;
    enum class Kind { Empty, Saved, Unknown } kind;
    SaveStamp stamp;
};

inline bool NewerOnDisk(const SaveStamp& a, const SaveStamp& b) {
    // savedat.sav is game state. Plugins may write saveinfo.sav solely to
    // change the title, which must not move that slot to the top.
    return a.data.time > b.data.time;
}

inline std::optional<int> LatestSavedSlot(const std::vector<Slot>& menuOrder, int currentSelection) {
    const Slot* best = nullptr;
    for (const auto& slot : menuOrder) {
        if (slot.kind != Slot::Kind::Saved || !slot.stamp.Complete()) continue;
        if (!best || NewerOnDisk(slot.stamp, best->stamp)
            || (!NewerOnDisk(best->stamp, slot.stamp) && slot.id == currentSelection)) best = &slot;
    }
    return best ? std::optional<int>{best->id} : std::nullopt;
}

struct Checkpoint {
    int id;
    SaveStamp stamp;
};

struct PendingWrite {
    int id;
    std::optional<Checkpoint> priorLatest;
    std::optional<SaveStamp> rejected;
};

inline std::optional<Checkpoint> LatestOrdinarySave(const std::vector<Slot>& slots,
                                                     const std::optional<Checkpoint>& tiePreference,
                                                     const std::optional<PendingWrite>& pending = {}) {
    const Slot* best = nullptr;
    for (const auto& slot : slots) {
        if (slot.id <= 0 || slot.kind != Slot::Kind::Saved || !slot.stamp.Complete()) continue;
        if (pending && pending->id == slot.id && pending->rejected
            && slot.stamp == *pending->rejected) continue;
        const bool prefer = tiePreference && slot.id == tiePreference->id && slot.stamp == tiePreference->stamp;
        if (!best || NewerOnDisk(slot.stamp, best->stamp)
            || (!NewerOnDisk(best->stamp, slot.stamp) && prefer)) best = &slot;
    }
    return best ? std::optional<Checkpoint>{Checkpoint{best->id, best->stamp}} : std::nullopt;
}

inline std::optional<int> NextSlot(const std::vector<Slot>& slots,
                                   const std::optional<Checkpoint>& checkpoint = {},
                                   const std::optional<PendingWrite>& pending = {},
                                   bool retryFailed = true) {
    const auto anchor = LatestOrdinarySave(slots, checkpoint, pending);

    // Stay on the same target after an unverified U write. If the player
    // has since made a newer, complete manual save, its slot now anchors
    // the ring instead. Opening the manual menu never retries a write.
    const bool newerManual = anchor && pending && (!pending->priorLatest
        || NewerOnDisk(anchor->stamp, pending->priorLatest->stamp));
    if (retryFailed && pending && !newerManual) {
        auto slot = std::find_if(slots.begin(), slots.end(),
            [&](const Slot& s) { return s.id > 0 && s.id == pending->id; });
        if (slot != slots.end()) return slot->kind != Slot::Kind::Unknown
            ? std::optional<int>{slot->id} : std::nullopt;
    }
    const Slot* first = nullptr;
    const Slot* next = nullptr;
    for (const auto& slot : slots) {
        if (slot.id <= 0) continue;
        if (!first || slot.id < first->id) first = &slot;
        if (anchor && slot.id > anchor->id && (!next || slot.id < next->id)) next = &slot;
    }
    if (!next) next = first;
    // A corrupted or inaccessible slot is not an empty slot. Never overwrite
    // it automatically or move the manual selection onto it.
    if (!next || next->kind == Slot::Kind::Unknown) return std::nullopt;
    return next->id;
}

class PhysicalPress {
    bool waitRelease = true;
    bool wasDown = false;
    bool prepared = false;
public:
    void Invalidate() { waitRelease = true; prepared = false; }
    void Observe(bool down, bool eligible) {
        if (!down) {
            waitRelease = wasDown = prepared = false;
            return;
        }
        if (!eligible) prepared = false;
        else if (!wasDown && !waitRelease) prepared = true;
        wasDown = true;
    }
    bool Take() {
        const bool fire = prepared;
        prepared = false;
        return fire;
    }
};

struct State {
    std::optional<Checkpoint> checkpoint;
    std::optional<PendingWrite> pending;
    std::uint64_t nextAllowed = 0;
    bool busy = false;

    bool CanStart(std::uint64_t now, bool freshPress) const {
        return freshPress && !busy && now >= nextAllowed;
    }
    void Begin(int id, std::optional<Checkpoint> priorLatest = {}) {
        auto rejected = pending && pending->id == id ? pending->rejected : std::nullopt;
        pending = PendingWrite{id, priorLatest, rejected};
        busy = true;
    }
    bool Finish(std::uint64_t now, int id, const SaveStamp& before, const SaveStamp& after) {
        busy = false;
        nextAllowed = now + 750;
        if (!pending || pending->id != id) return false;
        if (!VerifiedWrite(before, after)) {
            if (after.Complete() && !(after == before)) pending->rejected = after;
            return false;
        }
        checkpoint = Checkpoint{id, after};
        pending.reset();
        return true;
    }
    void ChangeProfile(std::optional<Checkpoint> prior) {
        checkpoint = prior;
        pending.reset();
        nextAllowed = 0;
        busy = false;
    }
};

inline bool HasKey(std::string_view value, unsigned key) {
    const auto nibble = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + c - 'a';
        if (c >= 'A' && c <= 'F') return 10 + c - 'A';
        return -1;
    };
    for (std::size_t p = 0; p + 4 <= value.size(); p += 4) {
        const int a = nibble(value[p]), b = nibble(value[p + 1]),
                  c = nibble(value[p + 2]), d = nibble(value[p + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return false;
        if (static_cast<unsigned>((16 * a + b) | ((16 * c + d) << 8)) == key) return true;
    }
    return false;
}

} // namespace G2NRQuickSave
