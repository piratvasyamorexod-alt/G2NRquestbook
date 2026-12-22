#include "quick_save.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <Windows.h>

namespace GOTHIC_NAMESPACE {
#if ENGINE == Engine_G2A
namespace {

namespace fs = std::filesystem;
using namespace G2NRQuickSave;

State rotation;
PhysicalPress uPress;
HWINEVENTHOOK focusWatcher = nullptr;
MenuVisit loadVisit, saveVisit;
fs::path activeProfile;

HWND ActiveGameWindow() {
    return hWndApp ? GetAncestor(hWndApp, GA_ROOT) : nullptr;
}

bool HasForeground() {
    const auto window = ActiveGameWindow(), foreground = GetForegroundWindow();
    return window && foreground && window == GetAncestor(foreground, GA_ROOT);
}

void Log(const std::string& message) {
    OutputDebugStringA(("G2NRQuickSave 0.1.3: " + message + "\n").c_str());
}

void CALLBACK TrackFocus(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD) {
    const auto window = ActiveGameWindow();
    if (!window || !hwnd || GetAncestor(hwnd, GA_ROOT) != window) uPress.Invalidate();
}

void WatchFocus() {
    static bool attempted = false;
    if (attempted) return;
    attempted = true;
    // Out-of-context foreground notifications are delivered to this game
    // thread. This also sees focus loss while native input polling pauses;
    // no keyboard hook, subclass, separate window or input injection.
    focusWatcher = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                  nullptr, TrackFocus, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (!focusWatcher) Log("foreground tracking unavailable");
}

// ZenGin supplies the save directory for the active GothicStarter profile.
// Its filename syntax can be relative to DIR_ROOT, including a leading
// separator that Win32 otherwise interprets as the current drive's root.
fs::path SaveProfile() {
    if (!zoptions) return {};
    const auto& configured = zoptions->GetDirString(DIR_SAVEGAMES);
    if (configured.IsEmpty()) return {};
    const auto& gameRoot = zoptions->GetDirString(DIR_ROOT);
    const auto base = gameRoot.IsEmpty() ? fs::path{} : fs::path(gameRoot.ToChar());
    const auto root = ResolveProfilePath(fs::path(configured.ToChar()), base);
    if (root.empty()) return {};
    const auto attributes = GetFileAttributesW(root.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) ? root : fs::path{};
}

fs::path NativeSlotPath(oCSavegameManager& manager, const fs::path& root, int id) {
    const auto native = manager.GetSlotDirName(id);
    if (native.IsEmpty()) return {};
    fs::path part(native.ToChar());
    // ZenGin can include the trailing directory separator in GetSlotDirName.
    if (!part.empty() && part.filename().empty()) part = part.parent_path();
    if (part.empty() || part.has_root_path() || part.has_parent_path() || part == L"." || part == L"..") return {};
    if (part.native().find_first_of(L"/\\:") != std::wstring::npos) return {};
    if (_wcsicmp(part.c_str(), L"current") == 0
        || (id > 0 && _wcsicmp(part.c_str(), L"quicksave") == 0)) return {};
    return root / part;
}

std::uint64_t Join(DWORD high, DWORD low) { return (std::uint64_t{high} << 32) | low; }

std::optional<FileStamp> Stat(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return FileStamp{};
        return std::nullopt;
    }
    if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return std::nullopt;
    return FileStamp{Join(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime),
                     Join(data.nFileSizeHigh, data.nFileSizeLow)};
}

std::optional<SaveStamp> SaveFiles(const fs::path& directory) {
    const auto info = Stat(directory / L"saveinfo.sav");
    const auto data = Stat(directory / L"savedat.sav");
    const auto head = Stat(directory / L"savehdr.sav");
    if (!info || !data || !head) return std::nullopt;
    return SaveStamp{*info, *data, *head};
}

bool Missing(DWORD error) { return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND; }

Slot InspectSlot(const fs::path& directory, int id, oCSavegameInfo& info) {
    Slot result{id, Slot::Kind::Unknown, {}};
    const auto flags = GetFileAttributesW(directory.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES) {
        if (Missing(GetLastError()) && !info.DoesSavegameExist()) result.kind = Slot::Kind::Empty;
        return result;
    }
    if (!(flags & FILE_ATTRIBUTE_DIRECTORY) || (flags & FILE_ATTRIBUTE_REPARSE_POINT)) return result;
    const auto stamp = SaveFiles(directory);
    if (!stamp) return result;
    result.stamp = *stamp;
    if (stamp->Complete() && info.DoesSavegameExist()) {
        result.kind = Slot::Kind::Saved;
        return result;
    }
    if (info.DoesSavegameExist()) return result;
    // A folder with any unrecognized payload isn't an unused slot. If native
    // created an empty directory on initialization that is still safe to use.
    std::error_code error;
    if (fs::is_empty(directory, error) && !error) result.kind = Slot::Kind::Empty;
    return result;
}

bool AllowedByOption(zCMenuItem& item) {
    // Native Activate applies the hide-if option. Recheck it without
    // depending on a stale activation of a menu that is currently closed.
    const auto& option = item.m_parHideIfOptionSet;
    const auto& section = item.m_parHideIfOptionSectionSet;
    if (option.IsEmpty()) return true;
    if (!zoptions) return false;
    const int value = zoptions->EntryExists(section, option.ToChar()) ? zoptions->ReadInt(section, option.ToChar(), 0) : 0;
    return value != item.m_parHideOnValue;
}

bool AvailableSaveRow(zCMenuItem& item) {
    // The inactive save menu hasn't run ScreenInit/Activate. Use the same
    // declared gameplay flags as GetIsSelectable, not transient view state.
    const int flags = item.m_parItemFlags;
    return item.GetIsVisible() && (flags & IT_SELECTABLE)
        && !(flags & (IT_DISABLED | IT_ONLY_OUT_GAME)) && AllowedByOption(item);
}

bool HasSlotCommand(zCMenuItem& item, const char* expected) {
    for (int i = 0; i < MAX_SEL_ACTIONS; ++i) {
        if (item.GetSelActionType(i) != SEL_ACTION_CLOSE) continue;
        const auto value = item.GetSelActionString(i);
        if (!value.IsEmpty() && _stricmp(value.ToChar(), expected) == 0) return true;
    }
    return false;
}

struct MenuSlot {
    Slot state;
    fs::path path;
};

std::vector<MenuSlot> VisibleSlots(CGameManager& manager, const fs::path& root) {
    auto* menu = manager.menu_save_savegame;
    auto* saves = manager.savegameManager;
    if (!menu || menu->mode != oCMenuSavegame::SAVE || !saves || !saves->initialized
        || menu->savegameManager != saves) return {};
    std::vector<MenuSlot> result;
    // itemID is the actual configured list for this save menu, available
    // without activating it. Resolve only declared items and require their
    // native visibility/selectability and ordinary save command.
    for (const auto& menuId : menu->itemID) {
        if (menuId.IsEmpty()) continue;
        auto* item = zCMenuItem::GetByName(menuId);
        if (!item || !AvailableSaveRow(*item) || !HasSlotCommand(*item, "SAVEGAME_SAVE")) continue;
        // The native helper applies the active engine slot range, including
        // changes made by the installed engine. Never guess a fixed count.
        const int id = menu->GetMenuItemSlotNr(item);
        if (id <= 0 || id >= saves->infoList.GetNum()) continue;
        auto* info = saves->GetSavegame(id); // unsigned bounds checked above
        if (!info || info->m_SlotNr != id) continue;
        if (std::any_of(result.begin(), result.end(), [=](const auto& s) { return s.state.id == id; })) continue;
        auto path = NativeSlotPath(*saves, root, id);
        if (!path.empty()) result.push_back({InspectSlot(path, id, *info), std::move(path)});
    }
    return result;
}

constexpr wchar_t cursorFile[] = L"G2NRQuickSave.cursor";
constexpr char stateVersion[] = "G2NRQS1";

std::optional<Checkpoint> ReadCheckpoint(const fs::path& root) {
    const auto path = root / cursorFile;
    const auto size = Stat(path);
    if (!size || !size->size || size->size > 320) return std::nullopt;
    std::ifstream input(path);
    std::string version;
    Checkpoint c{};
    auto& s = c.stamp;
    input >> version >> c.id >> s.info.time >> s.info.size >> s.data.time >> s.data.size >> s.head.time >> s.head.size;
    if (!input || version != stateVersion || c.id <= 0 || !s.Complete()) return std::nullopt;
    input >> std::ws;
    return input.eof() ? std::optional<Checkpoint>{c} : std::nullopt;
}

void PersistCheckpoint(const fs::path& root, const Checkpoint& c) {
    const auto path = root / cursorFile;
    const auto tmp = root / (std::wstring(cursorFile) + L"." + std::to_wstring(GetCurrentProcessId())
        + L"." + std::to_wstring(GetTickCount64()) + L".tmp");
    const auto& s = c.stamp;
    const auto record = std::string(stateVersion) + " " + std::to_string(c.id)
        + " " + std::to_string(s.info.time) + " " + std::to_string(s.info.size)
        + " " + std::to_string(s.data.time) + " " + std::to_string(s.data.size)
        + " " + std::to_string(s.head.time) + " " + std::to_string(s.head.size) + "\n";
    const auto file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD amount = 0;
    const bool success = WriteFile(file, record.data(), static_cast<DWORD>(record.size()), &amount, nullptr)
        && amount == record.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!success || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        DeleteFileW(tmp.c_str());
}

bool ScriptBindingUsesU() {
    if (!zoptions) return false;
    const zSTRING keys("KEYS");
    // These optional Archolos controls are read directly by script, not by
    // zCInput's logical binding table. Do not steal any configured U binding.
    constexpr const char* names[] = {"keyTorch", "keyKillSummon", "keyPassiveSummon",
        "keyAttackSummon", "keyAmbientVobs", "keyAcrobatic"};
    for (auto* name : names) {
        if (!zoptions->EntryExists(keys, name)) continue;
        const auto value = zoptions->ReadString(keys, name, "");
        if (!value.IsEmpty() && HasKey(value.ToChar(), KEY_U)) return true;
    }
    return false;
}

bool CanAskNative(CGameManager* manager) {
    if (!manager || manager != gameMan || !ogame || manager->gameSession != ogame
        || !player || !screen || !zrenderer || !zinput
        || manager->savegameManager != ogame->savegameManager || !manager->savegameManager
        || !manager->savegameManager->initialized || manager->exitGame || manager->exitSession
        || manager->introActive || manager->videoPlayInGame || ogame->IsOnPause()
        || ogame->inLoadSaveGame || ogame->loadNextLevel || zCMenu::GetActive() || !ogame->GetWorld()
        || player->GetHomeWorld() != ogame->GetWorld() || player->IsDead()
        || player->GetAttribute(NPC_ATR_HITPOINTS) <= 0
        || player->IsInGlobalCutscene() || zCCSCamera::playing > 0
        || player->inventory2.IsOpen() || player->GetInteractMob()
        || !oCInformationManager::GetInformationManager().HasFinished()
        || oCDocumentManager::GetDocumentManager().GetEnableHandleEvent()
        || (zCConsole::cur_console && zCConsole::cur_console->IsVisible())) return false;
    if (!HasForeground()) return false;
    for (auto* node = oCItemContainer::contList.GetNextInList(); node; node = node->GetNextInList()) {
        auto* container = node->GetData();
        if (container && container->IsOpen()) return false;
    }
    return true;
}

void Notify(const std::string& text) {
    if (screen) screen->PrintTimedCX(7100, zSTRING(text.c_str()), 2.0f, nullptr);
}

bool ModifiersHeld() {
    return ((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_SHIFT)) & 0x8000) != 0;
}

