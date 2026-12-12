// Game code that counts frames instead of time, made to count time above
// 60 fps (framerate.cpp switches it with the frame rate). At 60 everything behaves exactly as the game's own code.
//
// Menu key repeat: each button has a byte counter (pad +0x34) that grows by
// the main loop's mode (1 at 60 fps) every frame; the first repeat comes at
// 16, then one every 4 (20 wraps to 16). Timed: the thresholds become 8 times
// finer (128 / 160) and each frame adds its real length in eighths of a 60th
// (the argument passed at 0x40FF35).
//
// Popups (e.g. "Quit game?") time themselves in whole 60ths: the step in
// 60ths is truncated to a whole number, which is 0 above 60 fps.
//  - 0x6D90E0, open/close shared by all popups: a timer (+4) counts up to
//    10 while opening and down to 0 while closing; the game waits for it,
//    so above 60 the popup never opens. Its size (+8) and alpha (+0x1C) move
//    by 5 and 25 a frame, in both directions: timed, by 5 and 25 per whole
//    60th of the timer, so the pop-in and close look as at 60.
//  - 0x6D9BC0 (one popup type): animation (+0x30) and fade-in (+0x32)
//    counters stand still (the game waits for the fade-in too).
//  - 0x6D9BC0 and 0x6D9060: a countdown (+0x31) becomes (int)(t - step),
//    one whole unit every frame, so 6 times too fast at 360.
// Each truncation is replaced by a hook that keeps the fraction per popup and
// hands out whole 60ths as they build up.
//
// Loading screens ("Now loading", the scrolling background) animate from two
// global frame counters, a dword and a word (0x8A0EEC, 0x8A0EE4), read by
// 0x6D50E0 / 0x6D5420. Nine places (one per kind of loading screen) add 1 to
// both every frame. Timed: each place adds the whole 60ths elapsed since it
// last ran instead.
//
// The small "Now loading" icon (e.g. while the Crew gallery loads a model)
// has its own frame counter (0x8A0EDC), +1 per draw in 0x6D4A60: same fix.
//
// Model viewers (e.g. the Crew gallery) turn the model while the stick is
// held by a fixed angle per frame (stick * constant, 0x6D4460, then
// 0x40A760 rotates the model's matrix). Timed: the angle is scaled by the
// frame's real length in 60ths.
//
// The Story mode reward panel (after an episode) waits on a timer that adds
// the step truncated to whole 60ths, like the popups: same fix.
//
// In the game's own 30 fps mode (FrameRate = 30) the screens hand the menus
// a step in the mode's frames (step x 30, 0x40FBE8, instead of step x 60),
// so 1.0 a frame in both modes. The Story mode episode wheel (menu page
// 0x85A6A8, update 0x52B1D0) counts that step as 60ths and turns at half
// speed: its step is doubled in the 30 fps mode.
#include "common.hpp"
#include <algorithm>
#include <array>
#include <utility>
#include <safetyhook.hpp>

namespace {
bool g_timed = false;
LARGE_INTEGER g_freq{};

// Whole 60ths of real time since this caller's last call, fraction kept.
struct Clock { const void* key; LONGLONG last; double acc; };
int Elapsed60ths(Clock& c, int maxStep) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (c.last) c.acc += std::min(double(now.QuadPart - c.last) / g_freq.QuadPart, 0.25) * 60.0;
    else c.acc += 1.0;
    c.last = now.QuadPart;
    int n = std::min(static_cast<int>(c.acc), maxStep);
    c.acc = std::min(c.acc - n, 1.0);
    return n;
}

// ---- menu key repeat ----------------------------------------------------------
uint8_t* g_repeat = nullptr;   // the counter code (0x6F6F24)
SafetyHookMid g_padHook;       // on the pad update call (0x40FF35)
LONGLONG g_padLast = 0;
double g_padAcc = 0;

// Before the pad update: ecx is the counter increment (the game's mode).
void PadUpdate(SafetyHookContext& ctx) {
    if (!g_timed) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (g_padLast) g_padAcc += double(now.QuadPart - g_padLast) * 480.0 / g_freq.QuadPart; // 8 per 60th
    else g_padAcc += 8.0;
    g_padLast = now.QuadPart;
    // At least 1 (an unchanged counter would repeat again at 128); at most
    // 95, so the byte never wraps (it is below 160 before the add).
    int inc = static_cast<int>(g_padAcc);
    inc = std::clamp(inc, 1, 95);
    g_padAcc = std::max(g_padAcc - inc, -8.0);
    ctx.ecx = static_cast<uintptr_t>(inc);
}

