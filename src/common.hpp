#pragma once
#include <windows.h>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>
#ifdef _MSC_VER
#include <intrin.h>
#define RETURN_ADDRESS() _ReturnAddress()
#else
#define RETURN_ADDRESS() __builtin_return_address(0)
#endif

enum class AntiAliasing { Off, SMAA, SMAA_FXAA }; // SMAA_FXAA: SMAA, then an FXAA-style pass

// Settings read from OPPW3Fix.ini (see config.cpp for defaults).
struct Config {
    // [Display]
    int  width = 0;            // 0 = desktop width
    int  height = 0;           // 0 = desktop height
    bool borderless = true;
    bool nativeResolution = true; // render at the output resolution
    // [Graphics]
    int  anisotropy = 16;      // 0 = leave the game alone
    int  shadowResolution = 4096; // game: 1024
    AntiAliasing antiAliasing = AntiAliasing::SMAA; // game: none
    int  frameRate = 0;        // 0 = monitor refresh rate; game: ~59
    // [Startup]
    bool skipIntro = true;
    bool autoLoadOnStart = true;
    // [Keyboard]
    bool enableAltF4 = true;   // game: Alt+F4 ignored (keyboard taken exclusively)
    bool enableWinKey = true;  // game: Windows key ignored
    // [Overlay]
    int  menuKey = 0x77;       // VK_F8 (F9 is the game's 2P key)
    bool showWelcome = true;   // first-run notice; set to false once shown
    // [Movies]
    bool skipPlaceholders = true;
    bool logMovies = true;
    // [Debug]
    bool logRenderTargets = false;
    bool verbose = false;
};

extern Config g_cfg;
extern HMODULE g_self;
extern std::wstring g_dir; // folder the .asi lives in

// Resolution the mod renders to, and the one the game thinks it has.
struct Resolution { int w = 0, h = 0; };
extern Resolution g_target;
extern Resolution g_game;
extern HWND g_hwnd;

bool LoadConfig(const std::wstring& path);         // into g_cfg; writes defaults if missing
bool ReadConfig(const std::wstring& path, Config& c); // into c (missing keys: defaults)
// Set one value in the ini, keeping everything else (comments included).
bool SaveConfigValue(const std::wstring& path, const char* section, const char* key, const std::string& value);
// Menu key names as written in the ini.
int KeyFromName(const std::string& name); // 0 if unknown
const char* KeyName(int vk);
int KeyCount();
int KeyAt(int i);

// True while the mod draws itself (SMAA, the menu): device hooks leave those
// calls alone.
extern bool g_ownDraw;
void ResolveTargetResolution(); // safe to call repeatedly; resolves once
int MonitorRefreshRate();       // the game's monitor, Hz
void RecomputeTargetResolution(); // after Width/Height change
Resolution DesktopResolution();   // primary monitor, 16:9 fitted

namespace frame_counted {
bool Install();             // after the device exists; false: the popup or reward panel fix is missing (stay at 60)
void SetTimed(bool timed);  // count time (above 60) or frames (the game's own)
}

namespace smoke {
void Init();      // DllMain: test mode if OPPW3Fix.smoketest exists (smoke_test.cpp)
void OnPresent(); // every frame
}

namespace hooks {
void InstallWindow();
void InstallD3D9();
void InstallMovie();
void InstallInput();
void ApplyKeyboardMode(); // after EnableAltF4 / EnableWinKey change
void InstallFrameRate();  // import hook, from DllMain
void FindFrameRate();     // after the device exists
void ApplyFrameRate();    // after a FrameRate change
void ApplyBorderless(HWND hwnd);
void PatchResolutionTable(); // needs g_target; call before the device exists
void PatchShadowResolution(DWORD maxTextureSize); // after the device exists
// Live display changes (settings menu): rewrite the data, then let the game
// rebuild its display the way it does after its own settings change.
bool SetResolutionTable();  // from g_target / NativeResolution
bool SetShadowResolution(); // from g_cfg.shadowResolution
void FindDisplayRebuild();  // after the device exists
bool CanRebuildDisplay();
uint8_t* GameApp(); // the game's app object (0x8C93E8), or nullptr
void RequestDisplayRebuild();  // waits for the title screen if the game is still starting
void DisplayTick();            // every Present: runs a rebuild that waited
bool StartupDone();            // the title screen has been reached (patch_startup.cpp)
void PatchSkipLogos();                            // after the device exists
void PatchAutoLoad();                             // after the device exists
}

// Address as it would be in oppw3.exe loaded at its preferred base 0x400000,
// so log lines match addresses in the file. The exe has ASLR, so raw runtime
// addresses change between boots. Addresses outside the exe are left as-is.
inline bool InExe(const void* p) {
    static const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    static const auto size = reinterpret_cast<const IMAGE_NT_HEADERS*>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.SizeOfImage;
    auto a = reinterpret_cast<uintptr_t>(p);
    return a >= base && a < base + size;
}
inline uintptr_t ExeVA(const void* p) {
    static const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto a = reinterpret_cast<uintptr_t>(p);
    return InExe(p) ? a - base + 0x400000 : a;
}

// The one match of `size` bytes in the named exe section (".text",
// ".rdata"...), or nullptr if there are none or several. pattern.cpp
uint8_t* FindUnique(const char* section, const void* pat, size_t size, size_t align = 1);
// Same with a text pattern, "8B 47 ?? 83 ...", where ?? matches any byte.
uint8_t* FindUnique(const char* section, const char* pattern);
// Every match of a text pattern in the section, in address order.
std::vector<uint8_t*> FindAll(const char* section, const char* pattern);
// Does the text pattern match at `at`?
bool MatchAt(const uint8_t* at, const char* pattern);
// Overwrite bytes in the exe (code or read-only data).
bool WriteBytes(void* dst, const void* src, size_t size);

// Patch one slot of a COM vtable; returns the original function.
template <typename T>
T PatchVtable(void* obj, int index, T replacement) {
    void** vtbl = *reinterpret_cast<void***>(obj);
    if (vtbl[index] == reinterpret_cast<void*>(replacement)) return nullptr; // already patched
    DWORD old;
    VirtualProtect(&vtbl[index], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
    T orig = reinterpret_cast<T>(vtbl[index]);
    vtbl[index] = reinterpret_cast<void*>(replacement);
    VirtualProtect(&vtbl[index], sizeof(void*), old, &old);
    return orig;
}