void Report(const std::string& message) {
    Log(message);
    Notify("QuickSave: " + message);
}

void PressU(CGameManager* manager) {
    if (!rotation.CanStart(GetTickCount64(), true) || !CanAskNative(manager)) return;
    if (zinput->GetFirstBindedLogicalKey(KEY_U) || ScriptBindingUsesU()) {
        Report("U already bound");
        return;
    }
    int saveAllowed = 0;
    // Stock F5 reads this out-parameter; current Archolos also rewrites it
    // to enforce its own script restrictions. Never save around it.
    manager->MenuEnabled(saveAllowed);
    if (!saveAllowed) {
        Report("saving blocked by game");
        return;
    }

    const auto profile = SaveProfile();
    if (profile.empty()) {
        Report("active save folder not found");
        return;
    }
    if (activeProfile != profile) {
        activeProfile = profile;
        rotation.ChangeProfile(ReadCheckpoint(profile));
    }
    const auto visible = VisibleSlots(*manager, profile);
    if (visible.empty()) {
        Report("no ordinary slots in save menu");
        return;
    }
    std::vector<Slot> slots;
    for (const auto& slot : visible) slots.push_back(slot.state);
    const auto id = NextSlot(slots, rotation.checkpoint, rotation.pending);
    if (!id) {
        Report("next slot unreadable; not overwritten");
        return;
    }
    const auto target = std::find_if(visible.begin(), visible.end(), [&](const auto& s) { return s.state.id == *id; });
    if (target == visible.end() || target->state.kind == Slot::Kind::Unknown) return;

    rotation.Begin(*id, LatestOrdinarySave(slots, rotation.checkpoint, rotation.pending));
    // Exactly the stock F5 operation, with an ordinary slot instead of 0:
    // screenshot + named slot + world/globals + native and Union callbacks.
    // Includes Archolos' save gate, PermMem, and other plugins' sidecars.
    manager->Write_Savegame(*id);
    const auto after = SaveFiles(target->path);
    const bool verified = rotation.Finish(GetTickCount64(), *id, target->state.stamp,
                                          after.value_or(SaveStamp{}));
    if (verified) {
        PersistCheckpoint(profile, *rotation.checkpoint);
        Report("slot " + std::to_string(*id));
    } else {
        Report("save not confirmed");
    }
}

