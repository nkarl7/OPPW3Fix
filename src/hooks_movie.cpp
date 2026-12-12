// Movie playback (DirectShow).
//
// The game plays WMV9 (WMV3 + WMA2) files from FILE_DX9/MOVIE and
// FILE_DX9/EVENT/COMIX_EVENT/MOVIE_WMV through a DirectShow filter graph
// with its own "VideoTextureRenderer" filter. 37 of the Steam files are
// 21,191-byte placeholders (one second of black, no audio).
//
// This logs every movie the game opens. SkipPlaceholders (default on)
// refuses to open the placeholders: the game's movie scene then ends at once
// and returns where it came from (tested in game, also several in a row).
//
// SkipIntro: the first time each intro movie plays, IMediaControl::Run
// seeks it to its last 0.1 s, so it ends through the game's normal
// end-of-movie path.
#include "common.hpp"
#include "iat.hpp"
#include <dshow.h>
#include <mutex>
#include <vector>

using CoCreateInstance_t = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
using RenderFile_t = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, LPCWSTR, LPCWSTR);
using AddSourceFilter_t = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, LPCWSTR, LPCWSTR, IUnknown**);

static CoCreateInstance_t oCoCreateInstance;
static RenderFile_t oRenderFile;
static AddSourceFilter_t oAddSourceFilter;
using Run_t = HRESULT(STDMETHODCALLTYPE*)(IUnknown*);
static Run_t oRun;

// {E436EBB3-524F-11CE-9F53-0020AF0BA770}
static const GUID kCLSID_FilterGraph = { 0xe436ebb3, 0x524f, 0x11ce, { 0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } };
enum : int { kGB_RenderFile = 13, kGB_AddSourceFilter = 14 }; // IGraphBuilder slots
enum : int { kMC_Run = 7 }; // IMediaControl slot (after IUnknown and IDispatch)

// Intro movies, by file name (case-insensitive). PM021 is the opening:
// _EU or _NA depending on region.
static const wchar_t* const kIntroMovies[] = { L"OMEGA_LOGO.wmv", L"PM021_EU.wmv", L"PM021_NA.wmv" };
static bool g_introPlayed[std::size(kIntroMovies)];

// Graphs (by IUnknown identity) whose next Run should skip to the end.
static std::mutex g_mtx;
static std::vector<IUnknown*> g_skipGraphs;

constexpr LONGLONG kPlaceholderSize = 21191;
constexpr HRESULT kVFW_E_NOT_FOUND = (HRESULT)0x80040216;

static std::string Narrow(LPCWSTR w) {
    if (!w) return "(null)";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n ? n - 1 : 0, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

static bool IsPlaceholder(LPCWSTR path) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!path || !GetFileAttributesExW(path, GetFileExInfoStandard, &fa)) return false;
    LARGE_INTEGER size{ { fa.nFileSizeLow, (LONG)fa.nFileSizeHigh } };
    return size.QuadPart == kPlaceholderSize;
}

static IUnknown* Identity(IUnknown* p) {
    IUnknown* id = nullptr;
    if (p && SUCCEEDED(p->QueryInterface(IID_IUnknown, (void**)&id)) && id) id->Release(); // identity only
    return id;
}

// First play of an intro movie? (File names only; the game passes relative paths.)
static bool IsFirstIntro(LPCWSTR path) {
    if (!path) return false;
    const wchar_t* name = path;
    for (const wchar_t* p = path; *p; ++p) if (*p == L'/' || *p == L'\\') name = p + 1;
    for (size_t i = 0; i < std::size(kIntroMovies); ++i)
        if (_wcsicmp(name, kIntroMovies[i]) == 0) {
            if (g_introPlayed[i]) return false;
            g_introPlayed[i] = true;
            return true;
        }
    return false;
}

static bool Inspect(IUnknown* gb, LPCWSTR file) {
    bool ph = IsPlaceholder(file);
    if (g_cfg.logMovies) spdlog::info("Movie: {}{}", Narrow(file), ph ? "  [placeholder]" : "");
    if (ph && g_cfg.skipPlaceholders) { spdlog::info("  skipped (SkipPlaceholders)"); return true; }
    if (g_cfg.skipIntro && IsFirstIntro(file)) {
        std::lock_guard lock(g_mtx);
        g_skipGraphs.push_back(Identity(gb));
        spdlog::info("  intro movie: will skip to the end (SkipIntro)");
    }
    return false;
}

