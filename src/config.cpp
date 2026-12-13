#include "common.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

Config g_cfg;
Resolution g_target;
Resolution g_game;

static const char* kDefaultIni = R"(; OPPW3Fix configuration
; Delete this file to restore defaults; it is recreated on next launch.

[Display]
; Output resolution. 0 = use your desktop resolution (16:9 only for now).
Width = 0
Height = 0
; Borderless fullscreen window instead of exclusive fullscreen.
Borderless = true
; Render the game at the output resolution above. The game's own options
; stop at 1920x1080, and this replaces them. false = use the game's setting
; (the picture is then stretched to the screen).
NativeResolution = true

[Graphics]
; Anisotropic filtering level: 0 (game default), 2, 4, 8 or 16.
Anisotropy = 16
; Shadow-map size: 1024 (game default), 2048, 4096 or 8192. Higher is
; sharper but uses more video memory (4096: about 128 MB).
ShadowResolution = 4096
; Anti-aliasing: SMAA (smooths jagged edges, cheap; the HUD stays sharp),
; SMAA+FXAA (also smooths shimmer and thin detail, but softens the image a
; little) or Off (game default).
AntiAliasing = SMAA
; Frame rate. Allowed: 0, 30, or 60 to 1000. Nothing between 30 and 60:
; the game only has a 60 and a 30 fps mode. Any other value means 60.
;   0       = your monitor's refresh rate (smoothest), at normal game speed.
;   60      = a true 60 fps (the game alone runs at about 59). Use it if
;             anything looks or plays wrong above 60.
;   30      = the game's own 30 fps mode, for slow PCs.
;   61-1000 = a fixed rate above 60, e.g. 120 or 144.
; The game's own frame rate option has no effect: this setting decides.
FrameRate = 0

[Startup]
; Skip the startup logos and intro movies. The game's short DLC check at
; startup stays (it loads extra costumes and scenarios).
SkipIntro = true
; Load your save at startup without asking: skips the autosave notice,
; "Do you want to load the game?" (answers Yes) and "Loading complete".
AutoLoadOnStart = true

[Keyboard]
; Alt+F4 asks to quit (the game's own prompt). The game normally ignores it.
EnableAltF4 = true
; The Windows key opens the Start menu. The game normally ignores it.
EnableWinKey = true

[Overlay]
; Key that opens the in-game settings menu (changes are saved here).
; F1-F12, Insert, Delete, Home, End, PageUp, PageDown, Pause, ScrollLock,
; Tilde, NumpadMultiply, NumpadDivide, NumpadMinus or NumpadPlus.
MenuKey = F8
; Welcome notice at startup (names the menu key). Turned off by itself once
; it has been shown; set it to true to see it again.
ShowWelcome = true

[Movies]
; 37 cutscene movies in the Steam release are empty 1-second black
; placeholders (the footage is not in the PC version). Skip them instead of
; showing a black flash.
SkipPlaceholders = true
; Write each movie the game plays to OPPW3Fix.log.
LogMovies = true

[Debug]
; Log render-target sizes (used to work out the internal-resolution patch).
LogRenderTargets = false
; Extra detail in the log.
Verbose = false
)";

using IniMap = std::map<std::string, std::map<std::string, std::string>>;

static std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}
static std::string Trim(const std::string& s) {
    auto b = s.find_first_not_of(" \t\r\n");
    auto e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? "" : s.substr(b, e - b + 1);
}

static IniMap Parse(std::istream& in) {
    IniMap ini;
    std::string line, section;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') { section = Lower(Trim(line.substr(1, line.size() - 2))); continue; }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        auto val = Trim(line.substr(eq + 1));
        if (auto c = val.find(';'); c != std::string::npos) val = Trim(val.substr(0, c));
        ini[section][Lower(Trim(line.substr(0, eq)))] = val;
    }
    return ini;
}

static void Get(const IniMap& ini, const char* sec, const char* key, int& out) {
    if (auto s = ini.find(sec); s != ini.end())
        if (auto k = s->second.find(key); k != s->second.end()) {
            try { out = std::stoi(k->second); } catch (...) { spdlog::warn("[{}] {} is not a number", sec, key); }
        }
}
static void Get(const IniMap& ini, const char* sec, const char* key, bool& out) {
    if (auto s = ini.find(sec); s != ini.end())
        if (auto k = s->second.find(key); k != s->second.end()) {
            auto v = Lower(k->second);
            out = (v == "1" || v == "true" || v == "yes" || v == "on");
        }
}

