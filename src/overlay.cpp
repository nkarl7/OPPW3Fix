// In-game settings menu.
//
// Out of the way by design: nothing is set up or drawn until the menu key
// (ini: [Overlay] MenuKey, default F8) is first pressed, or the one-time
// welcome notice shows ([Overlay] ShowWelcome: a few seconds after startup,
// for 8 s, then written to false). The menu draws on the
// back buffer just before Present, over everything else. While it is open
// the game gets no input (hooks_input.cpp), and keyboard, mouse and an XInput
// controller drive the menu.
//
// Each change is written to OPPW3Fix.ini at once, in place (comments are
// kept), and applied at once: display settings through the game's own
// display rebuild (display_live.cpp). Only SkipIntro and AutoLoadOnStart are
// marked "after restart" (they only matter at startup). The ini is also watched: editing it by hand
// while the game runs applies the same way.
#include "common.hpp"
#include "overlay.hpp"
#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_win32.h"
#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {
bool g_open = false;
bool g_justOpened = false;
bool g_ready = false;  // ImGui set up
bool g_failed = false; // setup failed: no menu this session
IDirect3DDevice9* g_dev = nullptr;
HWND g_wnd = nullptr;
WNDPROC g_prevProc = nullptr;
std::atomic<bool> g_togglePending{false}; // menu key pressed (window thread -> Present)
float g_mouseScaleX = 1.0f, g_mouseScaleY = 1.0f; // window pixels -> back-buffer pixels

Config g_edit;         // what the ini says: the menu shows and edits this
bool g_editInit = false;
FILETIME g_iniTime{};
DWORD g_lastIniCheck = 0;
bool g_saveError = false;

// Welcome notice
constexpr DWORD kWelcomeDelay = 3000, kWelcomeTime = 8000, kWelcomeFade = 400; // ms
DWORD g_firstPresent = 0;
DWORD g_welcomeAt = 0;     // when it appeared
bool g_welcomeDone = false;

std::wstring IniPath() { return g_dir + L"OPPW3Fix.ini"; }

FILETIME IniTime() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    return GetFileAttributesExW(IniPath().c_str(), GetFileExInfoStandard, &a) ? a.ftLastWriteTime : FILETIME{};
}

// Copy what can change while the game runs; the rest waits for a restart.
void ApplyLive(const Config& c) {
    g_cfg.antiAliasing = c.antiAliasing;
    g_cfg.anisotropy = c.anisotropy;
    g_cfg.skipPlaceholders = c.skipPlaceholders;
    g_cfg.logMovies = c.logMovies;
    g_cfg.logRenderTargets = c.logRenderTargets;
    g_cfg.menuKey = c.menuKey;
    if (c.frameRate != g_cfg.frameRate) {
        g_cfg.frameRate = c.frameRate;
        hooks::ApplyFrameRate();
    }
    if (c.enableAltF4 != g_cfg.enableAltF4 || c.enableWinKey != g_cfg.enableWinKey) {
        g_cfg.enableAltF4 = c.enableAltF4;
        g_cfg.enableWinKey = c.enableWinKey;
        hooks::ApplyKeyboardMode();
    }

    // Display: rewrite the data, then let the game rebuild its display.
    if (hooks::CanRebuildDisplay()) {
        bool rebuild = false;
        if (c.width != g_cfg.width || c.height != g_cfg.height || c.nativeResolution != g_cfg.nativeResolution) {
            g_cfg.width = c.width;
            g_cfg.height = c.height;
            g_cfg.nativeResolution = c.nativeResolution;
            RecomputeTargetResolution();
            rebuild |= hooks::SetResolutionTable();
        }
        if (c.borderless != g_cfg.borderless) {
            g_cfg.borderless = c.borderless;
            if (c.borderless) hooks::ApplyBorderless(g_hwnd);
            rebuild = true;
        }
        if (c.shadowResolution != g_cfg.shadowResolution) {
            g_cfg.shadowResolution = c.shadowResolution;
            rebuild |= hooks::SetShadowResolution();
        }
        if (rebuild) hooks::RequestDisplayRebuild();
    }
    if (g_cfg.verbose != c.verbose) {
        g_cfg.verbose = c.verbose;
        spdlog::set_level(c.verbose ? spdlog::level::debug : spdlog::level::info);
        spdlog::flush_on(c.verbose ? spdlog::level::debug : spdlog::level::info);
    }
}

