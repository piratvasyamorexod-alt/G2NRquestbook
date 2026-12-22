#include "quick_save.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <Windows.h>
#include <CommCtrl.h>

#pragma comment(lib, "Comctl32.lib")

namespace GOTHIC_NAMESPACE {
#if ENGINE == Engine_G2A
namespace {

namespace fs = std::filesystem;
using namespace G2NRQuickSave;

State rotation;
PhysicalPress uPress;
HWND focusWatcher = nullptr;
fs::path activeProfile;

HWND ActiveGameWindow() {
    return hWndApp ? GetAncestor(hWndApp, GA_ROOT) : nullptr;
}

bool HasForeground() {
    const auto window = ActiveGameWindow(), foreground = GetForegroundWindow();
    return window && foreground && window == GetAncestor(foreground, GA_ROOT);
}

LRESULT CALLBACK TrackFocus(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if ((message == WM_ACTIVATEAPP && !wp) || (message == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE)
        || message == WM_KILLFOCUS) uPress.Invalidate();
    if (message == WM_NCDESTROY) {
        uPress.Invalidate();
        RemoveWindowSubclass(hwnd, TrackFocus, id);
        if (focusWatcher == hwnd) focusWatcher = nullptr;
    }
    return DefSubclassProc(hwnd, message, wp, lp);
}

bool WatchFocus() {
    const auto window = ActiveGameWindow();
    if (window && focusWatcher == window) return true;
    if (focusWatcher) RemoveWindowSubclass(std::exchange(focusWatcher, nullptr), TrackFocus, 0);
    uPress.Invalidate();
    if (!window || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId()
        || !SetWindowSubclass(window, TrackFocus, 0, 0)) return false;
    focusWatcher = window;
    return true;
}

// The normal engine save directory is selected by the active GothicStarter
// profile. Do not cache settings from Gothic.ini or assume a shared "saves".
fs::path SaveProfile() {
    if (!zoptions) return {};
    const auto& configured = zoptions->GetDirString(DIR_SAVEGAMES);
    if (configured.IsEmpty()) return {};
    std::error_code error;
    auto root = fs::absolute(fs::path(configured.ToChar()), error).lexically_normal();
    if (error || root.empty()) return {};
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

bool AvailableSlotItem(zCMenuItem& item) {
    if (!item.GetIsVisible() || !item.GetIsSelectable()) return false;
    // The following native Activate call evaluates these option flags.
    // Apply the same rule now so it cannot hide a freshly chosen load row.
    const auto& option = item.m_parHideIfOptionSet;
    const auto& section = item.m_parHideIfOptionSectionSet;
    if (option.IsEmpty()) return true;
    if (!zoptions) return false;
    const int value = zoptions->EntryExists(section, option.ToChar()) ? zoptions->ReadInt(section, option.ToChar(), 0) : 0;
    return value != item.m_parHideOnValue;
}

bool HasSlotCommand(zCMenuItem& item, const char* expected) {
    for (int i = 0; i < MAX_SEL_ACTIONS; ++i) {
        if (item.GetSelActionType(i) == SEL_ACTION_CLOSE
            && _stricmp(item.GetSelActionString(i).ToChar(), expected) == 0) return true;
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
        if (!item || !AvailableSlotItem(*item) || !HasSlotCommand(*item, "SAVEGAME_SAVE")) continue;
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
        || !player || !screen || !zrenderer || !parser || !parser->compiled || !zinput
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

bool PressU(CGameManager* manager) {
    if (rotation.busy || !CanAskNative(manager) || ModifiersHeld()
        || zinput->GetFirstBindedLogicalKey(KEY_U) || ScriptBindingUsesU()
        || !zinput->KeyPressed(KEY_U)) return false;
    // Require both an engine U event and its toggle. The separate physical
    // edge sampler prevents re-armed toggles from repeats or focus changes.
    const bool fresh = zinput->KeyToggled(KEY_U) != 0;
    if (!rotation.CanStart(GetTickCount64(), fresh)) return false;
    int saveAllowed = 0;
    if (!manager->MenuEnabled(saveAllowed) || !saveAllowed) return false;

    const auto profile = SaveProfile();
    if (profile.empty()) return false;
    if (activeProfile != profile) {
        activeProfile = profile;
        rotation.ChangeProfile(ReadCheckpoint(profile));
    }
    const auto visible = VisibleSlots(*manager, profile);
    std::vector<Slot> slots;
    for (const auto& slot : visible) slots.push_back(slot.state);
    const auto id = NextSlot(slots, rotation.checkpoint, rotation.pending);
    if (!id) {
        Notify("QuickSave: no safe normal slot");
        return true;
    }
    const auto target = std::find_if(visible.begin(), visible.end(), [&](const auto& s) { return s.state.id == *id; });
    if (target == visible.end() || target->state.kind == Slot::Kind::Unknown) return false;

    rotation.Begin(*id);
    // Exactly the stock F5 operation, with an ordinary slot instead of 0:
    // screenshot + named slot + world/globals + native and Union callbacks.
    // Includes Archolos' save gate, PermMem, and other plugins' sidecars.
    manager->Write_Savegame(*id);
    const auto after = SaveFiles(target->path);
    const bool verified = rotation.Finish(GetTickCount64(), *id, target->state.stamp,
                                          after.value_or(SaveStamp{}));
    if (verified) {
        PersistCheckpoint(profile, *rotation.checkpoint);
        Notify("QuickSave: slot " + std::to_string(*id));
    } else {
        Notify("QuickSave: save not confirmed");
    }
    return true;
}

void __fastcall ObserveKeyboard(zCInput_Win32*, void*);
auto ObserveKeyboardHook = Union::CreateHook(
    SIGNATURE_OF(&zCInput_Win32::ProcessInputEvents), &ObserveKeyboard, Union::HookType::Hook_Detours);

void __fastcall ObserveKeyboard(zCInput_Win32* input, void* edx) {
    ObserveKeyboardHook(input, edx);
    if (input != zinput) return;
    if (!WatchFocus() || !HasForeground()) {
        uPress.Invalidate();
        return;
    }
    // Win32's high bit supplements the engine state when a wrapper clears
    // its DI pressed array during Alt+Tab or a modal change.
    const auto vk = MapVirtualKeyW(KEY_U, MAPVK_VSC_TO_VK_EX);
    const bool down = input->KeyPressed(KEY_U) || (vk && (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000));
    uPress.Observe(down, down && !rotation.busy && !ModifiersHeld() && CanAskNative(gameMan)
        && !input->GetFirstBindedLogicalKey(KEY_U));
}

int __fastcall HandleQuickSave(CGameManager*, void*, int);
auto HandleQuickSaveHook = Union::CreateHook(
    SIGNATURE_OF(&CGameManager::HandleEvent), &HandleQuickSave, Union::HookType::Hook_Detours);

int __fastcall HandleQuickSave(CGameManager* manager, void* edx, int key) {
    if (key == KEY_U && uPress.Take()) {
        try {
            if (PressU(manager)) return TRUE;
        } catch (const std::exception&) {
            // Path/conversion or allocation failure cannot escape into ZenGin.
            if (rotation.busy) rotation.Finish(GetTickCount64(), rotation.pending.value_or(-1), {}, {});
        }
    }
    return HandleQuickSaveHook(manager, edx, key);
}

void SelectLatestLoadSlot(oCMenuSavegame* menu) {
    if (!menu || menu->mode != oCMenuSavegame::LOAD || !gameMan
        || menu != gameMan->menu_load_savegame || zCMenu::GetActive() != menu || !menu->m_screenInitDone
        || !menu->savegameManager || menu->savegameManager != gameMan->savegameManager
        || !menu->savegameManager->initialized || menu->m_listItems.GetNum() > MAX_ITEMS) return;
    const auto root = SaveProfile();
    if (root.empty()) return;
    auto& saves = *menu->savegameManager;
    std::vector<Slot> candidates;
    std::vector<zCMenuItem*> items;
    // At ScreenInit return the engine has built the real rows and applied
    // save compatibility checks. No assumptions about slot count or index.
    for (int i = 0; i < menu->m_listItems.GetNum(); ++i) {
        auto* item = menu->m_listItems[i];
        if (!item || !AvailableSlotItem(*item)
            || !HasSlotCommand(*item, "SAVEGAME_LOAD")) continue;
        const int id = menu->GetMenuItemSlotNr(item);
        if (id < 0 || id >= saves.infoList.GetNum()) continue;
        auto* info = saves.GetSavegame(id);
        if (!info || info->m_SlotNr != id || info->m_notCompatible || !info->DoesSavegameExist()) continue;
        const auto directory = NativeSlotPath(saves, root, id);
        if (directory.empty()) continue;
        auto slot = InspectSlot(directory, id, *info);
        if (slot.kind == Slot::Kind::Saved) {
            candidates.push_back(std::move(slot));
            items.push_back(item);
        }
    }
    const auto previous = menu->GetSelectedSlot();
    const auto latest = LatestSavedSlot(candidates, previous);
    if (!latest || *latest == previous) return;
    const auto pos = std::find_if(candidates.begin(), candidates.end(),
        [&](const auto& slot) { return slot.id == *latest; });
    if (pos == candidates.end()) return;
    auto* item = items[static_cast<std::size_t>(pos - candidates.begin())];
    if (!menu->SetActiveItem(item)) return;
    // GetNumberOfActiveItem returns an ordinal among selectable entries,
    // not the raw list index. SetActiveItem has set m_mainSel natively.
    const int index = menu->m_mainSel;
    if (index < 0 || index >= menu->m_listItems.GetNum() || menu->m_listItems[index] != item
        || menu->GetMenuItemSlotNr(item) != *latest) return;
    // Mirror native oCMenuSavegame::HandleEvent's selection bookkeeping and
    // preview refresh. No synthetic keys, command, or Read_Savegame call.
    menu->m_selSlotItemIndex = index;
    menu->m_selSlot = *latest;
    menu->HandleSlotChange(previous);
}

void __fastcall OpenSaveMenu(oCMenuSavegame*, void*);
auto OpenSaveMenuHook = Union::CreateHook(
    SIGNATURE_OF(&oCMenuSavegame::ScreenInit), &OpenSaveMenu, Union::HookType::Hook_Detours);

void __fastcall OpenSaveMenu(oCMenuSavegame* menu, void* edx) {
    OpenSaveMenuHook(menu, edx);
    try {
        SelectLatestLoadSlot(menu);
    } catch (const std::exception&) {
        // Failure to rank files leaves the stock selection and menu usable.
    }
}

} // namespace
#endif
} // namespace GOTHIC_NAMESPACE
