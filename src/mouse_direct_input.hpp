#pragma once

#include <Windows.h>

namespace G2NRMouse {

inline bool ReleaseCurrent(void*** global) {
    auto* device = global ? *global : nullptr;
    if (!device) return false;
    auto** slots = *reinterpret_cast<void***>(device);
    if (!slots || !slots[8]) return false;
    using Unacquire = HRESULT (STDMETHODCALLTYPE*)(void*);
    return SUCCEEDED(reinterpret_cast<Unacquire>(slots[8])(device));
}

inline bool ReleaseGothicMouse() {
    // Gothic II 2.6 fix: the current IDirectInputDevice7A for the mouse.
    return ReleaseCurrent(reinterpret_cast<void***>(0x008D1D70));
}

} // namespace G2NRMouse
