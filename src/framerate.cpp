// Frame rate ([Graphics] FrameRate).
//
// The game paces itself with a waitable timer on its own thread (0x6F6570):
// wait for the timer, re-arm it as a one-shot of 16666 us "from now", then
// release the main loop for one frame. Windows rounds each wait up, so the
// game runs at about 58-59 fps instead of 60.
//
// The mod takes over that re-arm call (SetWaitableTimer through the import
// table, only from the frame clock's call site, and only for the main loop's
// clock: the engine runs up to three such clocks): the timer is armed for a
// fixed deadline (start + n * frame time) instead of "16.7 ms from now".
// Each wait may still end a little late, but the error no longer adds up.
// Nothing blocks and the game keeps its own timer (swapping it hung the
// game); the thread works exactly as before. That gives a true 60, or any
// higher rate.
//
// Above 60, the game's frame timer must also let a frame count for less than
// 1/60 s: it never steps by less than the frame time of its mode, which would
// make the game run in fast-forward. One conditional jump in its step clamp
// (0x410145) becomes unconditional, so the step is the real frame time.
//
// 30 fps is the game's own 30 fps mode: much of the game adds 2 per frame
// there instead of 1 (gameplay, fades), so 30 in the 60 fps mode runs at
// half speed. The game's own frame rate option (DispUnit: 0 = 60, 1 = 30,
// 2 = 60 with the step capped at 1/60) follows FrameRate instead: its
// registry value reads as 1 for FrameRate = 30, else 0; the in-game
// options' store (0x555D52) is nop'ed. The game picks its mode before it
// reads DispUnit, so the mod switches it from the main loop, between frames,
// just before the game's own display check (0x40FECF). It writes what the
// game's mode setters (0x4103F0 for 60, 0x410450 for 30) write: the mode
// [app+0x4C], DispUnit, the clock period, the frame rate value at
// 0x8E0A4C; but not their device reset (0x6FD8E0), which fails with the
// game's render targets alive. The mode is also marked applied ([app+0x50]):
// the game reads the mode itself every frame ([app+0x4C] = 0x8C9434), and
// the display rebuild it would trigger is not needed (borderless, the frame
// clock sets the pace) and failed the same way during startup loading.
//
// Above 60, game code that counts frames instead of time is made to count
// time: frame_counted.cpp (menu key repeat, popups, loading screens).
#include "common.hpp"
#include "iat.hpp"
#include <algorithm>
#include <safetyhook.hpp>

