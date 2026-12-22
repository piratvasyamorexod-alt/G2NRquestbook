#pragma once

namespace QuestBook::JournalInput {

enum class Route { Native, NativeClose, HiddenToggle, Panel };

constexpr bool AllowsHiddenToggle(bool archolos, bool firstBindingIsJournal) {
    return archolos && !firstBindingIsJournal;
}

constexpr Route RouteKey(bool escape, bool firstBindingIsJournal, bool archolos, bool f6, bool nativeMode) {
    // Stock oCMenu_Log maps only the *first* logical SCREEN_LOG binding to Escape.
    if (escape || firstBindingIsJournal) return Route::NativeClose;
    if (f6 && AllowsHiddenToggle(archolos, firstBindingIsJournal)) return Route::HiddenToggle;
    return nativeMode ? Route::Native : Route::Panel;
}

} // namespace QuestBook::JournalInput