void SetRepeatTimed(bool timed) {
    if (!g_repeat || !g_padHook) return;
    // Offsets of the immediates: cmp al,14h (+8), mov byte [edx],10h (+18), cmp al,10h (+22)
    const uint8_t first = timed ? 0x80 : 0x10, next = timed ? 0xA0 : 0x14;
    if (g_repeat[8] == next) return;
    if (!WriteBytes(g_repeat + 8, &next, 1) || !WriteBytes(g_repeat + 18, &first, 1) ||
        !WriteBytes(g_repeat + 22, &first, 1)) {
        spdlog::error("Frame rate: menu repeat patch failed ({})", GetLastError());
        return;
    }
    g_padLast = 0;
    g_padAcc = 0;
}

void FindRepeat() {
    // 0x6F6F24: mov al,[edx] / add al,[ebp+0Ch] / mov [edx],al / cmp al,14h / jb / ... / mov byte [edx],10h / jmp / cmp al,10h / jne
    g_repeat = FindUnique(".text", "8A 02 02 45 0C 88 02 3C 14 72 0A 8B 01 09 46 0C C6 02 10 EB 0E 3C 10 75 0A");
    // 0x40FF2C: cmp dword [edi+38h],0 / je / mov ecx,[edi+4Ch] / call (pad update)
    uint8_t* pad = FindUnique(".text", "83 7F 38 00 74 2E 8B 4F 4C E8");
    if (g_repeat && pad) {
        auto hook = safetyhook::MidHook::create(pad + 9, PadUpdate);
        if (hook) g_padHook = std::move(*hook);
    }
    if (!g_padHook) spdlog::warn("Frame rate: menu repeat code not found; menus repeat faster above 60 fps");
}

// ---- popups ---------------------------------------------------------------------
// Whole 60ths per popup and counter, fraction kept.
struct Carry { const void* obj; float acc; };
enum { kCountdown, kAnim, kFade, kOpen, kClose, kReward1, kReward3, kCounters };
Carry g_carry[kCounters][16];
int g_carryNext[kCounters];
SafetyHookMid g_popupHooks[6];

int Whole(int counter, const void* obj, float frames) {
    if (!g_timed) return static_cast<int>(frames); // at 60: the game's own truncation
    Carry* c = nullptr;
    for (auto& e : g_carry[counter])
        if (e.obj == obj) { c = &e; break; }
    if (!c) {
        c = &g_carry[counter][g_carryNext[counter]++ % 16];
        *c = { obj, 0.0f };
    }
    c->acc += frames;
    int n = static_cast<int>(c->acc);
    c->acc -= n;
    return n;
}

// The hooks sit on the (now nop'ed) cvttss2si; eax is what the next
// instruction stores or adds. xmm1 is the step in 60ths, esi the popup.
void PopupCountdown(SafetyHookContext& ctx) { // eax = t (movsx); game: (int)(t - step)
    const float frames = ctx.xmm1.f32[0];
    const int t = static_cast<int>(ctx.eax);
    ctx.eax = static_cast<uintptr_t>(g_timed ? t - Whole(kCountdown, (void*)ctx.esi, frames) : static_cast<int>(t - frames));
}
void PopupAnim(SafetyHookContext& ctx) { ctx.eax = static_cast<uintptr_t>(Whole(kAnim, (void*)ctx.esi, ctx.xmm1.f32[0])); }
void PopupFade(SafetyHookContext& ctx) { ctx.eax = static_cast<uintptr_t>(Whole(kFade, (void*)ctx.esi, ctx.xmm1.f32[0])); }
// 0x6D90E0 (popup in edx): opening adds eax to the timer; closing subtracts ecx.
// Size and alpha: the game then adds (or subtracts) 5 to esi (opening: done
// already) and 25 to [edx+1Ch]; timed, make that 5 and 25 per whole 60th.
void PopupSizeAlpha(SafetyHookContext& ctx, int n, int sign) {
    if (!g_timed) return;
    ctx.esi += static_cast<uintptr_t>(sign * 5 * (n - 1));
    *reinterpret_cast<int32_t*>(ctx.edx + 0x1C) += sign * 25 * (n - 1);
}
void PopupOpen(SafetyHookContext& ctx) {
    const int n = Whole(kOpen, (void*)ctx.edx, ctx.xmm1.f32[0]);
    ctx.eax = static_cast<uintptr_t>(n);
    PopupSizeAlpha(ctx, n, 1);
}
void PopupClose(SafetyHookContext& ctx) {
    const int n = Whole(kClose, (void*)ctx.edx, ctx.xmm1.f32[0]);
    ctx.ecx = static_cast<uintptr_t>(n);
    PopupSizeAlpha(ctx, n, -1);
}