void CheckIniChanged() {
    if (!g_editInit) { g_edit = g_cfg; g_iniTime = IniTime(); g_editInit = true; }
    DWORD now = GetTickCount();
    if (now - g_lastIniCheck < 1000) return;
    g_lastIniCheck = now;
    FILETIME t = IniTime();
    if (CompareFileTime(&t, &g_iniTime) == 0) return;
    g_iniTime = t;
    Config c;
    ReadConfig(IniPath(), c);
    g_edit = c;
    ApplyLive(c);
    spdlog::info("Config: OPPW3Fix.ini changed, reloaded");
}

void Save(const char* section, const char* key, const std::string& value) {
    g_saveError = !SaveConfigValue(IniPath(), section, key, value);
    g_iniTime = IniTime(); // our own write: no reload
    if (!g_saveError) spdlog::info("Menu: [{}] {} = {}", section, key, value);
    ApplyLive(g_edit);
}

// ---- input --------------------------------------------------------------
// The menu key comes from the game window's own key messages (they only
// arrive while the game has focus), not from polling the keyboard.
LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if ((m == WM_KEYDOWN || m == WM_SYSKEYDOWN) && static_cast<int>(w) == g_cfg.menuKey) {
        if (!(l & (1 << 30))) g_togglePending = true; // first press, not auto-repeat
        if (g_open) return 0;
    }
    if (g_open && g_ready) {
        if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST && m != WM_MOUSEWHEEL && m != WM_MOUSEHWHEEL) {
            // The back buffer can be smaller than the window (NativeResolution off).
            const int x = static_cast<int>(static_cast<short>(LOWORD(l)) * g_mouseScaleX);
            const int y = static_cast<int>(static_cast<short>(HIWORD(l)) * g_mouseScaleY);
            l = MAKELPARAM(x, y);
        }
        if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return TRUE;
        switch (m) { // meant for the menu, not the game (system keys such as Alt+F4 still pass)
        case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR:
            return 0;
        default:
            if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) return 0;
        }
    }
    return CallWindowProcA(g_prevProc, h, m, w, l);
}

// ---- setup --------------------------------------------------------------
// Takes over the game window's messages at the first frame, so the menu key
// is seen before the menu has ever opened. Only the menu key is acted on
// while the menu is closed; everything else passes straight to the game.
void HookWindow(IDirect3DDevice9* dev) {
    if (g_prevProc || g_failed) return;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    dev->GetCreationParameters(&cp);
    g_wnd = cp.hFocusWindow ? cp.hFocusWindow : g_hwnd;
    if (!g_wnd) { g_failed = true; spdlog::error("Menu: no game window, menu key unavailable"); return; }
    g_prevProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(g_wnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WndProc)));
    if (!g_prevProc) { g_failed = true; spdlog::error("Menu: could not hook the game window ({})", GetLastError()); return; }
    spdlog::info("Menu: key {} ready", KeyName(g_cfg.menuKey));
}

bool Setup(IDirect3DDevice9* dev) {
    if (g_ready) {
        if (dev != g_dev) { ImGui_ImplDX9_Shutdown(); ImGui_ImplDX9_Init(dev); g_dev = dev; }
        return true;
    }
    if (g_failed) return false;
    if (!g_wnd) { g_failed = true; spdlog::error("Menu: no game window"); return false; }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // nothing written next to the game
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.MouseDrawCursor = true; // the game hides the system cursor
    if (!ImGui_ImplWin32_Init(g_wnd) || !ImGui_ImplDX9_Init(dev)) {
        spdlog::error("Menu: ImGui setup failed");
        g_failed = true;
        return false;
    }
    g_dev = dev;

    // Sized for the screen: designed at 1080p.
    IDirect3DSurface9* bb = nullptr;
    D3DSURFACE_DESC bd{};
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) { bb->GetDesc(&bd); bb->Release(); }
    const float scale = bd.Height ? std::max(0.75f, bd.Height / 1080.0f) : 1.0f;

    char font[MAX_PATH];
    UINT n = GetWindowsDirectoryA(font, MAX_PATH);
    bool haveFont = false;
    if (n && n < MAX_PATH - 24) {
        strcat_s(font, "\\Fonts\\segoeui.ttf");
        haveFont = GetFileAttributesA(font) != INVALID_FILE_ATTRIBUTES && io.Fonts->AddFontFromFileTTF(font, 18.0f);
    }
    if (!haveFont) io.Fonts->AddFontDefault();

    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 6.0f;
    st.FrameRounding = 4.0f;
    st.GrabRounding = 4.0f;
    st.WindowPadding = ImVec2(14, 12);
    st.ItemSpacing = ImVec2(8, 6);
    st.Colors[ImGuiCol_WindowBg].w = 0.92f;
    st.ScaleAllSizes(scale);
    st.FontScaleMain = scale;

    g_ready = true;
    spdlog::info("Menu: ready (scale {:.2f}, {})", scale, haveFont ? "Segoe UI" : "built-in font");
    return true;
}