namespace {
using SetWaitableTimer_t = BOOL(WINAPI*)(HANDLE, const LARGE_INTEGER*, LONG, PTIMERAPCROUTINE, LPVOID, BOOL);
SetWaitableTimer_t oSetWaitableTimer = nullptr;

const uint8_t* g_frameCall = nullptr; // return address of the frame clock's SetWaitableTimer call
uint8_t* g_minStep = nullptr;         // the jb in the step clamp
bool g_ready = false;
bool g_popupsBroken = false; // popup or reward panel fix missing: never above 60

LARGE_INTEGER g_freq{};

using RegQueryValueExA_t = LSTATUS(WINAPI*)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
RegQueryValueExA_t oRegQueryValueExA = nullptr;

// DispUnit as FrameRate wants it: 1 (30 fps mode) for 30, else 0 (60 fps mode).
DWORD WantedDispUnit() { return g_cfg.frameRate == 30 ? 1 : 0; }

LSTATUS WINAPI hkRegQueryValueExA(HKEY key, LPCSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size) {
    LSTATUS r = oRegQueryValueExA(key, name, reserved, type, data, size);
    if (r == ERROR_SUCCESS && name && data && size && *size == 4 && _stricmp(name, "DispUnit") == 0) {
        DWORD v, want = WantedDispUnit();
        memcpy(&v, data, 4);
        if (v != want) spdlog::info("Frame rate: the game's own frame rate setting (DispUnit {}) is ignored", v);
        memcpy(data, &want, 4);
    }
    return r;
}

// The game's mode setters (thiscall on the app object) and DispUnit.
DWORD* g_dispUnit = nullptr;
int32_t* g_gameFps = nullptr;      // 0x8E0A4C: 60 or 30
SafetyHookMid g_modeHook;          // main loop, before the display check
volatile int g_wantMode = 0;       // 1 = 60 fps mode, 2 = 30 fps mode, 0 = leave
void ModeCheck(SafetyHookContext& ctx);
LONGLONG g_next = 0;        // next frame deadline (QPC ticks)

// Verbose: what the clock does, every 5 s.
LONGLONG g_statStart = 0, g_lastCall = 0;
int g_statCalls = 0, g_statResets = 0;
double g_statMaxGap = 0;


int TargetFps() {
    if (g_popupsBroken) return 60;
    int fps = g_cfg.frameRate > 0 ? g_cfg.frameRate : MonitorRefreshRate();
    if (g_cfg.frameRate == 30 && g_modeHook) return 30;
    return fps < 60 ? 60 : fps > 1000 ? 1000 : fps;
}

// The engine can run up to three of these clock threads (0x6FDDB0 allows
// three timers), all through the same code. Only the main loop's clock is
// paced: the timer object of the sync object at [app+0x48] (0x40F444).
void* MainClockTimer() {
    uint8_t* app = hooks::GameApp();
    if (!app) return nullptr;
    auto sync = *reinterpret_cast<uint8_t**>(app + 0x48);
    return sync ? *reinterpret_cast<void**>(sync + 4) : nullptr;
}

void Stats(LONGLONG now, bool reset) {
    if (!g_cfg.verbose) return;
    if (!g_statStart) g_statStart = now;
    if (g_lastCall) {
        double gap = (now - g_lastCall) * 1000.0 / g_freq.QuadPart;
        if (gap > g_statMaxGap) g_statMaxGap = gap;
    }
    g_lastCall = now;
    ++g_statCalls;
    g_statResets += reset;
    double span = double(now - g_statStart) / g_freq.QuadPart;
    if (span >= 5.0) {
        spdlog::debug("Frame rate: {:.1f} frames/s (target {}), longest frame {:.1f} ms, {} schedule resets",
                      g_statCalls / span, TargetFps(), g_statMaxGap, g_statResets);
        g_statStart = now; g_statCalls = 0; g_statResets = 0; g_statMaxGap = 0;
    }
}

BOOL WINAPI hkSetWaitableTimer(HANDLE timer, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE routine,
                               LPVOID arg, BOOL resume) {
    if (!g_ready || RETURN_ADDRESS() != g_frameCall || !arg || arg != MainClockTimer())
        return oSetWaitableTimer(timer, due, period, routine, arg, resume);

    // The main frame clock re-arms its timer right after releasing a frame.
    // Its timer object is the completion argument; the handle is at +4.
    const LONGLONG frame = g_freq.QuadPart / TargetFps();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    bool reset = !g_next || now.QuadPart - g_next > frame; // fell behind: no catch-up burst
    if (reset) g_next = now.QuadPart;
    g_next += frame;
    Stats(now.QuadPart, reset);
    LARGE_INTEGER when;
    when.QuadPart = -std::max<LONGLONG>(1, (g_next - now.QuadPart) * 10000000 / g_freq.QuadPart); // relative, 100 ns
    // No completion routine (the game's is a bare ret that never runs) and
    // no resume: only the wake-up matters.
    if (oSetWaitableTimer(timer, &when, 0, nullptr, nullptr, FALSE)) {
        static bool first = true;
        if (first) { first = false; spdlog::info("Frame rate: pacing the main clock ({} fps)", TargetFps()); }
        return TRUE;
    }
    // Never leave the clock without a timer: back to the game's own call.
    spdlog::error("Frame rate: timer could not be armed ({}), back to the game's own pacing", GetLastError());
    g_ready = false;
    return oSetWaitableTimer(timer, due, period, routine, arg, resume);
}
} // namespace

int MonitorRefreshRate() {
    HMONITOR mon = g_hwnd ? MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY)
                          : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        return static_cast<int>(dm.dmDisplayFrequency);
    return 60;
}