void __cdecl PollQuickSaveInput();
auto PollQuickSaveInputHook = Union::CreateHook(
    reinterpret_cast<void*>(0x007A55C0), &PollQuickSaveInput, Union::HookType::Hook_Detours);

bool PhysicalUDown() {
    const auto vk = MapVirtualKeyW(KEY_U, MAPVK_VSC_TO_VK_EX);
    return vk && (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000);
}

void __cdecl PollQuickSaveInput() {
    // Don't arm a press that was made in a dialogue or menu that the native
    // input chain closes before returning to us.
    const bool downBefore = zinput && (zinput->KeyPressed(KEY_U) || PhysicalUDown());
    const bool blockedBefore = zCMenu::GetActive() || (downBefore && !CanAskNative(gameMan));
    PollQuickSaveInputHook();
    if (!zinput || !HasForeground()) {
        uPress.Invalidate();
        return;
    }
    WatchFocus();
    static bool announced = false;
    const auto active = zCMenu::GetActive();
    if (!announced && gameMan && screen && !active && ogame && player
        && !ogame->inLoadSaveGame && !ogame->loadNextLevel) {
        announced = true;
        Log("plugin mounted; native input is running");
        if (focusWatcher) Notify("QuickSave 0.1.3: U");
        else Notify("QuickSave 0.1.3: U unavailable (focus tracking)");
    }
    if (!focusWatcher) return;

    // GetInput finishes the native callback chain and polls DirectInput.
    // U no longer depends on reaching CGameManager::HandleEvent or reading
    // (and clearing) a KeyToggled flag which other callbacks can consume.
    const bool nativeDown = zinput->KeyPressed(KEY_U) != 0;
    const bool down = nativeDown || PhysicalUDown();
    const bool eligible = down && !blockedBefore && !active && !rotation.busy
        && !ModifiersHeld() && CanAskNative(gameMan);
    uPress.Observe(down, eligible);
    if (!nativeDown || !uPress.Take()) return;
    try {
        PressU(gameMan);
    } catch (const std::exception&) {
        if (rotation.busy && rotation.pending) rotation.Finish(GetTickCount64(), rotation.pending->id, {}, {});
        Report("could not inspect or verify save");
    }
}

