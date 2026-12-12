// Internal render resolution.
//
// The game takes every screen-sized size (back buffer, depth buffer, the
// eight scene render targets, the bloom chain) from one table in .rdata:
// 11 entries of uint16 { width, height16x9, height }, 640x360 to 1920x1080,
// indexed by its Resolution setting. Writing the target resolution into every
// entry makes the game render natively at that size whatever the setting.
//
// The table is plain data, ready as soon as the exe is loaded, so this data
// patch can run before the game reads it: at main-window creation, before Direct3D starts.
#include "common.hpp"
#include <cstring>

namespace {
// The table as shipped.
constexpr uint16_t kTable[11][3] = {
    { 640, 360, 480 },   { 800, 450, 600 },   { 1024, 576, 768 },
    { 1280, 720, 720 },  { 1280, 720, 768 },  { 1280, 720, 960 },  { 1280, 720, 1024 },
    { 1600, 900, 900 },  { 1600, 900, 1200 },
    { 1920, 1080, 1080 }, { 1920, 1080, 1200 },
};
} // namespace

namespace hooks {
// Write the table for the current settings: every entry at g_target with
// NativeResolution on, the game's own values with it off. Safe to call again
// (the settings menu does, before asking the game to rebuild its display).
bool SetResolutionTable() {
    static uint16_t* table = nullptr;
    static bool searched = false;
    if (!searched) { // found while it still holds the shipped values
        searched = true;
        table = reinterpret_cast<uint16_t*>(FindUnique(".rdata", kTable, sizeof(kTable), 2));
        if (!table) spdlog::error("Native resolution: resolution table not found (different game version?), skipped");
    }
    if (!table) return false;

    uint16_t values[11][3];
    if (g_cfg.nativeResolution) {
        const int w = g_target.w, h = g_target.h;
        if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
            spdlog::error("Native resolution: bad target {}x{}, skipped", w, h);
            return false;
        }
        for (auto& e : values) { e[0] = static_cast<uint16_t>(w); e[1] = e[2] = static_cast<uint16_t>(h); }
    } else {
        memcpy(values, kTable, sizeof(values));
    }
    if (memcmp(table, values, sizeof(values)) == 0) return true;
    if (!WriteBytes(table, values, sizeof(values))) {
        spdlog::error("Native resolution: write failed ({}), skipped", GetLastError());
        return false;
    }
    if (g_cfg.nativeResolution) spdlog::info("Native resolution: table at {:#x} set to {}x{}", ExeVA(table), g_target.w, g_target.h);
    else spdlog::info("Native resolution: off, game's own table restored");
    return true;
}

void PatchResolutionTable() {
    if (g_cfg.nativeResolution) SetResolutionTable();
}
} // namespace hooks
