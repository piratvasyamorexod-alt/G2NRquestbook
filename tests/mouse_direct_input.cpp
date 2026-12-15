#include "../src/mouse_direct_input.hpp"

static void* lastDevice{};
static HRESULT nextResult = S_FALSE;
static unsigned calls{};

static HRESULT STDMETHODCALLTYPE Release(void* device) {
    lastDevice = device;
    ++calls;
    return nextResult;
}

int main() {
    static_assert(sizeof(void*) == 4);
    void* slots[9]{};
    slots[8] = reinterpret_cast<void*>(&Release);
    struct Device { void** vtable; } mouse{slots}, replacement{slots};
    auto* device = &mouse;
    const auto global = reinterpret_cast<void***>(&device);
    if (!G2NRMouse::ReleaseCurrent(global) || lastDevice != &mouse || calls != 1) return 1;
    device = &replacement;
    nextResult = E_FAIL;
    if (G2NRMouse::ReleaseCurrent(global) || lastDevice != &replacement || calls != 2) return 2;
    device = nullptr;
    if (G2NRMouse::ReleaseCurrent(global) || calls != 2) return 3;
    return 0;
}