// nop the 4-byte cvttss2si at p, then hook it; restore it if the hook fails.
struct Nopped { uint8_t* p; uint8_t orig[4]; };
Nopped g_nopped[8];
int g_noppedCount = 0;

bool HookTruncation(uint8_t* p, safetyhook::MidHookFn fn, SafetyHookMid& out) {
    static const uint8_t nop4[] = { 0x0F, 0x1F, 0x40, 0x00 };
    uint8_t orig[4];
    memcpy(orig, p, 4);
    if (!WriteBytes(p, nop4, 4)) return false;
    auto hook = safetyhook::MidHook::create(p, fn);
    if (!hook) {
        WriteBytes(p, orig, 4);
        return false;
    }
    out = std::move(*hook);
    g_nopped[g_noppedCount].p = p;
    memcpy(g_nopped[g_noppedCount++].orig, orig, 4);
    return true;
}

// All or nothing: with only some, popups could still wait forever.
bool FindPopups() {
    // 0x6D9118: fistp [esp+8] / mov eax,[esp+8] / add [edx+4],eax (+8) / mov ax,[edx+14h]
    uint8_t* open = FindUnique(".text", "DF 7C 24 08 8B 44 24 08 01 42 04 66 8B 42 14");
    // 0x6D916A: mov eax,[edx+4] / cvttss2si ecx,xmm1 (+3) / cmp eax,ecx / jbe
    uint8_t* close = FindUnique(".text", "8B 42 04 F3 0F 2C C9 3B C1 76 07");
    // 0x6D906F: mov al,[esi+31h] / movss xmm1,[esp+8] / ... / cvttss2si eax,xmm0 (+27) / mov [esi+31h],al
    uint8_t* countdown = FindUnique(".text", "8A 46 31 F3 0F 10 4C 24 08 84 C0 7E 15 0F BE C0 66 0F 6E C0 0F 5B C0 F3 0F 5C C1 F3 0F 2C C0 88 46 31");
    // 0x6D9BD1: movsx eax,al / movd / cvtdq2ps / subss xmm0,xmm1 / cvttss2si eax,xmm0 (+14) /
    // mov [esi+31h],al / ... / cvttss2si eax,xmm1 (+33) / add [esi+30h],al
    uint8_t* popup = FindUnique(".text", "0F BE C0 66 0F 6E C0 0F 5B C0 F3 0F 5C C1 F3 0F 2C C0 88 46 31 8B 46 28 85 C0 74 0C 83 F8 04 74 07 F3 0F 2C C1 00 46 30");
    // 0x6D9C4F: cmp [esi+28h],2 / jne / cvttss2si eax,xmm1 (+6) / add [esi+32h],al / cmp [esi+32h],14h
    uint8_t* wait = FindUnique(".text", "83 7E 28 02 75 18 F3 0F 2C C1 00 46 32 80 7E 32 14");
    bool ok = open && close && countdown && popup && wait;
    if (ok) {
        auto hook = safetyhook::MidHook::create(open + 8, PopupOpen); // add [edx+4],eax: eax set here
        if (hook) g_popupHooks[0] = std::move(*hook);
        ok = g_popupHooks[0] && HookTruncation(close + 3, PopupClose, g_popupHooks[1]) &&
             HookTruncation(countdown + 27, PopupCountdown, g_popupHooks[2]) &&
             HookTruncation(popup + 14, PopupCountdown, g_popupHooks[3]) &&
             HookTruncation(popup + 33, PopupAnim, g_popupHooks[4]) &&
             HookTruncation(wait + 6, PopupFade, g_popupHooks[5]);
    }
    if (!ok) {
        for (auto& h : g_popupHooks) h = {}; // puts back the nop'ed bytes...
        for (int i = 0; i < g_noppedCount; ++i) WriteBytes(g_nopped[i].p, g_nopped[i].orig, 4); // ...so restore the game's
        spdlog::warn("Frame rate: popup code not found; frame rate stays at 60");
    }
    return ok;
}

// ---- Story mode reward panel ----------------------------------------------------
// After an episode, the results screen (scene 27) waits for the reward panel
// (vtable 0x85BD88, update 0x56F410). Two of its states add the step, truncated
// to whole 60ths, to a float timer (+0x1996C4) and wait for 21 (state 1) or
// 30 (state 3, sub-state 1): above 60 they add 0 and the screen hangs.
SafetyHookMid g_rewardHooks[2];