struct MenuContext {
    oCMenuSavegame* menu;
    MenuVisit& visit;
    bool load;

    const char* Command() const { return load ? "SAVEGAME_LOAD" : "SAVEGAME_SAVE"; }
};

std::optional<MenuContext> RecognizeSaveLoadMenu(zCMenu* menu) {
    if (!gameMan || !menu) return std::nullopt;
    if (menu == gameMan->menu_load_savegame && gameMan->menu_load_savegame->mode == oCMenuSavegame::LOAD)
        return MenuContext{gameMan->menu_load_savegame, loadVisit, true};
    if (menu == gameMan->menu_save_savegame && gameMan->menu_save_savegame->mode == oCMenuSavegame::SAVE)
        return MenuContext{gameMan->menu_save_savegame, saveVisit, false};
    return std::nullopt;
}

bool ActiveMenuIsReady(const MenuContext& c) {
    const auto* menu = c.menu;
    const auto* saves = menu->savegameManager;
    const int count = menu->m_listItems.GetNum();
    return zCMenu::GetActive() == menu && menu->m_screenInitDone
        && saves && saves == gameMan->savegameManager && saves->initialized
        && count > 0 && count <= MAX_ITEMS;
}

std::optional<int> NativeMenuSlot(const MenuContext& c, zCMenuItem* item) {
    if (!item || !item->GetIsVisible() || !item->GetIsSelectable()
        || !AllowedByOption(*item) || !HasSlotCommand(*item, c.Command())) return std::nullopt;
    const int id = c.menu->GetMenuItemSlotNr(item);
    auto& saves = *c.menu->savegameManager;
    if (id < (c.load ? 0 : 1) || id >= saves.infoList.GetNum()) return std::nullopt;
    auto* info = saves.GetSavegame(id);
    if (!info || info->m_SlotNr != id
        || (c.load && (info->m_notCompatible || !info->DoesSavegameExist()))) return std::nullopt;
    return id;
}

