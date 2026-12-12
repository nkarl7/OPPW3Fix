// Keeps the game's input away from it while the settings menu is open, and
// lets Windows see Alt+F4 and the Windows key ([Keyboard] EnableAltF4,
// EnableWinKey): the game takes the keyboard in a DirectInput mode that hides
// them from Windows, so its cooperative level is adjusted.
//
// The game reads keyboard and controller only through DirectInput 8
// (it imports nothing else for input). DirectInput8Create is
// hooked through the exe's import table, so with a wrapper such as Xidi we
// wrap Xidi's objects and the wrapper itself is untouched. While the menu is
// open, device reads still go through (devices stay polled and buffers
// drained) but the game gets an idle state. After the menu closes, a device
// stays idle until everything on it is released, so the key or button that
// closed the menu does not reach the game.
#include "common.hpp"
#include "iat.hpp"
#include "overlay.hpp"
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <iterator>

namespace {
using DirectInput8Create_t = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
using CreateDevice_t = HRESULT(STDMETHODCALLTYPE*)(void*, REFGUID, void**, LPUNKNOWN);
using GetDeviceState_t = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, LPVOID);
using GetDeviceData_t = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
using SetCooperativeLevel_t = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, HWND, DWORD);

// Same slots in the A and W interfaces.
enum { kDI_CreateDevice = 3, kDev_GetDeviceState = 9, kDev_GetDeviceData = 10, kDev_SetCooperativeLevel = 13 };

// GUID_SysKeyboard (not linking dinput8.lib for one GUID).
constexpr GUID kSysKeyboard = { 0x6F1D2B61, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };

DirectInput8Create_t oDirectInput8Create = nullptr;

struct DiVtbl { void** vtbl; CreateDevice_t CreateDevice; };
DiVtbl g_di[4];
int g_diCount = 0;

struct DevVtbl {
    void** vtbl;
    GetDeviceState_t GetDeviceState;
    GetDeviceData_t GetDeviceData;
    SetCooperativeLevel_t SetCooperativeLevel;
};
DevVtbl g_dev[8];
int g_devCount = 0;

template <class T, size_t N> T* Find(T (&arr)[N], int count, void* obj) {
    void** vtbl = *reinterpret_cast<void***>(obj);
    for (int i = 0; i < count; ++i)
        if (arr[i].vtbl == vtbl) return &arr[i];
    return nullptr;
}

// Per device: idle until released, and the centre of its axes.
struct DevState { void* dev; bool idle; bool haveCentre; LONG centre[8]; };
DevState g_state[16];

DevState& State(void* dev) {
    for (auto& s : g_state) if (s.dev == dev) return s;
    for (auto& s : g_state) if (!s.dev) { s = { dev }; return s; }
    static DevState spare;
    spare = { dev };
    return spare;
}

// Data sizes of the standard formats.
constexpr DWORD kKeyboard = 256;
constexpr DWORD kMouse = sizeof(DIMOUSESTATE), kMouse2 = sizeof(DIMOUSESTATE2);
constexpr DWORD kJoy = sizeof(DIJOYSTATE), kJoy2 = sizeof(DIJOYSTATE2);
constexpr DWORD kJoyPov = offsetof(DIJOYSTATE, rgdwPOV), kJoyButtons = offsetof(DIJOYSTATE, rgbButtons);

bool AnyPressed(DWORD size, const BYTE* d) {
    auto any = [&](DWORD from, DWORD to) {
        for (DWORD i = from; i < to; ++i) if (d[i] & 0x80) return true;
        return false;
    };
    if (size == kKeyboard) return any(0, 256);
    if (size == kMouse || size == kMouse2) return any(offsetof(DIMOUSESTATE, rgbButtons), size);
    if (size == kJoy || size == kJoy2) {
        auto pov = reinterpret_cast<const DWORD*>(d + kJoyPov);
        for (int i = 0; i < 4; ++i) if (LOWORD(pov[i]) != 0xFFFF) return true;
        return any(kJoyButtons, kJoyButtons + (size == kJoy ? 32 : 128));
    }
    return false;
}

