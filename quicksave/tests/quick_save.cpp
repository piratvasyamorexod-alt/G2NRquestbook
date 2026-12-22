#include "quick_save.hpp"
#include <iostream>

using namespace G2NRQuickSave;

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x "\n"; return 1; } } while (false)

constexpr SaveStamp stamp(std::uint64_t time) {
    return {{time, 123}, {time, 320}, {time, 5}};
}

int main() {
    using K = Slot::Kind;
    const auto a = stamp(100), b = stamp(200), c = stamp(300);
    const std::vector<Slot> empty{{1,K::Empty,{}},{2,K::Empty,{}},{3,K::Empty,{}}};
    CHECK(NextSlot(empty, {}, {}) == 1);
    CHECK(NextSlot({}, {}, {}) == std::nullopt);
    const std::vector<Slot> some{{1,K::Saved,a},{2,K::Empty,{}},{3,K::Saved,b},{4,K::Empty,{}}};
    CHECK(NextSlot(some, {}, {}) == 4); // after newest existing normal save
    const std::vector<Slot> full{{1,K::Saved,a},{2,K::Saved,b},{3,K::Saved,c}};
    CHECK(NextSlot(full, {}, {}) == 1); // wraps and overwrites ordinary slot
    CHECK(NextSlot(full, Checkpoint{1,a}, {}) == 1); // newest manual save overrides older U cursor
    CHECK(NextSlot(full, Checkpoint{1,b}, {}) == 1); // stale checkpoint does not replace newer archives
    CHECK(NextSlot({{3,K::Saved,a},{1,K::Saved,a},{2,K::Empty,{}}}, Checkpoint{1,a}) == 2); // tie goes to exact verified U
    CHECK(NextSlot({{19,K::Empty,{}},{20,K::Saved,c},{1,K::Empty,{}},{0,K::Saved,stamp(400)}}) == 1);
    CHECK(NextSlot({{8,K::Empty,{}},{3,K::Saved,b},{4,K::Empty,{}},{1,K::Empty,{}}}) == 4); // by actual slot number
    CHECK(NextSlot({{0,K::Saved,c},{1,K::Empty,{}},{2,K::Empty,{}}}) == 1);
    CHECK(!NextSlot({{0,K::Saved,c}}));
    const std::vector<Slot> gaps{{2,K::Empty,{}},{4,K::Saved,b},{7,K::Empty,{}}};
    CHECK(NextSlot(gaps, {}, {}) == 7); // use visible menu slots, not max or sequential guessed IDs
    CHECK(NextSlot(gaps, {}, PendingWrite{2,Checkpoint{4,b},{}}) == 2); // retry failed slot if same anchor
    CHECK(NextSlot(gaps, {}, PendingWrite{2,Checkpoint{4,b},{}}, false) == 7); // manual opens normally
    const std::vector<Slot> unknown{{1,K::Unknown,{}},{2,K::Saved,b}};
    CHECK(NextSlot(unknown, {}, {}) == std::nullopt); // corrupted/unreadable isn't empty
    CHECK(NextSlot(unknown, {}, PendingWrite{1,Checkpoint{2,b},{}}) == std::nullopt);

    State state;
    CHECK(!state.CanStart(1000,false)); // held/repeated U has no fresh edge
    CHECK(state.CanStart(1000,true));
    state.Begin(1);
    CHECK(!state.CanStart(1010,true)); // nested input during native save
    CHECK(!state.Finish(1100,1,{},{})); // no files written
    CHECK(state.pending && state.pending->id == 1 && !state.checkpoint);
    CHECK(!state.CanStart(1849,true) && state.CanStart(1850,true));
    state.Begin(1);
    CHECK(state.Finish(1900,1,{},a));
    CHECK(!state.pending && state.checkpoint && state.checkpoint->id == 1);
    CHECK(!VerifiedWrite(a,a)); // stale files
    CHECK(!VerifiedWrite(a,{b.info,a.data,b.head})); // only metadata changed
    CHECK(!VerifiedWrite(a,{b.info,b.data,{}})); // missing native world header
    CHECK(!VerifiedWrite(a,{b.info,b.data,a.head})); // stale native world header
    CHECK(VerifiedWrite(a,b)); // ordinary overwriting works
    state.ChangeProfile(Checkpoint{3,c});
    CHECK(!state.pending && state.checkpoint->id == 3 && state.CanStart(0,true));
    CHECK(NextSlot(full,state.checkpoint, state.pending) == 1);
    state.ChangeProfile({});
    CHECK(!state.checkpoint && NextSlot(empty,state.checkpoint,state.pending) == 1);
    const auto partial = SaveStamp{c.info,c.data,a.head};
    state.Begin(2, Checkpoint{1,b});
    CHECK(!state.Finish(2000,2,a,partial));
    CHECK(state.pending && state.pending->rejected && *state.pending->rejected == partial);
    const std::vector<Slot> failed{{2,K::Saved,partial},{3,K::Empty,{}},{1,K::Saved,b}};
    CHECK(NextSlot(failed, state.checkpoint, state.pending) == 2);
    CHECK(NextSlot(failed, state.checkpoint, state.pending, false) == 2);
    const std::vector<Slot> manualAfterFailure{{2,K::Saved,partial},{3,K::Saved,c},{4,K::Empty,{}},{1,K::Saved,b}};
    CHECK(NextSlot(manualAfterFailure, state.checkpoint, state.pending) == 4);
    CHECK(NextSlot(manualAfterFailure, state.checkpoint, state.pending, false) == 4);
    const std::vector<Slot> manualInFailedSlot{{2,K::Saved,stamp(350)},{3,K::Empty,{}},{1,K::Saved,b}};
    CHECK(NextSlot(manualInFailedSlot, state.checkpoint, state.pending) == 3);

    CHECK(LatestSavedSlot(empty, 1) == std::nullopt);
    CHECK(LatestSavedSlot({{19,K::Saved,a},{3,K::Saved,c},{20,K::Saved,b}}, 19) == 3);
    CHECK(LatestSavedSlot({{0,K::Saved,c},{19,K::Saved,b}}, 19) == 0); // visible native quickslot can be loaded
    CHECK(LatestSavedSlot({{0,K::Unknown,c},{19,K::Saved,b}}, 0) == 19);
    CHECK(LatestSavedSlot({{3,K::Saved,a},{7,K::Saved,a}}, 7) == 7); // tied: retain current selection
    CHECK(LatestSavedSlot({{1,K::Saved,a},{2,K::Saved,{a.info,b.data,a.head}}}, 1) == 2);
    CHECK(LatestSavedSlot({{1,K::Saved,{c.info,{},c.head}},{2,K::Saved,b}}, 1) == 2);

    CHECK(LatestSavedSlot({{1,K::Saved,{c.info,a.data,a.head}},{2,K::Saved,b}}, 1) == 2); // title-only change
    PhysicalPress key;
    key.Observe(true,true);  // plugin started while U was held
    CHECK(!key.Take());
    key.Observe(false,true);
    key.Observe(true,true);
    CHECK(key.Take() && !key.Take());
    key.Observe(true,false); // native save temporarily blocks gameplay
    key.Observe(true,true);
    CHECK(!key.Take()); // still the same hold
    key.Observe(false,true);
    key.Observe(true,false); // U pressed in dialogue and held into world
    key.Observe(true,true);
    CHECK(!key.Take());
    key.Observe(false,true);
    key.Observe(true,true);
    key.Invalidate(); // lost focus between native poll and dispatch
    key.Observe(true,true);
    CHECK(!key.Take());
    key.Observe(false,true);
    key.Invalidate(); // U was pressed while focus was away
    key.Observe(true,true);
    CHECK(!key.Take());
    key.Observe(false,true);
    key.Observe(true,true);
    CHECK(key.Take());

    MenuVisit visit, otherVisit;
    int loadMenu = 0, saveMenu = 1, parentMenu = 2;
    CHECK(!visit.TakeInitial(&loadMenu, 1, false));
    visit.Open(&loadMenu, 1);
    CHECK(!visit.TakeInitial(nullptr, 1, false)); // nested/foreign frame
    CHECK(visit.TakeInitial(&loadMenu, 1, false));
    visit.RecordSeed(&loadMenu, true);
    CHECK(visit.Seeded(&loadMenu));
    CHECK(!visit.TakeInitial(&parentMenu, 1, false));
    CHECK(!visit.TakeInitial(&loadMenu, 5, false)); // changing focus does not re-open
    CHECK(!visit.TakeInitial(&loadMenu, 1, true)); // GO may be temporary
    CHECK(!visit.TakeInitial(&loadMenu, 5, false)); // after GO is cleared, no reseed
    visit.Close(&parentMenu);
    CHECK(visit.Seeded(&loadMenu));
    otherVisit.Open(&saveMenu, 0);
    CHECK(otherVisit.TakeInitial(&saveMenu, 0, false));
    CHECK(!visit.TakeInitial(&loadMenu, 5, false)); // nested save does not reset load
    visit.Close(&loadMenu);
    CHECK(!visit.Seeded(&loadMenu));
    visit.Open(&loadMenu, 5);
    CHECK(visit.TakeInitial(&loadMenu, 5, false)); // next actual ScreenInit
    visit.Open(&loadMenu, 5);
    CHECK(!visit.TakeInitial(&loadMenu, 3, false)); // early user navigation wins
    CHECK(!visit.TakeInitial(&loadMenu, 5, false));
    visit.Open(&loadMenu, 5);
    CHECK(!visit.TakeInitial(&loadMenu, 5, true)); // early activation wins
    CHECK(!visit.TakeInitial(&loadMenu, 5, false));

    // Stock CGameManager::Menu reads the cached slot on SAVEGAME_LOAD/SAVE.
    // The slot number and row index differ when there are label/hidden rows.
    struct Row { int slot; bool visible; bool saved; };
    Row label{-1,true,false}, latest{19,true,true}, old{3,true,true}, middle{9,true,true};
    Row hidden{2,false,true}, emptyRow{20,true,false}, quick{0,true,true}, outsider{13,true,true};
    const std::array<Row*, 8> rows{&label,&latest,&old,&hidden,&middle,&emptyRow,&quick,nullptr};
    const auto rowAt = [&](int i){ return rows.at(static_cast<std::size_t>(i)); };
    int nativeIndex = -1, nativeSlot = -1, loadCount = 0, saveCount = 0;
    const auto confirm = [&](int visualIndex, Row* explicitItem, bool load) {
        const auto choice = ResolveConfirmedRow<Row>(static_cast<int>(rows.size()), visualIndex,
            explicitItem, rowAt, [load](Row* item) -> std::optional<int> {
                if (!item->visible || item->slot < (load ? 0 : 1) || (load && !item->saved))
                    return std::nullopt;
                return item->slot;
            });
        if (!choice) return -1;
        CommitConfirmedRow(*choice, nativeIndex, nativeSlot);
        if (load) ++loadCount; else ++saveCount;
        return nativeSlot;
    };
    CommitConfirmedRow({1,19}, nativeIndex, nativeSlot); // latest highlighted
    CHECK(loadCount == 0 && saveCount == 0); // merely opening menu does nothing
    int visualIndex = 2;  // navigation changes active row, with the old cache untouched
    CHECK(nativeSlot == 19);
    CHECK(confirm(visualIndex,nullptr,true) == 3 && nativeIndex == 2 && loadCount == 1);
    CommitConfirmedRow({1,19}, nativeIndex, nativeSlot);
    CHECK(confirm(1,&middle,true) == 9 && nativeIndex == 4 && loadCount == 2); // click supplies its own row
    CHECK(confirm(6,nullptr,true) == 0 && nativeIndex == 6 && loadCount == 3);
    CHECK(confirm(1,nullptr,true) == 19 && nativeIndex == 1 && loadCount == 4); // no navigation
    CHECK(confirm(1,&outsider,true) == -1 && nativeSlot == 19 && loadCount == 4);
    CHECK(confirm(1,&hidden,true) == -1 && nativeSlot == 19 && loadCount == 4);
    CHECK(confirm(5,nullptr,true) == -1 && loadCount == 4); // empty not loadable
    CHECK(confirm(-1,nullptr,true) == -1 && loadCount == 4);
    CHECK(confirm(7,nullptr,true) == -1 && loadCount == 4);
    CommitConfirmedRow({5,20}, nativeIndex, nativeSlot); // Save suggests slot 20
    CHECK(saveCount == 0);
    CHECK(confirm(2,nullptr,false) == 3 && nativeIndex == 2 && saveCount == 1); // manual slot instead
    CHECK(confirm(5,&middle,false) == 9 && nativeIndex == 4 && saveCount == 2);
    CHECK(confirm(5,nullptr,false) == 20 && nativeIndex == 5 && saveCount == 3);
    CHECK(confirm(6,nullptr,false) == -1 && nativeSlot == 20 && saveCount == 3); // no slot 0 writes
    CHECK(confirm(0,nullptr,false) == -1 && nativeSlot == 20 && saveCount == 3);
#ifdef _WIN32
    using std::filesystem::path;
    const path gothic = LR"(F:\SteamLibrary\steamapps\common\Gothic II)";
    const path odyssee = gothic / L"Saves_ODYSSEE";
    CHECK(ResolveProfilePath(L"Saves_ODYSSEE", gothic) == odyssee);
    CHECK(ResolveProfilePath(LR"(\Saves_ODYSSEE)", gothic) == odyssee);
    CHECK(ResolveProfilePath(odyssee, L"C:\\Other") == odyssee);
    CHECK(ResolveProfilePath(LR"(G:\Games\Saves_Archolos)", gothic) == LR"(G:\Games\Saves_Archolos)");
    CHECK(ResolveProfilePath(LR"(F:Saves_ODYSSEE)", gothic).empty());
    CHECK(ResolveProfilePath(LR"(\Saves_ODYSSEE)", L"System").empty());
    CHECK(ResolveProfilePath({}, gothic).empty());
#endif

    CHECK(HasKey("1600", 22));
    CHECK(HasKey("19001600", 22));
    CHECK(!HasKey("0016",22));
    CHECK(!HasKey("Z600",22));
    CHECK(!HasKey("1900",22));
    return 0;
}
