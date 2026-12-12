// Smoke test mode (tests/smoke_test.ps1). On only when the file
// OPPW3Fix.smoketest sits next to the mod; never in normal play.
//
// The timeline runs on presented frames, so a hang never reaches the end and
// the script's timeout reports it:
//   12 s after the first frame: rebuild the display (the menu's live path)
//   20-25 s: count frames for the frame rate check
//   25 s: log the result, then end the game (no quit prompt)
#include "common.hpp"

namespace {
bool g_on = false;
LARGE_INTEGER g_freq{};
LONGLONG g_start = 0, g_measureStart = 0;
int g_measureFrames = 0;
bool g_rebuilt = false;

double Seconds(LONGLONG from, LONGLONG to) { return double(to - from) / g_freq.QuadPart; }
} // namespace

namespace smoke {
void Init() {
    g_on = GetFileAttributesW((g_dir + L"OPPW3Fix.smoketest").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (g_on) {
        QueryPerformanceFrequency(&g_freq);
        spdlog::info("SMOKE: test mode on (OPPW3Fix.smoketest found)");
    }
}

void OnPresent() {
    if (!g_on) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_start) g_start = now.QuadPart;
    const double t = Seconds(g_start, now.QuadPart);

    if (!g_rebuilt && t >= 12.0) {
        g_rebuilt = true;
        if (hooks::CanRebuildDisplay()) {
            hooks::RequestDisplayRebuild();
            spdlog::info("SMOKE: display rebuild requested");
        } else {
            spdlog::warn("SMOKE: display rebuild not available");
        }
    }
    if (t >= 20.0) {
        if (!g_measureStart) g_measureStart = now.QuadPart;
        else ++g_measureFrames;
    }
    if (t >= 25.0) {
        const double span = Seconds(g_measureStart, now.QuadPart);
        spdlog::info("SMOKE: done, {:.1f} fps over {:.1f} s (FrameRate {}, monitor {} Hz)",
                     span > 0 ? g_measureFrames / span : 0.0, span, g_cfg.frameRate, MonitorRefreshRate());
        spdlog::default_logger()->flush();
        TerminateProcess(GetCurrentProcess(), 0);
    }
}
} // namespace smoke