// On the movd after the cvttss2si: eax is the truncated step, replace it.
void RewardWait1(SafetyHookContext& ctx) { // step at [esp+8], panel in ecx
    ctx.eax = static_cast<uintptr_t>(Whole(kReward1, (void*)ctx.ecx, *reinterpret_cast<float*>(ctx.esp + 8)));
}
void RewardWait3(SafetyHookContext& ctx) { // step in xmm1, panel in esi
    ctx.eax = static_cast<uintptr_t>(Whole(kReward3, (void*)ctx.esi, ctx.xmm1.f32[0]));
}

bool FindReward() {
    // 0x56F461: cvttss2si eax,[esp+8] / movd xmm0,eax (+6) / cvtdq2ps / addss xmm0,[ecx+1996C4h] / comiss
    uint8_t* wait1 = FindUnique(".text", "F3 0F 2C 44 24 08 66 0F 6E C0 0F 5B C0 F3 0F 58 81 ?? ?? ?? ?? 0F 2F 05");
    // 0x56FFEE: cvttss2si eax,xmm1 / movd xmm0,eax (+4) / cvtdq2ps / addss xmm0,[esi+1996C4h] / comiss
    uint8_t* wait3 = FindUnique(".text", "F3 0F 2C C1 66 0F 6E C0 0F 5B C0 F3 0F 58 86 ?? ?? ?? ?? 0F 2F 05");
    if (wait1 && wait3) {
        auto h1 = safetyhook::MidHook::create(wait1 + 6, RewardWait1);
        auto h2 = safetyhook::MidHook::create(wait3 + 4, RewardWait3);
        if (h1 && h2) {
            g_rewardHooks[0] = std::move(*h1);
            g_rewardHooks[1] = std::move(*h2);
            return true;
        }
    }
    spdlog::warn("Frame rate: reward panel code not found; frame rate stays at 60");
    return false;
}

// ---- loading screens --------------------------------------------------------------
int32_t* g_loadFrames = nullptr; // 0x8A0EEC
int16_t* g_loadFrames16 = nullptr; // 0x8A0EE4
std::vector<SafetyHookMid> g_loadHooks;
std::vector<Clock> g_loadClocks; // one per site

// Before "inc dword [counter]; inc word [counter16]": add the elapsed whole
// 60ths minus the 1 the game is about to add.
template <size_t I> void LoadingTick(SafetyHookContext&) {
    if (!g_timed || I >= g_loadClocks.size()) return;
    const int extra = Elapsed60ths(g_loadClocks[I], 6) - 1;
    *g_loadFrames += extra;
    *g_loadFrames16 = static_cast<int16_t>(*g_loadFrames16 + extra);
}
template <size_t... I> constexpr auto LoadingTicks(std::index_sequence<I...>) {
    return std::array<safetyhook::MidHookFn, sizeof...(I)>{ &LoadingTick<I>... };
}
constexpr auto kLoadingTicks = LoadingTicks(std::make_index_sequence<16>{});

void FindLoading() {
    // 0x6D50E0, the loading screen draw: ... mov eax,[a] / mov ecx,[0x8A0EEC] / mov [esp+8],eax / mov eax,88888889h
    uint8_t* reader = FindUnique(".text", "55 8B EC 83 E4 F8 83 EC 1C A1 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 89 44 24 08 B8 89 88 88 88");
    if (!reader) {
        spdlog::warn("Frame rate: loading screen code not found; loading animations run faster above 60 fps");
        return;
    }
    auto counter = *reinterpret_cast<int32_t**>(reader + 16);
    // inc dword [counter] / inc word [counter16], at every loading screen
    std::vector<uint8_t*> sites;
    int16_t* counter16 = nullptr;
    for (uint8_t* p : FindAll(".text", "FF 05 ?? ?? ?? ?? 66 FF 05 ?? ?? ?? ??")) {
        if (*reinterpret_cast<int32_t**>(p + 2) != counter) continue;
        auto c16 = *reinterpret_cast<int16_t**>(p + 9);
        if (counter16 && c16 != counter16) continue;
        counter16 = c16;
        sites.push_back(p);
    }
    if (sites.empty() || sites.size() > kLoadingTicks.size()) {
        spdlog::warn("Frame rate: loading screen counters: {} places found; loading animations run faster above 60 fps",
                     sites.size());
        return;
    }
    g_loadFrames = counter;
    g_loadFrames16 = counter16;
    g_loadClocks.resize(sites.size());
    for (size_t i = 0; i < sites.size(); ++i) {
        auto hook = safetyhook::MidHook::create(sites[i], kLoadingTicks[i]);
        if (hook) g_loadHooks.push_back(std::move(*hook));
    }
    spdlog::info("Frame rate: loading screen counters at {} places", g_loadHooks.size());
}