static HRESULT STDMETHODCALLTYPE hkRun(IUnknown* mc) {
    IUnknown* id = Identity(mc);
    bool skip = false;
    {
        std::lock_guard lock(g_mtx);
        for (auto it = g_skipGraphs.begin(); it != g_skipGraphs.end(); ++it)
            if (*it == id) { g_skipGraphs.erase(it); skip = true; break; }
    }
    if (skip) {
        IMediaSeeking* ms = nullptr;
        if (SUCCEEDED(mc->QueryInterface(IID_IMediaSeeking, (void**)&ms)) && ms) {
            LONGLONG dur = 0;
            HRESULT hr = ms->GetDuration(&dur); // 100 ns units by default
            if (SUCCEEDED(hr) && dur > 0) {
                LONGLONG pos = dur > 1000000 ? dur - 1000000 : 0; // last 0.1 s
                hr = ms->SetPositions(&pos, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning);
            }
            if (FAILED(hr)) spdlog::warn("  SkipIntro: seek failed ({:#x}), movie plays normally", (unsigned)hr);
            else spdlog::info("  SkipIntro: skipped {:.1f} s", dur / 1e7);
            ms->Release();
        }
    }
    return oRun(mc);
}

static HRESULT STDMETHODCALLTYPE hkRenderFile(IUnknown* gb, LPCWSTR file, LPCWSTR list) {
    if (Inspect(gb, file)) return kVFW_E_NOT_FOUND;
    HRESULT hr = oRenderFile(gb, file, list);
    if (FAILED(hr)) spdlog::warn("  RenderFile failed: {:#x}", (unsigned)hr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE hkAddSourceFilter(IUnknown* gb, LPCWSTR file, LPCWSTR name, IUnknown** filter) {
    if (Inspect(gb, file)) return kVFW_E_NOT_FOUND;
    HRESULT hr = oAddSourceFilter(gb, file, name, filter);
    if (FAILED(hr)) spdlog::warn("  AddSourceFilter failed: {:#x}", (unsigned)hr);
    return hr;
}

static HRESULT WINAPI hkCoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD ctx, REFIID iid, LPVOID* out) {
    HRESULT hr = oCoCreateInstance(clsid, outer, ctx, iid, out);
    if (g_cfg.verbose) {
        wchar_t s[64]; StringFromGUID2(clsid, s, 64);
        spdlog::debug("CoCreateInstance {} -> {:#x}", Narrow(s), (unsigned)hr);
    }
    if (SUCCEEDED(hr) && out && *out && IsEqualGUID(clsid, kCLSID_FilterGraph)) {
        // Query IGraphBuilder ({56A868A9-0AD4-11CE-B03A-0020AF0BA770}) to get the right vtable.
        static const GUID kIID_IGraphBuilder = { 0x56a868a9, 0x0ad4, 0x11ce, { 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } };
        IUnknown* gb = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(kIID_IGraphBuilder, (void**)&gb)) && gb) {
            if (!oRenderFile) {
                oRenderFile = PatchVtable(gb, kGB_RenderFile, hkRenderFile);
                oAddSourceFilter = PatchVtable(gb, kGB_AddSourceFilter, hkAddSourceFilter);
                spdlog::info("Hooked DirectShow filter graph");
            }
            gb->Release();
        }
        IUnknown* mc = nullptr;
        if (g_cfg.skipIntro && !oRun &&
            SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_IMediaControl, (void**)&mc)) && mc) {
            oRun = PatchVtable(mc, kMC_Run, hkRun);
            mc->Release();
        }
    }
    return hr;
}

namespace hooks {
void InstallMovie() {
    oCoCreateInstance = (CoCreateInstance_t)HookImport("ole32.dll", "CoCreateInstance", (void*)hkCoCreateInstance);
}
}