namespace {
// DispUnit follows FrameRate: find the mode setters and stop the in-game
// options from changing it.
void FindDispUnit() {
    // 0x4103F0 (60 fps mode): push ecx / mov dword [ecx+4Ch],1 / mov eax,[DispUnit] / cmp eax,3
    uint8_t* mode60 = FindUnique(".text", "51 C7 41 4C 01 00 00 00 A1 ?? ?? ?? ?? 83 F8 03");
    // 0x410450 (30 fps mode): the same with 2
    uint8_t* mode30 = FindUnique(".text", "51 C7 41 4C 02 00 00 00 A1 ?? ?? ?? ?? 83 F8 03");
    uint8_t* store = nullptr;
    DWORD* disp = mode60 ? *reinterpret_cast<DWORD**>(mode60 + 9) : nullptr;
    if (mode30 && *reinterpret_cast<DWORD**>(mode30 + 9) != disp) disp = nullptr;
    // 0x41042E, in the 60 fps setter: cmp dword [frame rate value],3Ch
    if (disp && mode60[0x3E] == 0x83 && mode60[0x3F] == 0x3D && mode60[0x44] == 0x3C)
        g_gameFps = *reinterpret_cast<int32_t**>(mode60 + 0x40);
    if (!g_gameFps) disp = nullptr;
    if (disp) {
        // 0x555D40: mov eax,[ecx+48Ch] / mov ecx,[DispUnit] / cmp eax,3 / cmovb ecx,eax / mov [DispUnit],ecx (+18)
        for (uint8_t* p : FindAll(".text", "8B 81 8C 04 00 00 8B 0D ?? ?? ?? ?? 83 F8 03 0F 42 C8 89 0D"))
            if (*reinterpret_cast<DWORD**>(p + 8) == disp && *reinterpret_cast<DWORD**>(p + 20) == disp) store = p + 18;
    }
    // 0x40FEC9: call [SetEvent] / cmp dword [edi+4Ch],2 (+6) / jne / cmp dword [edi+50h],2 / je
    uint8_t* check = FindUnique(".text", "FF 15 ?? ?? ?? ?? 83 7F 4C 02 75 19 83 7F 50 02 74 2A");
    if (disp && store && check) {
        auto hook = safetyhook::MidHook::create(check + 6, ModeCheck);
        if (hook) g_modeHook = std::move(*hook);
    }
    static const uint8_t nop6[] = { 0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
    if (!g_modeHook || !WriteBytes(store, nop6, 6)) {
        g_modeHook = {};
        spdlog::warn("Frame rate: the game's frame rate mode code not found; FrameRate 30 is not available");
        return;
    }
    g_dispUnit = disp;
    spdlog::info("Frame rate: the game's own frame rate option follows FrameRate");
}

// Main loop, between frames (edi = the app object): switch the game's mode
// if FrameRate needs the other one.
void ModeCheck(SafetyHookContext& ctx) {
    const int want = g_wantMode;
    auto app = reinterpret_cast<uint8_t*>(ctx.edi);
    if (!want || !app || *reinterpret_cast<int*>(app + 0x4C) == want) return;
    auto sync = *reinterpret_cast<uint8_t**>(app + 0x48);
    auto timer = sync ? *reinterpret_cast<uint8_t**>(sync + 4) : nullptr;
    if (!timer || !g_gameFps) return;
    *g_dispUnit = want == 2 ? 1 : 0;
    *reinterpret_cast<int*>(app + 0x4C) = want;
    *reinterpret_cast<volatile LONG*>(app + 0x50) = want; // applied: no display rebuild
    *reinterpret_cast<int*>(timer + 8) = want * 0x411A; // the game's own frame period (16666 us x mode)
    *g_gameFps = want == 2 ? 30 : 60;
    spdlog::info("Frame rate: game switched to its {} fps mode", want == 2 ? 30 : 60);
}

// Ask for the mode FrameRate needs (1 = 60 fps, 2 = 30 fps); ModeCheck does it.
void SetGameMode() {
    if (!g_dispUnit || !g_modeHook) return;
    const bool thirty = TargetFps() == 30;
    *g_dispUnit = thirty ? 1 : 0;
    g_wantMode = thirty ? 2 : 1;
}
} // namespace

namespace hooks {
// At DllMain: import-table hook only (passes through until FindFrameRate).
void InstallFrameRate() {
    oSetWaitableTimer = (SetWaitableTimer_t)HookImport("KERNEL32.dll", "SetWaitableTimer", (void*)hkSetWaitableTimer);
    if (!oSetWaitableTimer) spdlog::warn("Frame rate: SetWaitableTimer import not found; FrameRate has no effect");
    oRegQueryValueExA = (RegQueryValueExA_t)HookImport("ADVAPI32.dll", "RegQueryValueExA", (void*)hkRegQueryValueExA);
    if (!oRegQueryValueExA) spdlog::warn("Frame rate: RegQueryValueExA import not found; the game's own frame rate option may override FrameRate at startup");
}

// After the device exists (the game code is ready).
void FindFrameRate() {
    if (!oSetWaitableTimer || g_ready) return;
    if (!hooks::GameApp()) {
        spdlog::warn("Frame rate: game app object not found; FrameRate has no effect");
        return;
    }
    // 0x6F65EF: call ebp (SetWaitableTimer) / mov eax,[esi+10h] / mov eax,[eax] / push [eax] / call [SetEvent]
    uint8_t* call = FindUnique(".text", "FF D5 8B 46 10 8B 00 FF 30 FF 15");
    // 0x410142: comiss xmm2, xmm3 / jb +0Fh / movaps xmm0, xmm2 / movss [edi+10h], xmm0
    g_minStep = FindUnique(".text", "0F 2F D3 72 0F 0F 28 C2 F3 0F 11 47 10");
    if (!call || !g_minStep) {
        spdlog::warn("Frame rate: frame clock code not found ({}{}); FrameRate has no effect",
                     call ? "" : "clock ", g_minStep ? "" : "step");
        return;
    }
    g_frameCall = call + 2;
    FindDispUnit();
    QueryPerformanceFrequency(&g_freq);

    // Frame-counted game code; without the popup and reward panel fixes,
    // popups and the Story results screen could wait forever above 60, so
    // the frame rate stays at 60.
    g_popupsBroken = !frame_counted::Install();
    ApplyFrameRate();
    g_ready = true;
}

// Startup and after a FrameRate change.
void ApplyFrameRate() {
    if (!g_minStep) return;
    const int fps = TargetFps();
    const uint8_t jcc = fps > 60 ? 0xEB : 0x72; // jmp: step = real frame time; jb: the game's own minimum
    if (g_minStep[3] != jcc && !WriteBytes(g_minStep + 3, &jcc, 1)) {
        spdlog::error("Frame rate: step patch failed ({}), staying at 60", GetLastError());
        g_cfg.frameRate = 60;
        return;
    }
    frame_counted::SetTimed(fps > 60); // at 30 the game's own 30 fps mode counts right
    SetGameMode();
    g_next = 0; // restart the schedule
    spdlog::info("Frame rate: {} fps{}", fps, g_cfg.frameRate == 0 ? " (monitor)" : "");
}
} // namespace hooks
