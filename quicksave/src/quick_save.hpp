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
public:
    bool First(const void* active) {
        const bool first = active && active != open;
        open = active;
        return first;
    }
    void Reset() { open = nullptr; }
};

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

inline std::optional<int> NextSlot(const std::vector<Slot>& menuOrder,
                                   const std::optional<Checkpoint>& checkpoint,
                                   std::optional<int> pending) {
    if (menuOrder.empty()) return std::nullopt;
    const auto find = [&](int id) {
        return std::find_if(menuOrder.begin(), menuOrder.end(), [=](const Slot& s) { return s.id == id; });
    };
    if (pending) {
        const auto retry = find(*pending);
        // Keep a failed attempt on exactly the same slot. If a partial write
        // made the slot unreadable, stop rather than rotate past it.
        if (retry != menuOrder.end())
            return retry->kind == Slot::Kind::Unknown ? std::nullopt : pending;
    }
    auto anchor = menuOrder.end();
    if (checkpoint) {
        const auto i = find(checkpoint->id);
        if (i != menuOrder.end() && i->kind == Slot::Kind::Saved && i->stamp == checkpoint->stamp) anchor = i;
    }
    if (anchor == menuOrder.end()) {
        for (auto i = menuOrder.begin(); i != menuOrder.end(); ++i)
            if (i->kind == Slot::Kind::Saved
                && (anchor == menuOrder.end() || !NewerOnDisk(anchor->stamp, i->stamp)))
                anchor = i;
    }
    auto next = anchor == menuOrder.end() ? menuOrder.begin() : anchor + 1;
    if (next == menuOrder.end()) next = menuOrder.begin();
    // A corrupted or inaccessible slot is not an empty slot. Never overwrite
    // it automatically; manual Save remains available.
    return next->kind == Slot::Kind::Unknown ? std::nullopt : std::optional<int>{next->id};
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
    std::optional<int> pending;
    std::uint64_t nextAllowed = 0;
    bool busy = false;

    bool CanStart(std::uint64_t now, bool freshPress) const {
        return freshPress && !busy && now >= nextAllowed;
    }
    void Begin(int id) { pending = id; busy = true; }
    bool Finish(std::uint64_t now, int id, const SaveStamp& before, const SaveStamp& after) {
        busy = false;
        nextAllowed = now + 750;
        if (pending != id || !VerifiedWrite(before, after)) return false;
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