void MakeIdle(IDirectInputDevice8A* dev, DevState& s, DWORD size, BYTE* d) {
    if (size == kKeyboard || size == kMouse || size == kMouse2) { memset(d, 0, size); return; }
    if (size != kJoy && size != kJoy2) {
        static bool warned = false;
        if (!warned) { warned = true; spdlog::warn("Input: unknown device data size {}, not blocked", size); }
        return;
    }
    if (!s.haveCentre) {
        // The game sets each axis range itself; idle is the middle of it.
        for (int i = 0; i < 8; ++i) {
            DIPROPRANGE r{};
            r.diph.dwSize = sizeof(r);
            r.diph.dwHeaderSize = sizeof(DIPROPHEADER);
            r.diph.dwObj = i * sizeof(LONG); // lX, lY, lZ, lRx, lRy, lRz, slider 0, slider 1
            r.diph.dwHow = DIPH_BYOFFSET;
            s.centre[i] = SUCCEEDED(dev->GetProperty(DIPROP_RANGE, &r.diph))
                              ? static_cast<LONG>((static_cast<long long>(r.lMin) + r.lMax) / 2) : 0;
        }
        s.haveCentre = true;
    }
    memcpy(d, s.centre, sizeof(s.centre));
    memset(d + kJoyPov, 0xFF, 4 * sizeof(DWORD)); // POV centred
    memset(d + kJoyButtons, 0, size - kJoyButtons);
}

struct Keyboard { IDirectInputDevice8A* dev; HWND hwnd; DWORD gameFlags; bool set; };
Keyboard* FindKeyboard(void* dev);

// The keyboard is only the game's while its window is in front: typing in
// another window must not move the game's menus.
bool KeyboardInBackground(void* dev) {
    return FindKeyboard(dev) && g_hwnd && GetForegroundWindow() != g_hwnd;
}

HRESULT STDMETHODCALLTYPE hkGetDeviceState(IDirectInputDevice8A* dev, DWORD size, LPVOID data) {
    HRESULT hr = Find(g_dev, g_devCount, dev)->GetDeviceState(dev, size, data);
    if (FAILED(hr) || !data) return hr;
    if (KeyboardInBackground(dev)) { memset(data, 0, size); return hr; }
    DevState& s = State(dev);
    const bool open = overlay::IsOpen();
    if (open) s.idle = true;
    if (!s.idle) return hr;
    if (!open && !AnyPressed(size, static_cast<BYTE*>(data))) { s.idle = false; return hr; }
    MakeIdle(dev, s, size, static_cast<BYTE*>(data));
    return hr;
}

// ---- keyboard mode ----
Keyboard g_kbd[4];

Keyboard* FindKeyboard(void* dev) {
    for (auto& k : g_kbd) if (k.dev == dev) return &k;
    return nullptr;
}

DWORD KeyboardFlags(DWORD f) {
    // Exclusive mode (the game asks for it) keeps every key from Windows
    // except Ctrl+Alt+Del and Alt+Tab, so it is dropped if either key should
    // work; the other one is then blocked on its own: the Windows key by
    // DirectInput, Alt+F4 by the window hook (hooks_window.cpp).
    if (!g_cfg.enableAltF4 && !g_cfg.enableWinKey) return f;
    if (f & DISCL_EXCLUSIVE) f = (f & ~DISCL_EXCLUSIVE) | DISCL_NONEXCLUSIVE;
    if (g_cfg.enableWinKey) f &= ~DISCL_NOWINKEY;
    else f |= DISCL_NOWINKEY;
    return f;
}

HRESULT STDMETHODCALLTYPE hkSetCooperativeLevel(IDirectInputDevice8A* dev, HWND hwnd, DWORD flags) {
    auto orig = Find(g_dev, g_devCount, dev)->SetCooperativeLevel;
    Keyboard* k = FindKeyboard(dev);
    if (!k) return orig(dev, hwnd, flags);
    *k = { dev, hwnd, flags, true };
    const DWORD use = KeyboardFlags(flags);
    HRESULT hr = orig(dev, hwnd, use);
    spdlog::info("Input: keyboard mode {:#x} (game asked {:#x}){}", use, flags, FAILED(hr) ? ", failed" : "");
    if (FAILED(hr) && use != flags) hr = orig(dev, hwnd, flags); // keep the game working
    return hr;
}

