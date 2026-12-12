// Live display changes from the settings menu.
//
// The game re-runs its own display setup (window, device Reset at the size
// from the resolution table, render targets rebuilt) whenever its app object
// says the applied display state differs from the wanted one: the main loop
// at 0x40FECF compares [app+0x4C] (wanted) with [app+0x50] (applied) and
// calls 0x6FC840 when they differ. Clearing
// the applied state makes the game do this on its own thread, between
// frames, exactly as after its own settings change.
#include "common.hpp"

namespace {
volatile LONG* g_applied = nullptr; // [app + 0x50]
uint8_t* g_app = nullptr;
} // namespace

namespace hooks {
void FindDisplayRebuild() {
    if (g_applied) return; // found on the first device (the frame rate hooks the loop check since)
    // 0x40F467: mov ecx, app / call SetWanted / cmp [esi+4Ch], 2 / ... /
    // mov ecx, display / call Apply / mov [esi+50h], 2
    uint8_t* init = FindUnique(".text",
        "49 75 0A B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 7E 4C 02 75 11 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? C7 46 50 02 00 00 00");
    // 0x40FECF: the main-loop check that re-applies on a mismatch.
    uint8_t* loop = FindUnique(".text",
        "83 7F 4C 02 75 19 83 7F 50 02 74 2A B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? C7 47 50 02 00 00 00 EB 17 83 7F 50 01 74 11");
    if (!init || !loop) {
        spdlog::warn("Display: rebuild code not found ({}{}); display settings apply after a restart",
                     init ? "" : "init ", loop ? "" : "loop");
        return;
    }
    auto app = *reinterpret_cast<uint8_t**>(init + 4);
    // Same display object in both places, and the app object is in the exe.
    if (*reinterpret_cast<uint32_t*>(init + 20) != *reinterpret_cast<uint32_t*>(loop + 13) || !InExe(app)) {
        spdlog::warn("Display: rebuild code does not match; display settings apply after a restart");
        return;
    }
    g_app = app;
    g_applied = reinterpret_cast<volatile LONG*>(app + 0x50);
    spdlog::info("Display: live rebuild available (app object {:#x})", ExeVA(app));
}

bool CanRebuildDisplay() { return g_applied != nullptr; }
uint8_t* GameApp() { return g_app; }

void RequestDisplayRebuild() {
    if (!g_applied) return;
    spdlog::info("Display: rebuild requested ({}x{}{}, shadows {})", g_target.w, g_target.h,
                 g_cfg.borderless ? ", borderless" : "", g_cfg.shadowResolution);
    InterlockedExchange(g_applied, 0); // neither 1 nor 2: the game re-applies on its next loop
}
} // namespace hooks