// ---- small loading icon -----------------------------------------------------------
SafetyHookMid g_iconHook;
Clock g_iconClock{};

// On "inc edi" (edi = the counter, stored back right after): add the extra 60ths.
void IconTick(SafetyHookContext& ctx) {
    if (!g_timed) return;
    ctx.edi += static_cast<uintptr_t>(Elapsed60ths(g_iconClock, 6) - 1);
}

// ---- model viewer rotation ---------------------------------------------------------
SafetyHookMid g_spinHook;
LONGLONG g_spinLast = 0;

// After "mulss xmm2, [speed]": xmm2 is this frame's angle (radians).
void SpinTick(SafetyHookContext& ctx) {
    if (!g_timed) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double frames = 1.0; // first frame of a turn: one 60th, as the game
    if (g_spinLast) {
        double dt = double(now.QuadPart - g_spinLast) / g_freq.QuadPart;
        if (dt < 0.1) frames = dt * 60.0; // a longer gap: the stick was let go
    }
    g_spinLast = now.QuadPart;
    ctx.xmm2.f32[0] = static_cast<float>(ctx.xmm2.f32[0] * frames);
}

void FindSpin() {
    // 0x6D4460: mulss xmm2,[speed] / add ecx,40h (+8) / mov edx,ecx / call (rotate matrix)
    uint8_t* p = FindUnique(".text", "F3 0F 59 15 ?? ?? ?? ?? 83 C1 40 8B D1 E8");
    if (p) {
        auto hook = safetyhook::MidHook::create(p + 8, SpinTick);
        if (hook) g_spinHook = std::move(*hook);
    }
    if (!g_spinHook) spdlog::warn("Frame rate: model viewer code not found; models turn faster above 60 fps");
}

// ---- Story mode episode wheel (30 fps mode) ------------------------------------------
SafetyHookMid g_wheelHook;

// After "movss xmm0, [esp+4]": xmm0 is the page's step.
void WheelStep(SafetyHookContext& ctx) {
    uint8_t* app = hooks::GameApp();
    if (app && *reinterpret_cast<int*>(app + 0x4C) == 2) ctx.xmm0.f32[0] *= 2.0f;
}

void FindWheel() {
    // 0x52B1D0: movss xmm0,[esp+4] / push esi (+6) / mov esi,ecx / mov eax,[esi+48h] / mov dword [esi+174h],1 / cmp eax,3
    uint8_t* p = FindUnique(".text", "F3 0F 10 44 24 04 56 8B F1 8B 46 48 C7 86 74 01 00 00 01 00 00 00 83 F8 03");
    if (p) {
        auto hook = safetyhook::MidHook::create(p + 6, WheelStep);
        if (hook) g_wheelHook = std::move(*hook);
    }
    if (!g_wheelHook) spdlog::warn("Frame rate: episode wheel code not found; it turns at half speed at 30 fps");
}

void FindIcon() {
    // 0x6D4A60: sub esp,34h / mov eax,88888889h / push ebx,ebp,esi,edi / mov edi,[counter] / inc edi (+18) / imul edi
    uint8_t* p = FindUnique(".text", "83 EC 34 B8 89 88 88 88 53 55 56 57 8B 3D ?? ?? ?? ?? 47 F7 EF");
    if (p) {
        auto hook = safetyhook::MidHook::create(p + 18, IconTick);
        if (hook) g_iconHook = std::move(*hook);
    }
    if (!g_iconHook) spdlog::warn("Frame rate: loading icon code not found; the small loading icon runs faster above 60 fps");
}
} // namespace

namespace frame_counted {
bool Install() {
    QueryPerformanceFrequency(&g_freq);
    FindRepeat();
    FindLoading();
    FindIcon();
    FindSpin();
    FindWheel();
    const bool reward = FindReward();
    return FindPopups() && reward;
}

void SetTimed(bool timed) {
    SetRepeatTimed(timed);
    if (timed != g_timed) {
        for (auto& c : g_loadClocks) c = {};
        g_iconClock = {};
        g_spinLast = 0;
    }
    g_timed = timed;
}
} // namespace frame_counted
