#include "../src/journal_input.hpp"

using QuestBook::JournalInput::AllowsHiddenToggle;
using QuestBook::JournalInput::Route;
using QuestBook::JournalInput::RouteKey;

// The first logical action governs closing; a secondary journal binding on a
// navigation key does not make the custom menu disappear.
static_assert(RouteKey(false, true, true, false, false) == Route::NativeClose);
static_assert(RouteKey(false, false, true, false, false) == Route::Panel);
static_assert(RouteKey(true, false, true, false, false) == Route::NativeClose);
static_assert(RouteKey(true, false, true, false, true) == Route::NativeClose);

// F6 remains hidden in both journal styles unless the user's first binding
// says F6 is the journal key; then both the engine and Win32 poll yield to close.
static_assert(RouteKey(false, false, true, true, false) == Route::HiddenToggle);
static_assert(RouteKey(false, false, true, true, true) == Route::HiddenToggle);
static_assert(RouteKey(false, true, true, true, false) == Route::NativeClose);
static_assert(RouteKey(false, true, true, true, true) == Route::NativeClose);
static_assert(AllowsHiddenToggle(true, false));
static_assert(!AllowsHiddenToggle(true, true));

// Vanilla and Odyssee retain the native close route and no hidden F6 override.
static_assert(RouteKey(false, false, false, true, false) == Route::Panel);
static_assert(RouteKey(false, false, false, true, true) == Route::Native);
static_assert(RouteKey(false, true, false, true, false) == Route::NativeClose);
static_assert(!AllowsHiddenToggle(false, false));

int main() {}
