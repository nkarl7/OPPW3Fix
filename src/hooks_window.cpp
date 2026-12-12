#include "common.hpp"
#include "iat.hpp"

HWND g_hwnd = nullptr;

using CreateWindowExA_t = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using SetWindowLongA_t = LONG(WINAPI*)(HWND, int, LONG);
using SetWindowPos_t = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);

static CreateWindowExA_t oCreateWindowExA;
static SetWindowLongA_t oSetWindowLongA;
static SetWindowPos_t oSetWindowPos;

constexpr DWORD kBorderStyles = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME;
constexpr DWORD kBorderExStyles = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE;

static RECT MonitorRect(HWND hwnd) {
    MONITORINFO mi{ sizeof(mi) };
    HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY)
                        : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(mon, &mi);
    return mi.rcMonitor;
}

// Alt+F4 off ([Keyboard] EnableAltF4 = false) while the keyboard is not
// exclusive: swallow it before Windows turns it into a close request.
static WNDPROC g_gameProc = nullptr;
static LRESULT CALLBACK KeyFilterProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_SYSKEYDOWN && w == VK_F4 && !g_cfg.enableAltF4) return 0;
    return CallWindowProcA(g_gameProc, h, m, w, l);
}

static HWND WINAPI hkCreateWindowExA(DWORD exStyle, LPCSTR cls, LPCSTR name, DWORD style,
                                     int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    bool isMain = !parent && !(style & WS_CHILD) && !g_hwnd;
    if (isMain) {
        ResolveTargetResolution();
        hooks::PatchResolutionTable(); // before the game reads it for the device
    }
    if (isMain && g_cfg.borderless) {
        RECT r = MonitorRect(nullptr);
        if (w == CW_USEDEFAULT)
            spdlog::info("Main window: style {:#x} default size -> borderless {}x{}", style, r.right - r.left, r.bottom - r.top);
        else
            spdlog::info("Main window: style {:#x} {}x{} -> borderless {}x{}", style, w, h, r.right - r.left, r.bottom - r.top);
        style = (style & ~kBorderStyles) | WS_POPUP;
        exStyle &= ~kBorderExStyles;
        x = r.left; y = r.top; w = r.right - r.left; h = r.bottom - r.top;
    }
    HWND hwnd = oCreateWindowExA(exStyle, cls, name, style, x, y, w, h, parent, menu, inst, param);
    if (isMain && hwnd) {
        g_hwnd = hwnd;
        g_gameProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(KeyFilterProc)));
    }
    return hwnd;
}

static LONG WINAPI hkSetWindowLongA(HWND hwnd, int index, LONG value) {
    if (g_cfg.borderless && hwnd == g_hwnd) {
        if (index == GWL_STYLE)   value = (value & ~kBorderStyles) | WS_POPUP;
        if (index == GWL_EXSTYLE) value &= ~kBorderExStyles;
    }
    return oSetWindowLongA(hwnd, index, value);
}

static BOOL WINAPI hkSetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags) {
    if (g_cfg.borderless && hwnd == g_hwnd) {
        RECT r = MonitorRect(hwnd);
        x = r.left; y = r.top; cx = r.right - r.left; cy = r.bottom - r.top;
        flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
    }
    return oSetWindowPos(hwnd, after, x, y, cx, cy, flags);
}

namespace hooks {

void ApplyBorderless(HWND hwnd) {
    if (!g_cfg.borderless || !hwnd) return;
    g_hwnd = hwnd;
    RECT r = MonitorRect(hwnd);
    LONG style = GetWindowLongA(hwnd, GWL_STYLE);
    oSetWindowLongA(hwnd, GWL_STYLE, (style & ~kBorderStyles) | WS_POPUP | WS_VISIBLE);
    oSetWindowLongA(hwnd, GWL_EXSTYLE, GetWindowLongA(hwnd, GWL_EXSTYLE) & ~kBorderExStyles);
    oSetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

void InstallWindow() {
    oCreateWindowExA = (CreateWindowExA_t)HookImport("USER32.dll", "CreateWindowExA", (void*)hkCreateWindowExA);
    oSetWindowLongA  = (SetWindowLongA_t)HookImport("USER32.dll", "SetWindowLongA", (void*)hkSetWindowLongA);
    oSetWindowPos    = (SetWindowPos_t)HookImport("USER32.dll", "SetWindowPos", (void*)hkSetWindowPos);
    // Keep working even if a hook failed: fall back to the real functions.
    if (!oSetWindowLongA) oSetWindowLongA = SetWindowLongA;
    if (!oSetWindowPos) oSetWindowPos = SetWindowPos;
    if (!oCreateWindowExA) oCreateWindowExA = CreateWindowExA;
}

} // namespace hooks