bool SelectInitialSlot(const MenuContext& c) {
    auto* menu = c.menu;
    const bool load = c.load;
    if (!ActiveMenuIsReady(c)) return false;
    const auto root = SaveProfile();
    if (root.empty()) { Log("save/load menu: active save folder not found"); return false; }
    auto& saves = *menu->savegameManager;
    const auto retry = root == activeProfile ? rotation.pending : std::nullopt;
    std::vector<Slot> candidates;
    std::vector<zCMenuItem*> items;
    // The engine has built the real rows and applied save compatibility
    // checks. SAVE doesn't see the engine quick slot; LOAD only sees it
    // where it is genuinely present and usable in the active menu.
    for (int i = 0; i < menu->m_listItems.GetNum(); ++i) {
        auto* item = menu->m_listItems[i];
        const auto nativeSlot = NativeMenuSlot(c, item);
        if (!nativeSlot) continue;
        const int id = *nativeSlot;
        auto* info = saves.GetSavegame(id);
        if (!info) continue;
        const auto directory = NativeSlotPath(saves, root, id);
        if (directory.empty()) continue;
        auto slot = InspectSlot(directory, id, *info);
        if (load && (slot.kind != Slot::Kind::Saved
            || (retry && retry->id == id && retry->rejected && slot.stamp == *retry->rejected))) continue;
        candidates.push_back(std::move(slot));
        items.push_back(item);
    }
    const auto previous = menu->GetSelectedSlot();
    const auto chosen = load ? LatestSavedSlot(candidates, previous) : NextSlot(candidates,
        root == activeProfile ? rotation.checkpoint : ReadCheckpoint(root), retry, false);
    if (!chosen) { Log(load ? "load menu: no complete compatible native slots" : "save menu: no safe next slot"); return false; }
    const auto pos = std::find_if(candidates.begin(), candidates.end(),
        [&](const auto& slot) { return slot.id == *chosen; });
    if (pos == candidates.end()) return false;
    auto* item = items[static_cast<std::size_t>(pos - candidates.begin())];
    const int currentIndex = menu->m_mainSel;
    if (*chosen == previous && currentIndex >= 0 && currentIndex < menu->m_listItems.GetNum()
        && menu->m_listItems[currentIndex] == item) return false;
    if (!menu->SetActiveItem(item)) return false;
    // GetNumberOfActiveItem returns an ordinal within selectable entries.
    // Instead use the real row index set by the native SetActiveItem.
    const int index = menu->m_mainSel;
    if (index < 0 || index >= menu->m_listItems.GetNum() || menu->m_listItems[index] != item
        || menu->GetMenuItemSlotNr(item) != *chosen) return false;
    // Match native menu navigation, including the preview. Neither select
    // path calls Enter, modifies a title, loads a save or writes a save.
    CommitConfirmedRow({index, *chosen}, menu->m_selSlotItemIndex, menu->m_selSlot);
    menu->HandleSlotChange(previous);
    Log(std::string(load ? "load menu: latest slot " : "save menu: next slot ") + std::to_string(*chosen));
    return true;
}

void __fastcall SaveLoadScreenInit(oCMenuSavegame* menu, void* edx);
auto SaveLoadScreenInitHook = Union::CreateHook(
    SIGNATURE_OF(&oCMenuSavegame::ScreenInit), &SaveLoadScreenInit, Union::HookType::Hook_Detours);