static void Get(const IniMap& ini, const char* sec, const char* key, std::string& out) {
    if (auto s = ini.find(sec); s != ini.end())
        if (auto k = s->second.find(key); k != s->second.end()) out = Lower(k->second);
}

// ---- menu key names -------------------------------------------------------
static const struct { const char* name; int vk; } kKeys[] = {
    { "F1", VK_F1 }, { "F2", VK_F2 }, { "F3", VK_F3 }, { "F4", VK_F4 }, { "F5", VK_F5 }, { "F6", VK_F6 },
    { "F7", VK_F7 }, { "F8", VK_F8 }, { "F9", VK_F9 }, { "F10", VK_F10 }, { "F11", VK_F11 }, { "F12", VK_F12 },
    { "Insert", VK_INSERT }, { "Delete", VK_DELETE }, { "Home", VK_HOME }, { "End", VK_END },
    { "PageUp", VK_PRIOR }, { "PageDown", VK_NEXT }, { "Pause", VK_PAUSE }, { "ScrollLock", VK_SCROLL },
    { "Tilde", VK_OEM_3 }, { "NumpadMultiply", VK_MULTIPLY }, { "NumpadDivide", VK_DIVIDE },
    { "NumpadMinus", VK_SUBTRACT }, { "NumpadPlus", VK_ADD },
};
int KeyFromName(const std::string& name) {
    for (auto& k : kKeys) if (Lower(name) == Lower(k.name)) return k.vk;
    return 0;
}
const char* KeyName(int vk) {
    for (auto& k : kKeys) if (k.vk == vk) return k.name;
    return "?";
}
int KeyCount() { return (int)std::size(kKeys); }
int KeyAt(int i) { return kKeys[i].vk; }

// ---- reading ----------------------------------------------------------------
bool ReadConfig(const std::wstring& wpath, Config& c) {
    std::ifstream f{ std::filesystem::path(wpath) };
    std::stringstream src;
    if (f) src << f.rdbuf(); else src << kDefaultIni;
    // Defaults first, then the user's file, so missing keys keep their default.
    std::stringstream defaults(kDefaultIni);
    IniMap ini = Parse(defaults);
    for (auto& [sec, keys] : Parse(src))
        for (auto& [k, v] : keys) ini[sec][k] = v;

    Get(ini, "display", "width", c.width);
    Get(ini, "display", "height", c.height);
    Get(ini, "display", "borderless", c.borderless);
    Get(ini, "display", "nativeresolution", c.nativeResolution);
    Get(ini, "graphics", "anisotropy", c.anisotropy);
    Get(ini, "graphics", "shadowresolution", c.shadowResolution);
    std::string aa;
    Get(ini, "graphics", "antialiasing", aa);
    if (aa.empty()) {} // missing: the default
    else if (aa == "smaa") c.antiAliasing = AntiAliasing::SMAA;
    else if (aa == "smaa+fxaa") c.antiAliasing = AntiAliasing::SMAA_FXAA;
    else if (aa == "off" || aa == "none" || aa == "false" || aa == "0") c.antiAliasing = AntiAliasing::Off;
    else spdlog::warn("[Graphics] AntiAliasing '{}' not supported, using SMAA", aa);
    Get(ini, "graphics", "framerate", c.frameRate);
    if (c.frameRate != 0 && c.frameRate != 30 && (c.frameRate < 60 || c.frameRate > 1000)) {
        spdlog::warn("[Graphics] FrameRate {} not supported (0, 30, or 60 to 1000), using 60", c.frameRate);
        c.frameRate = 60;
    }
    Get(ini, "startup", "skipintro", c.skipIntro);
    Get(ini, "startup", "autoloadonstart", c.autoLoadOnStart);
    Get(ini, "movies", "logmovies", c.logMovies);
    Get(ini, "movies", "skipplaceholders", c.skipPlaceholders);
    Get(ini, "keyboard", "enablealtf4", c.enableAltF4);
    Get(ini, "keyboard", "enablewinkey", c.enableWinKey);
    std::string key;
    Get(ini, "overlay", "menukey", key);
    if (int vk = KeyFromName(key)) c.menuKey = vk;
    else spdlog::warn("[Overlay] MenuKey '{}' not supported, using F8", key);
    Get(ini, "overlay", "showwelcome", c.showWelcome);
    Get(ini, "debug", "logrendertargets", c.logRenderTargets);
    Get(ini, "debug", "verbose", c.verbose);

    c.anisotropy = std::clamp(c.anisotropy, 0, 16);
    if (int sr = c.shadowResolution; sr != 1024 && sr != 2048 && sr != 4096 && sr != 8192) {
        spdlog::warn("[Graphics] ShadowResolution {} not supported, using 4096", sr);
        c.shadowResolution = 4096;
    }
    return true;
}

