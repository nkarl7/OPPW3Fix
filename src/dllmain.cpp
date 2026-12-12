#include "common.hpp"
#include <spdlog/sinks/basic_file_sink.h>

HMODULE g_self = nullptr;
std::wstring g_dir;

static std::string Narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n ? n - 1 : 0, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

static void Init() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(g_self, buf, MAX_PATH);
    std::wstring self = buf;
    g_dir = self.substr(0, self.find_last_of(L"\\/") + 1);

    try {
        auto log = spdlog::basic_logger_mt("OPPW3Fix", Narrow(g_dir + L"OPPW3Fix.log"), true);
        spdlog::set_default_logger(log);
        spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
        spdlog::flush_on(spdlog::level::info);
    } catch (...) { /* log folder not writable: keep the null logger */ }

    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring exe = buf;
    spdlog::info("OPPW3Fix v{} loaded into {}", OPPW3FIX_VERSION, Narrow(exe));

    std::wstring exeName = exe.substr(exe.find_last_of(L"\\/") + 1);
    if (_wcsicmp(exeName.c_str(), L"oppw3.exe") != 0) {
        spdlog::error("Not oppw3.exe, doing nothing");
        return;
    }

    LoadConfig(g_dir + L"OPPW3Fix.ini");
    if (g_cfg.verbose) { spdlog::set_level(spdlog::level::debug); spdlog::flush_on(spdlog::level::debug); }
    smoke::Init();
    // The target resolution is worked out on first use (window creation),
    // to keep user32 calls out of DllMain.

    // Everything here hooks system DLL calls through the exe's import table.
    // That works before the game's own code is ready to be patched, so it
    // is safe to do straight away. Patches to the game's own code must wait
    // until the game has created its D3D9 device (see hooks_d3d9.cpp).
    hooks::InstallWindow();
    hooks::InstallD3D9();
    hooks::InstallMovie();
    hooks::InstallInput();
    hooks::InstallFrameRate();
    spdlog::info("Init done");
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = mod;
        DisableThreadLibraryCalls(mod);
        // Only pointer writes to the import table happen here, so running
        // under the loader lock is safe and we beat the game's first
        // CreateWindowExA / Direct3DCreate9 calls.
        Init();
    }
    return TRUE;
}
