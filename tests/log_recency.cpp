#include "../src/log_recency.hpp"

#include <cstdlib>
#include <vector>

using namespace QuestBook;

void Check(bool value) {
    if (!value) std::abort();
}

int main() {
    Recency recency;
    int original = 0, added = 0, completed = 0;
    recency.Record(&added, 0, 1);
    recency.Record(&original, 7, 8);
    recency.Record(&added, 1, 1); // Native duplicate rejection.
    recency.Record(&completed, 4, 5);

    struct Topic {
        const void* id;
        Activity activity;
    };
    std::vector<Topic> current{{&added, recency.Get(&added)}, {&original, recency.Get(&original)}};
    std::vector<Topic> done{{&completed, recency.Get(&completed)}};
    MostRecentFirst(current);
    Check(current[0].id == &original && current[0].activity.unread);
    Check(done[0].activity.order > current[0].activity.order);

    recency.Read(&original);
    Check(!recency.Get(&original).unread && recency.Get(&original).order == current[0].activity.order);
    recency.Record(&original, 8, 9);
    Check(recency.Get(&original).unread && recency.Get(&original).order > done[0].activity.order);

    recency.Clear();
    current = {{&added, recency.Get(&added)}, {&original, recency.Get(&original)}};
    MostRecentFirst(current);
    Check(current[0].id == &added && !current[0].activity.unread && current[0].activity.order == 0);
    Check(recency.Get(&completed).order == 0);

    // Post-load opening is not an event. Unobserved restored topics and
    // native cards are old/read even if their game state is already active.
    Check(!recency.GetNative(NativeKind::Bestiary, 414).unread);
    Check(!recency.GetNative(NativeKind::Bounty, 551).unread);
    recency.PrimeNative(NativeKind::Bestiary, 414, NativeRevision::Discovered);
    recency.PrimeNative(NativeKind::Bounty, 551, NativeRevision::Ready);
    recency.RecordNative(NativeKind::Bestiary, 414, NativeRevision::Discovered); // another copy of a known book
    recency.RecordNative(NativeKind::Bounty, 551, NativeRevision::Ready); // repeated notification after restore
    Check(!recency.GetNative(NativeKind::Bestiary, 414).unread);
    Check(!recency.GetNative(NativeKind::Bounty, 551).unread);
    recency.RecordStatus(&completed, 2, 2);
    Check(!recency.Get(&completed).unread);

    recency.RecordStatus(&completed, 1, 2); // success without AddEntry
    const auto completion = recency.Get(&completed);
    Check(completion.unread);
    recency.RecordNative(NativeKind::Bestiary, 20, NativeRevision::Discovered);
    recency.RecordNative(NativeKind::Bounty, 20, NativeRevision::Discovered);
    const auto bounty = recency.GetNative(NativeKind::Bounty, 20);
    const auto creature = recency.GetNative(NativeKind::Bestiary, 20);
    Check(bounty.unread && creature.unread && completion.order < creature.order && creature.order < bounty.order);
    recency.ReadNative(NativeKind::Bounty, 20);
    recency.RecordNative(NativeKind::Bounty, 20, NativeRevision::Discovered);
    Check(recency.GetNative(NativeKind::Bounty, 20).order == bounty.order);
    Check(!recency.GetNative(NativeKind::Bounty, 20).unread);
    Check(recency.GetNative(NativeKind::Bestiary, 20).unread);

    recency.RecordNative(NativeKind::Bounty, 20, NativeRevision::Ready);
    recency.PrimeNative(NativeKind::Bounty, 20, NativeRevision::Ready);
    const auto ready = recency.GetNative(NativeKind::Bounty, 20);
    Check(ready.unread && ready.order > bounty.order);
    recency.RecordNative(NativeKind::Bounty, 20, NativeRevision::Ready);
    Check(recency.GetNative(NativeKind::Bounty, 20).order == ready.order);
    recency.RecordNative(NativeKind::Bounty, 20, NativeRevision::Discovered);
    Check(recency.GetNative(NativeKind::Bounty, 20).order == ready.order);

    // Native sorting does not change identities, and latest need not be row 0.
    std::array<std::vector<Topic>, 6> tabs;
    tabs[1] = {{&completed, completion}};
    tabs[4] = {{nullptr, creature}};
    tabs[5] = {{nullptr, {}}, {nullptr, ready}, {nullptr, {}}};
    LatestUnread<decltype(tabs)> next;
    for (int i = 0; i < 6; ++i) next.Search(tabs, i);
    Check(next.Get() && next.Get()->tab == 5 && next.Get()->row == 1);
    recency.ReadNative(NativeKind::Bounty, 20);
    std::swap(tabs[5][0], tabs[5][1]); // reorder (ready before active)
    tabs[5][0].activity = recency.GetNative(NativeKind::Bounty, 20);
    LatestUnread<decltype(tabs)> afterRead;
    for (int i = 0; i < 6; ++i) afterRead.Search(tabs, i);
    Check(afterRead.Get() && afterRead.Get()->tab == 4 && afterRead.Get()->row == 0);
    recency.Clear();
    Check(!recency.Get(&completed).unread && !recency.GetNative(NativeKind::Bestiary, 20).unread);
    Check(!recency.GetNative(NativeKind::Bounty, 20).unread);

    Check(NativeArrayIndex(0, 3, 5, 2) == 4);
    Check(NativeArrayIndex(2, 3, 5, 2) == 2);
    Check(NativeArrayIndex(1, 3, 3, 0) == 1);
    Check(!NativeArrayIndex(3, 3, 5, 2));
    Check(!NativeArrayIndex(0, 4, 5, 2)); // schema mismatch: fail closed
    Check(!NativeArrayIndex(0, 1, -1, 0));
    Check(!NativeArrayIndex(0, 1, 5, 6));
}
