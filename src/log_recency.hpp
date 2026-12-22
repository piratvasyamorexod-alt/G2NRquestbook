#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace QuestBook {

struct Activity {
    std::uint64_t order = 0;
    bool unread = false;
};

enum class NativeKind : std::size_t { Bestiary, Bounty };
enum class NativeRevision { Discovered = 1, Ready = 2 };

class Recency {
    struct NativeActivity {
        NativeRevision revision;
        Activity activity;
    };
    std::array<std::unordered_map<int, NativeActivity>, 2> native;
    Activity Fresh() { return {++counter, true}; }
    auto& For(NativeKind kind) { return native[static_cast<std::size_t>(kind)]; }
    const auto& For(NativeKind kind) const { return native[static_cast<std::size_t>(kind)]; }
    std::uint64_t counter = 0;
    std::unordered_map<const void*, Activity> topics;

public:
    void Record(const void* topic, int before, int after) {
        if (after > before && topic) topics[topic] = Fresh();
    }

    void RecordStatus(const void* topic, int before, int after) {
        if (before != after && topic) topics[topic] = Fresh();
    }

    void RecordNative(NativeKind kind, int instance, NativeRevision revision) {
        if (instance <= 0) return;
        auto& table = For(kind);
        const auto old = table.find(instance);
        if (old != table.end() && old->second.revision >= revision) return;
        table.insert_or_assign(instance, NativeActivity{revision, Fresh()});
    }

    void PrimeNative(NativeKind kind, int instance, NativeRevision revision) {
        if (instance <= 0) return;
        auto& table = For(kind);
        auto [item, inserted] = table.try_emplace(instance, NativeActivity{revision, {}});
        if (!inserted && item->second.revision < revision) item->second.revision = revision;
    }

    Activity GetNative(NativeKind kind, int instance) const {
        const auto& table = For(kind);
        const auto find = table.find(instance);
        return find == table.end() ? Activity{} : find->second.activity;
    }

    void ReadNative(NativeKind kind, int instance) {
        auto& table = For(kind);
        const auto find = table.find(instance);
        if (find != table.end()) find->second.activity.unread = false;
    }

    Activity Get(const void* topic) const {
        const auto item = topics.find(topic);
        return item == topics.end() ? Activity{} : item->second;
    }

    void Read(const void* topic) {
        const auto item = topics.find(topic);
        if (item != topics.end()) item->second.unread = false;
    }

    void ClearClassic() { topics.clear(); }

    void Clear() {
        ClearClassic();
        for (auto& table : native) table.clear();
        counter = 0;
    }
};

template<class Topic>
void MostRecentFirst(std::vector<Topic>& topics) {
    std::stable_sort(topics.begin(), topics.end(), [](const Topic& a, const Topic& b) {
        return a.activity.order > b.activity.order;
    });
}

struct Selection { int tab, row; };

template<class Topics>
class LatestUnread {
    std::uint64_t best = 0;
    std::optional<Selection> result;
public:
    void Search(const Topics& topics, int tab) {
        const auto& rows = topics[tab];
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const auto update = rows[i].activity;
            if (update.unread && update.order > best) {
                best = update.order;
                result = Selection{tab, i};
            }
        }
    }
    std::optional<Selection> Get() const { return result; }
};

// Both native menus read their sorted temporary array from the end. The
// Bounty list omits the completed suffix of that traversal; the viewer uses
// the same lookup for the visible prefix.
inline std::optional<int> NativeArrayIndex(int row, int visible, int arraySize, int completed) {
    constexpr int maxRecords = 4096;
    if (row < 0 || row >= visible || completed < 0 || completed > arraySize ||
        arraySize > maxRecords || visible != arraySize - completed) return {};
    return arraySize - 1 - row;
}

} // namespace QuestBook