// ---- widgets --------------------------------------------------------------
struct Option { int value; std::string name; };

// Drop-down list of fixed values; a value from a hand-edited ini that is not
// in the list is shown as is.
bool Choice(const char* label, int& value, const std::vector<Option>& opts) {
    std::string preview = std::to_string(value);
    for (auto& o : opts) if (o.value == value) preview = o.name;
    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::BeginCombo(label, preview.c_str())) {
        for (auto& o : opts) {
            bool sel = o.value == value;
            if (ImGui::Selectable(o.name.c_str(), sel) && !sel) { value = o.value; changed = true; }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void Hint(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", text);
}

bool g_anyRestart = false;
void AfterRestart(bool pending) {
    if (!pending) return;
    g_anyRestart = true;
    ImGui::SameLine();
    ImGui::TextDisabled("(after restart)");
}

const char* Bool(bool b) { return b ? "true" : "false"; }

void Menu() {
    Config& e = g_edit;
    g_anyRestart = false;

    ImGui::SeparatorText("Display");
    {
        int res = e.width > 0 && e.height > 0 ? e.width * 10000 + e.height : 0;
        const Resolution desk = DesktopResolution();
        std::vector<Option> opts = { { 0, "Desktop (" + std::to_string(desk.w) + " x " + std::to_string(desk.h) + ")" } };
        for (auto [w, h] : { std::pair{ 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3200, 1800 }, { 3840, 2160 } })
            if (w <= desk.w && h <= desk.h) // larger than the screen would only be downscaled again
                opts.push_back({ w * 10000 + h, std::to_string(w) + " x " + std::to_string(h) });
        if (res && std::none_of(opts.begin(), opts.end(), [&](auto& o) { return o.value == res; }))
            opts.push_back({ res, std::to_string(e.width) + " x " + std::to_string(e.height) });
        if (Choice("Resolution", res, opts)) {
            e.width = res / 10000; e.height = res % 10000;
            Save("Display", "Width", std::to_string(e.width));
            Save("Display", "Height", std::to_string(e.height));
        }
        Hint("Output resolution (16:9). Desktop uses your monitor's resolution.");
        AfterRestart((e.width != g_cfg.width || e.height != g_cfg.height) && !hooks::CanRebuildDisplay());
    }
    if (ImGui::Checkbox("Borderless window", &e.borderless)) Save("Display", "Borderless", Bool(e.borderless));
    Hint("Borderless fullscreen window instead of exclusive fullscreen.");
    AfterRestart((e.borderless != g_cfg.borderless) && !hooks::CanRebuildDisplay());
    if (ImGui::Checkbox("Render at full resolution", &e.nativeResolution))
        Save("Display", "NativeResolution", Bool(e.nativeResolution));
    Hint("Render the game at the output resolution instead of 1280x720 stretched.");
    AfterRestart((e.nativeResolution != g_cfg.nativeResolution) && !hooks::CanRebuildDisplay());

    ImGui::SeparatorText("Graphics");
    {
        int aa = static_cast<int>(e.antiAliasing);
        if (Choice("Anti-aliasing", aa, { { 0, "Off" }, { 1, "SMAA" }, { 2, "SMAA + FXAA" } })) {
            static const char* const kNames[] = { "Off", "SMAA", "SMAA+FXAA" };
            e.antiAliasing = static_cast<AntiAliasing>(aa);
            Save("Graphics", "AntiAliasing", kNames[aa]);
        }
        Hint("SMAA smooths jagged edges; the HUD stays sharp. SMAA + FXAA also smooths shimmer and thin "
             "detail, but softens the image a little.");
    }
    {
        const int hz = MonitorRefreshRate();
        std::vector<Option> opts = { { 30, "30" }, { 60, "60" } };
        for (int f : { 90, 120, 144, 165, 180, 240, 300, 360 })
            if (f <= hz) opts.push_back({ f, std::to_string(f) });
        opts.push_back({ 0, "Monitor (" + std::to_string(hz) + " Hz)" });
        if (Choice("Frame rate", e.frameRate, opts)) Save("Graphics", "FrameRate", std::to_string(e.frameRate));
        Hint("Higher is smoother; the game runs at the same speed at any rate. The game alone runs at about 59.");
    }
    if (Choice("Texture filtering", e.anisotropy,
               { { 0, "Game default" }, { 2, "2x anisotropic" }, { 4, "4x anisotropic" }, { 8, "8x anisotropic" }, { 16, "16x anisotropic" } }))
        Save("Graphics", "Anisotropy", std::to_string(e.anisotropy));
    Hint("Sharper textures at an angle (floors, walls). Applies as the game redraws them.");
    if (Choice("Shadow quality", e.shadowResolution,
               { { 1024, "Game default (1024)" }, { 2048, "2048" }, { 4096, "4096" }, { 8192, "8192" } }))
        Save("Graphics", "ShadowResolution", std::to_string(e.shadowResolution));
    Hint("Shadow map resolution. Higher is sharper.");
    AfterRestart((e.shadowResolution != g_cfg.shadowResolution) && !hooks::CanRebuildDisplay());

    ImGui::SeparatorText("Startup");
    if (ImGui::Checkbox("Skip intro", &e.skipIntro)) Save("Startup", "SkipIntro", Bool(e.skipIntro));
    AfterRestart(e.skipIntro != g_cfg.skipIntro);
    Hint("Skip the startup logos and intro movies (the short DLC check stays).");
    if (ImGui::Checkbox("Load save automatically", &e.autoLoadOnStart))
        Save("Startup", "AutoLoadOnStart", Bool(e.autoLoadOnStart));
    Hint("Skip the save prompts at startup and load your save.");
    AfterRestart(e.autoLoadOnStart != g_cfg.autoLoadOnStart);

    ImGui::SeparatorText("Movies");
    if (ImGui::Checkbox("Skip empty movies", &e.skipPlaceholders))
        Save("Movies", "SkipPlaceholders", Bool(e.skipPlaceholders));
    Hint("37 cutscenes in the PC version are 1-second black placeholders. Skip them.");

    ImGui::SeparatorText("Keyboard");
    if (ImGui::Checkbox("Alt+F4 quits", &e.enableAltF4)) Save("Keyboard", "EnableAltF4", Bool(e.enableAltF4));
    Hint("Alt+F4 asks to quit the game (the game's own prompt).");
    if (ImGui::Checkbox("Windows key works", &e.enableWinKey)) Save("Keyboard", "EnableWinKey", Bool(e.enableWinKey));
    Hint("The Windows key opens the Start menu.");

    ImGui::SeparatorText("Menu");
    {
        std::vector<Option> keys;
        for (int i = 0; i < KeyCount(); ++i) keys.push_back({ KeyAt(i), KeyName(KeyAt(i)) });
        if (Choice("Menu key", e.menuKey, keys)) Save("Overlay", "MenuKey", KeyName(e.menuKey));
    }

    if (ImGui::CollapsingHeader("Debug")) {
        if (ImGui::Checkbox("Log movies", &e.logMovies)) Save("Movies", "LogMovies", Bool(e.logMovies));
        if (ImGui::Checkbox("Log render targets", &e.logRenderTargets))
            Save("Debug", "LogRenderTargets", Bool(e.logRenderTargets));
        if (ImGui::Checkbox("Verbose log", &e.verbose)) Save("Debug", "Verbose", Bool(e.verbose));
    }

    ImGui::Spacing();
    if (g_saveError) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Could not save OPPW3Fix.ini (see OPPW3Fix.log).");
    if (g_anyRestart) ImGui::TextDisabled("Some changes apply after restarting the game.");
    ImGui::TextDisabled("%s closes this menu. Changes are saved to OPPW3Fix.ini.", KeyName(g_cfg.menuKey));
}

// The notice's opacity now (0 = not shown), and its first-show bookkeeping.
float WelcomeAlpha() {
    if (g_welcomeDone) return 0.0f;
    if (!g_cfg.showWelcome) { g_welcomeDone = true; return 0.0f; }
    const DWORD now = GetTickCount();
    if (!g_firstPresent) g_firstPresent = now;
    if (now - g_firstPresent < kWelcomeDelay) return 0.0f;
    if (!g_welcomeAt) {
        g_welcomeAt = now;
        g_edit.showWelcome = false; // shown once: off from now on
        Save("Overlay", "ShowWelcome", "false");
        spdlog::info("Menu: welcome notice shown");
    }
    const DWORD t = now - g_welcomeAt;
    if (t >= kWelcomeTime || g_open) { g_welcomeDone = true; return 0.0f; }
    const DWORD edge = std::min(t, kWelcomeTime - t);
    return edge < kWelcomeFade ? static_cast<float>(edge) / kWelcomeFade : 1.0f;
}

void Welcome(float alpha) {
    const float m = ImGui::GetFontSize() * 2.0f; // where the menu opens
    ImGui::SetNextWindowPos(ImVec2(m, m), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##welcome", nullptr, flags)) {
        ImGui::Text("Welcome to OPPW3Fix v%s!", OPPW3FIX_VERSION);
        ImGui::Text("Press %s to open the configuration menu.", KeyName(g_cfg.menuKey));
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void Draw(IDirect3DDevice9* dev, float welcome) {
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return;
    D3DSURFACE_DESC bd{};
    bb->GetDesc(&bd);
    RECT rc{};
    GetClientRect(g_wnd, &rc);
    g_mouseScaleX = rc.right > 0 ? static_cast<float>(bd.Width) / rc.right : 1.0f;
    g_mouseScaleY = rc.bottom > 0 ? static_cast<float>(bd.Height) / rc.bottom : 1.0f;

    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::GetIO().DisplaySize = ImVec2(static_cast<float>(bd.Width), static_cast<float>(bd.Height));
    ImGui::GetIO().MouseDrawCursor = g_open; // the notice alone shows no cursor
    ImGui::NewFrame();

    bool keepOpen = true;
    if (g_open) {
        const float m = ImGui::GetFontSize() * 2.0f;
        ImGui::SetNextWindowPos(ImVec2(m, m), ImGuiCond_FirstUseEver);
        if (g_justOpened) { ImGui::SetNextWindowFocus(); g_justOpened = false; }
        if (ImGui::Begin("OPPW3Fix settings", &keepOpen, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse))
            Menu();
        ImGui::End();
    }
    if (welcome > 0.0f) Welcome(welcome);
    ImGui::Render();
    if (!keepOpen) { g_open = false; spdlog::debug("Menu: closed"); }

    // Draw on the back buffer, then put back what the game had set.
    g_ownDraw = true;
    IDirect3DSurface9* oldRT = nullptr;
    IDirect3DSurface9* oldDS = nullptr;
    D3DVIEWPORT9 oldVp{};
    dev->GetRenderTarget(0, &oldRT);
    dev->GetDepthStencilSurface(&oldDS);
    dev->GetViewport(&oldVp);
    dev->SetRenderTarget(0, bb);
    dev->SetDepthStencilSurface(nullptr);
    if (SUCCEEDED(dev->BeginScene())) {
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        dev->EndScene();
    }
    dev->SetRenderTarget(0, oldRT);
    dev->SetDepthStencilSurface(oldDS);
    dev->SetViewport(&oldVp);
    if (oldRT) oldRT->Release();
    if (oldDS) oldDS->Release();
    bb->Release();
    g_ownDraw = false;
}
} // namespace

namespace overlay {
bool IsOpen() { return g_open; }

void OnPresent(IDirect3DDevice9* dev) {
    CheckIniChanged();

    HookWindow(dev);
    if (g_togglePending.exchange(false)) {
        g_open = !g_open;
        g_justOpened = g_open;
        spdlog::debug("Menu: {}", g_open ? "opened" : "closed");
    }

    float welcome = WelcomeAlpha();
    if ((g_open || welcome > 0.0f) && !Setup(dev)) { g_open = false; welcome = 0.0f; }
    if (g_open || welcome > 0.0f) Draw(dev, welcome);
}

void OnLostDevice() {
    if (g_ready) ImGui_ImplDX9_InvalidateDeviceObjects();
}
void OnResetDone() {
    if (g_ready) ImGui_ImplDX9_CreateDeviceObjects();
}
} // namespace overlay