bool LoadConfig(const std::wstring& wpath) {
    std::filesystem::path path(wpath);
    if (!std::filesystem::exists(path)) {
        // First run: write the defaults so the user has a file to edit.
        std::ofstream(path) << kDefaultIni;
        spdlog::info("Config: {} not found, wrote defaults", path.filename().string());
    }
    return ReadConfig(wpath, g_cfg);
}

// ---- writing ----------------------------------------------------------------
// Change one value in place: comments, order and line endings stay as they
// are. A missing key is added at the end of its section, a missing section at
// the end of the file.
bool SaveConfigValue(const std::wstring& wpath, const char* section, const char* key, const std::string& value) {
    std::filesystem::path path(wpath);
    std::string text;
    {
        std::ifstream f(path, std::ios::binary);
        std::stringstream ss;
        if (f) ss << f.rdbuf(); else ss << kDefaultIni;
        text = ss.str();
    }
    const std::string eol = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::vector<std::string> lines;
    for (size_t pos = 0; pos <= text.size();) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (!lines.empty() && lines.back().empty()) lines.pop_back(); // trailing newline

    const std::string sec = Lower(section), k = Lower(key);
    std::string cur;
    int secStart = -1, secLastValue = -1;
    bool done = false;
    for (int i = 0; i < (int)lines.size() && !done; ++i) {
        std::string t = Trim(lines[i]);
        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            cur = Lower(Trim(t.substr(1, t.size() - 2)));
            if (cur == sec) secStart = i;
            continue;
        }
        if (cur != sec || t.empty() || t[0] == ';' || t[0] == '#') continue;
        auto eq = t.find('=');
        if (eq == std::string::npos) continue;
        secLastValue = i;
        if (Lower(Trim(t.substr(0, eq))) == k) {
            lines[i] = Trim(t.substr(0, eq)) + " = " + value;
            done = true;
        }
    }
    if (!done) {
        if (secStart < 0) {
            lines.push_back("");
            lines.push_back(std::string("[") + section + "]");
            lines.push_back(std::string(key) + " = " + value);
        } else {
            int at = (secLastValue >= 0 ? secLastValue : secStart) + 1;
            lines.insert(lines.begin() + at, std::string(key) + " = " + value);
        }
    }
    std::string out;
    for (auto& l : lines) out += l + eol;

    // Write a temporary file next to it, then swap it in.
    std::filesystem::path tmp = path;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f || !(f << out)) { spdlog::error("Config: could not write {}", tmp.filename().string()); return false; }
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        spdlog::error("Config: could not replace {} ({})", path.filename().string(), GetLastError());
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

void ResolveTargetResolution() {
    static bool done = false;
    if (done) return;
    done = true;
    RecomputeTargetResolution();
}

Resolution DesktopResolution() {
    // Desktop size of the primary monitor (the game opens there).
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    int w = mi.rcMonitor.right - mi.rcMonitor.left;
    int h = mi.rcMonitor.bottom - mi.rcMonitor.top;
    // 16:9 only for now: fit the largest 16:9 area inside the desktop.
    if (w * 9 != h * 16) {
        int fitW = std::min(w, h * 16 / 9);
        h = fitW * 9 / 16;
        w = fitW;
    }
    return { w, h };
}

void RecomputeTargetResolution() {
    g_target = g_cfg.width > 0 && g_cfg.height > 0 ? Resolution{ g_cfg.width, g_cfg.height } : DesktopResolution();
    spdlog::info("Target resolution: {}x{}", g_target.w, g_target.h);
}