void __fastcall SaveLoadScreenInit(oCMenuSavegame* menu, void* edx) {
    const bool wasInitialized = menu->m_screenInitDone != 0;
    SaveLoadScreenInitHook(menu, edx);
    const auto context = RecognizeSaveLoadMenu(menu);
    if (context && !wasInitialized && menu->m_screenInitDone)
        context->visit.Open(menu, menu->m_mainSel);
}

void __fastcall SaveLoadScreenDone(oCMenuSavegame* menu, void* edx);
auto SaveLoadScreenDoneHook = Union::CreateHook(
    SIGNATURE_OF(&oCMenuSavegame::ScreenDone), &SaveLoadScreenDone, Union::HookType::Hook_Detours);

void __fastcall SaveLoadScreenDone(oCMenuSavegame* menu, void* edx) {
    loadVisit.Close(menu);
    saveVisit.Close(menu);
    SaveLoadScreenDoneHook(menu, edx);
}

void __fastcall SaveLoadMenuFrame(zCMenu*, void*, int);
auto SaveLoadMenuFrameHook = Union::CreateHook(
    SIGNATURE_OF(&zCMenu::HandleFrame), &SaveLoadMenuFrame, Union::HookType::Hook_Detours);

void __fastcall SaveLoadMenuFrame(zCMenu* menu, void* edx, int render) {
    const auto c = RecognizeSaveLoadMenu(menu);
    if (c && ActiveMenuIsReady(*c)) {
        const bool inputAlreadyStarted = menu->m_exitState != zCMenu::NONE || menu->forcedSelAction
            || menu->eventOccured[MENU_EVENT_EXECUTE] || menu->eventOccured[MENU_EVENT_SEL_PREV]
            || menu->eventOccured[MENU_EVENT_SEL_NEXT];
        // Consume once per ScreenInit/ScreenDone, never on a frame, GO or
        // temporary focus change. The normal Run loop can set GO without
        // leaving the screen (e.g. save title editing/another menu action).
        if (c->visit.TakeInitial(menu, menu->m_mainSel, inputAlreadyStarted)) {
            try {
                c->visit.RecordSeed(menu, SelectInitialSlot(*c));
            } catch (const std::exception&) {
                Log("save/load menu: could not inspect save files");
            }
        }
    }
    SaveLoadMenuFrameHook(menu, edx, render);
}

int __fastcall SaveLoadMenuAction(zCMenu*, void*, zTMenuItemSelAction, const zSTRING&, zCMenuItem*);
auto SaveLoadMenuActionHook = Union::CreateHook(
    SIGNATURE_OF(&zCMenu::HandleSelAction), &SaveLoadMenuAction, Union::HookType::Hook_Detours);

int __fastcall SaveLoadMenuAction(zCMenu* menu, void* edx, zTMenuItemSelAction action,
                                 const zSTRING& command, zCMenuItem* forcedRow) {
    if (action == SEL_ACTION_CLOSE && menu && zCMenu::GetActive() == menu) {
        const auto c = RecognizeSaveLoadMenu(menu);
        if (c && !command.IsEmpty() && _stricmp(command.ToChar(), c->Command()) == 0) {
            // Enter's native HandleAction passes nullptr and takes the active
            // row. ForceSelAction may pass its exact clicked row. SetActiveItem
            // only changes the visual index; it does not refresh m_selSlot.
            // CGameManager::Menu later reads m_selSlot for BOTH load and save.
            const auto selected = ActiveMenuIsReady(*c) ? ResolveConfirmedRow<zCMenuItem>(
                menu->m_listItems.GetNum(), menu->m_mainSel, forcedRow,
                [&](int i) { return menu->m_listItems[i]; },
                [&](zCMenuItem* item) { return NativeMenuSlot(*c, item); }) : std::nullopt;
            if (selected) {
                CommitConfirmedRow(*selected, c->menu->m_selSlotItemIndex, c->menu->m_selSlot);
            } else if (c->visit.Seeded(menu)) {
                // A malformed/unavailable row cannot confirm our suggestion.
                // Stay in the menu instead of opening or overwriting another slot.
                if (menu->m_exitState == zCMenu::GO) menu->m_exitState = zCMenu::NONE;
                Log("save/load menu: invalid confirmed row; action not sent");
                return 0;
            }
        }
    }
    return SaveLoadMenuActionHook(menu, edx, action, command, forcedRow);
}

} // namespace
#endif
} // namespace GOTHIC_NAMESPACE