HRESULT STDMETHODCALLTYPE hkGetDeviceData(IDirectInputDevice8A* dev, DWORD size, LPDIDEVICEOBJECTDATA data,
                                          LPDWORD count, DWORD flags) {
    HRESULT hr = Find(g_dev, g_devCount, dev)->GetDeviceData(dev, size, data, count, flags);
    if (SUCCEEDED(hr) && count && (overlay::IsOpen() || KeyboardInBackground(dev))) *count = 0; // drained, not delivered
    return hr;
}

void HookDeviceVtbl(void* dev) {
    if (Find(g_dev, g_devCount, dev)) return;
    if (g_devCount == (int)std::size(g_dev)) { spdlog::warn("Input: too many device types, not all hooked"); return; }
    DevVtbl& o = g_dev[g_devCount];
    o.vtbl = *reinterpret_cast<void***>(dev);
    o.GetDeviceState = PatchVtable(dev, kDev_GetDeviceState, hkGetDeviceState);
    o.GetDeviceData = PatchVtable(dev, kDev_GetDeviceData, hkGetDeviceData);
    o.SetCooperativeLevel = PatchVtable(dev, kDev_SetCooperativeLevel, hkSetCooperativeLevel);
    if (!o.GetDeviceState || !o.GetDeviceData || !o.SetCooperativeLevel) return; // vtable already ours (should not happen)
    ++g_devCount;
    spdlog::debug("Input: device vtable {} hooked", (void*)o.vtbl);
}

HRESULT STDMETHODCALLTYPE hkCreateDevice(void* di, REFGUID guid, void** out, LPUNKNOWN outer) {
    HRESULT hr = Find(g_di, g_diCount, di)->CreateDevice(di, guid, out, outer);
    if (SUCCEEDED(hr) && out && *out) {
        if (IsEqualGUID(guid, kSysKeyboard) && !FindKeyboard(*out))
            for (auto& k : g_kbd)
                if (!k.dev) { k = { static_cast<IDirectInputDevice8A*>(*out) }; break; }
        HookDeviceVtbl(*out);
    }
    return hr;
}

HRESULT WINAPI hkDirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid, LPVOID* out, LPUNKNOWN outer) {
    HRESULT hr = oDirectInput8Create(inst, ver, iid, out, outer);
    if (SUCCEEDED(hr) && out && *out && !Find(g_di, g_diCount, *out) && g_diCount < (int)std::size(g_di)) {
        DiVtbl& o = g_di[g_diCount];
        o.vtbl = *reinterpret_cast<void***>(*out);
        if ((o.CreateDevice = PatchVtable(*out, kDI_CreateDevice, hkCreateDevice))) ++g_diCount;
        spdlog::info("Input: DirectInput hooked (the menu blocks game input while open)");
    }
    return hr;
}
} // namespace

namespace hooks {
// After EnableAltF4 / EnableWinKey change: set the keyboard's mode again.
void ApplyKeyboardMode() {
    for (auto& k : g_kbd) {
        if (!k.dev || !k.set) continue;
        auto orig = Find(g_dev, g_devCount, k.dev)->SetCooperativeLevel;
        const DWORD use = KeyboardFlags(k.gameFlags);
        k.dev->Unacquire(); // the mode can only change while not acquired
        HRESULT hr = orig(k.dev, k.hwnd, use);
        k.dev->Acquire();
        spdlog::info("Input: keyboard mode {:#x} (game asked {:#x}){}", use, k.gameFlags, FAILED(hr) ? ", failed" : "");
    }
}

void InstallInput() {
    oDirectInput8Create = (DirectInput8Create_t)HookImport("DINPUT8.dll", "DirectInput8Create", (void*)hkDirectInput8Create);
    if (!oDirectInput8Create) spdlog::warn("Input: DirectInput8Create import not found; the menu cannot block game input");
}
} // namespace hooks
