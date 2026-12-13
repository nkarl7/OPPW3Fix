// Direct3D 9 hooks: back buffer size, borderless, anisotropic filtering.
//
// The back buffer keeps the size the game asks for. With NativeResolution
// (patch_resolution.cpp) that is already the target resolution; otherwise
// Present stretches the game's size to the borderless window. Never enlarge
// the back buffer here: the game's depth buffer would stay smaller, and D3D9
// refuses draws into a render target larger than its depth buffer.
#include "common.hpp"
#include "iat.hpp"
#include "overlay.hpp"
#include "smaa.hpp"
#include <d3d9.h>
#include <algorithm>
#include <cstdio>
#include <string>

using Direct3DCreate9_t = IDirect3D9*(WINAPI*)(UINT);
using CreateDevice_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using Reset_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using SetSamplerState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
using SetViewport_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
using Present_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using DrawPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexedPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using SetRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using CreateTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
using CreateRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9**, HANDLE*);
using CreateDepthStencilSurface_t = CreateRenderTarget_t;

// Vtable slots (d3d9.h declaration order).
enum : int {
    kD3D9_CreateDevice = 16,
    kDev_Reset = 16, kDev_Present = 17, kDev_DrawPrimitive = 81, kDev_DrawIndexedPrimitive = 82,
    kDev_CreateTexture = 23, kDev_CreateRenderTarget = 28,
    kDev_CreateDepthStencilSurface = 29, kDev_SetRenderTarget = 37,
    kDev_SetViewport = 47, kDev_SetSamplerState = 69,
};

static Direct3DCreate9_t oDirect3DCreate9;
static CreateDevice_t oCreateDevice;

// d3d9.dll uses more than one device vtable (pure vs. non-pure devices, for
// example), and the game creates a probe device before the real one. So each
// vtable is patched separately and keeps its own originals.
struct DeviceVtbl {
    void** vtbl = nullptr;
    Reset_t Reset = nullptr;
    Present_t Present = nullptr;
    DrawPrimitive_t DrawPrimitive = nullptr;
    DrawIndexedPrimitive_t DrawIndexedPrimitive = nullptr;
    SetSamplerState_t SetSamplerState = nullptr;
    SetViewport_t SetViewport = nullptr;
    SetRenderTarget_t SetRenderTarget = nullptr;
    CreateTexture_t CreateTexture = nullptr;
    CreateRenderTarget_t CreateRenderTarget = nullptr;
    CreateDepthStencilSurface_t CreateDepthStencilSurface = nullptr;
};
static DeviceVtbl g_vtbls[4];
static int g_vtblCount = 0;

static DeviceVtbl& Orig(IDirect3DDevice9* dev) {
    void** vtbl = *reinterpret_cast<void***>(dev);
    for (int i = 0; i < g_vtblCount; ++i)
        if (g_vtbls[i].vtbl == vtbl) return g_vtbls[i];
    return g_vtbls[0]; // unreachable: hooks only run on vtables we patched
}

// Verbose: say once that a hook really runs on the live device.
#define LOG_FIRST_CALL(...)                                          \
    do {                                                             \
        static bool seen_ = false;                                   \
        if (!seen_) { seen_ = true; spdlog::debug(__VA_ARGS__); }    \
    } while (0)

static IDirect3DSurface9* g_backBuffer = nullptr; // not AddRef'd: identity check only
static bool g_rtIsBackBuffer = true;
static IDirect3DSurface9* g_rt0 = nullptr; // game's render target 0 (identity only)
static DWORD g_deviceMaxAniso = 16;
bool g_ownDraw = false;

// Anisotropy as set now (the menu can change it while the game runs).
static DWORD MaxAniso() { return std::min<DWORD>(g_cfg.anisotropy, g_deviceMaxAniso); }

static void RefreshBackBuffer(IDirect3DDevice9* dev) {
    IDirect3DSurface9* bb = nullptr;
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
        g_backBuffer = bb;
        bb->Release();
    }
    g_rtIsBackBuffer = true;
    g_rt0 = nullptr;
}

// Rewrite the present parameters the game asked for.
static void FixPresentParams(D3DPRESENT_PARAMETERS* pp, HWND hwnd) {
    if (!pp) return;
    ResolveTargetResolution();
    g_game = { (int)pp->BackBufferWidth, (int)pp->BackBufferHeight };
    spdlog::info("Game requested {}x{} {} (format {}, refresh {}, interval {:#x})", pp->BackBufferWidth,
                 pp->BackBufferHeight, pp->Windowed ? "windowed" : "fullscreen", (int)pp->BackBufferFormat,
                 pp->FullScreen_RefreshRateInHz, pp->PresentationInterval);
    if (!g_game.w || !g_game.h) { // windowed games may pass 0 = "use client size"
        RECT r; GetClientRect(hwnd ? hwnd : g_hwnd, &r);
        g_game = { (int)r.right, (int)r.bottom };
    }
    if (g_cfg.borderless) {
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
    }
    spdlog::info("Back buffer {}x{} {}, shown at {}x{}", g_game.w, g_game.h,
                 pp->Windowed ? "windowed" : "fullscreen", g_target.w, g_target.h);
}

// ---------------------------------------------------------------- device

static HRESULT STDMETHODCALLTYPE hkReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    smaa::OnLostDevice(); // our default-pool buffers must go before Reset
    overlay::OnLostDevice();
    FixPresentParams(pp, nullptr);
    HRESULT hr = Orig(dev).Reset(dev, pp);
    if (SUCCEEDED(hr)) { RefreshBackBuffer(dev); hooks::ApplyBorderless(g_hwnd); overlay::OnResetDone(); }
    else spdlog::error("Reset failed: {:#x}", (unsigned)hr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE hkSetRenderTarget(IDirect3DDevice9* dev, DWORD idx, IDirect3DSurface9* s) {
    if (idx == 0) { g_rtIsBackBuffer = (s == g_backBuffer); if (!g_ownDraw) g_rt0 = s; }
    return Orig(dev).SetRenderTarget(dev, idx, s);
}

// Logging only. The game sizes its viewports from the real back buffer, so
// they must not be scaled: doubling a 2560x1440 viewport made every draw
// fail (black screen). Kept to see what the game does at other sizes.
static HRESULT STDMETHODCALLTYPE hkSetViewport(IDirect3DDevice9* dev, const D3DVIEWPORT9* vp) {
    if (vp && g_rtIsBackBuffer)
        LOG_FIRST_CALL("First back-buffer viewport: {},{} {}x{}", vp->X, vp->Y, vp->Width, vp->Height);
    return Orig(dev).SetViewport(dev, vp);
}

// ---- anti-aliasing: find the copy of the final scene to the back buffer ----
// The game draws its finished 3D image into a full-size render-target texture
// and copies it to the back buffer with one draw before the HUD.
// The first back-buffer draw of a frame that samples such a texture is that
// copy: SMAA runs on the texture just before.
// Comic scenes draw in layers: the 2D panel is copied first, then the talking
// 3D models are drawn into the same texture and laid over the back buffer
// with another draw, once per layer. So SMAA also runs on any later
// back-buffer draw whose full-size texture has had 3D drawn into it since
// (with alpha edges: the models sit on a transparent background).
static bool g_aaDone = false; // first copy of the frame done
static IDirect3DSurface9* g_fresh3D[8]; // targets with 3D drawn in since their last SMAA
static int g_fresh3DCount = 0;

// A draw into a texture target that looks like 3D (shaded, many triangles).
static void Note3DDraw(IDirect3DDevice9* dev, UINT prims) {
    if (g_ownDraw || g_rtIsBackBuffer || !g_rt0 || prims < 64 || g_cfg.antiAliasing == AntiAliasing::Off) return;
    for (int i = 0; i < g_fresh3DCount; ++i)
        if (g_fresh3D[i] == g_rt0) return;
    if (g_fresh3DCount == (int)std::size(g_fresh3D)) return;
    IDirect3DPixelShader9* ps = nullptr;
    if (FAILED(dev->GetPixelShader(&ps)) || !ps) return;
    ps->Release();
    g_fresh3D[g_fresh3DCount++] = g_rt0;
}
// Was 3D drawn into this texture since its last SMAA? Clears the mark.
static bool TakeFresh3D(IDirect3DTexture9* tex) {
    IDirect3DSurface9* s = nullptr;
    if (FAILED(tex->GetSurfaceLevel(0, &s)) || !s) return false;
    s->Release();
    for (int i = 0; i < g_fresh3DCount; ++i)
        if (g_fresh3D[i] == s) { g_fresh3D[i] = g_fresh3D[--g_fresh3DCount]; return true; }
    return false;
}

static void MaybeAntiAlias(IDirect3DDevice9* dev) {
    if (!g_rtIsBackBuffer || g_ownDraw || g_cfg.antiAliasing == AntiAliasing::Off) return;
    IDirect3DBaseTexture9* base = nullptr;
    if (FAILED(dev->GetTexture(0, &base)) || !base) return;
    IDirect3DTexture9* tex = nullptr;
    if (base->GetType() == D3DRTYPE_TEXTURE) tex = static_cast<IDirect3DTexture9*>(base);
    D3DSURFACE_DESC td{}, bd{};
    if (tex && SUCCEEDED(tex->GetLevelDesc(0, &td)) && (td.Usage & D3DUSAGE_RENDERTARGET) && g_backBuffer &&
        SUCCEEDED(g_backBuffer->GetDesc(&bd)) && td.Width == bd.Width && td.Height == bd.Height) {
        bool fresh = TakeFresh3D(tex);
        const bool fxaa = g_cfg.antiAliasing == AntiAliasing::SMAA_FXAA;
        if (!g_aaDone) {
            g_aaDone = true;
            smaa::Apply(dev, tex, false, fxaa);
        } else if (fresh) {
            smaa::Apply(dev, tex, true, fxaa);
        }
    }
    base->Release();
}

static HRESULT STDMETHODCALLTYPE hkDrawPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT start, UINT n) {
    MaybeAntiAlias(dev);
    Note3DDraw(dev, n);
    return Orig(dev).DrawPrimitive(dev, t, start, n);
}
static HRESULT STDMETHODCALLTYPE hkDrawIndexedPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minV,
                                                        UINT numV, UINT start, UINT n) {
    MaybeAntiAlias(dev);
    Note3DDraw(dev, n);
    return Orig(dev).DrawIndexedPrimitive(dev, t, base, minV, numV, start, n);
}
static HRESULT STDMETHODCALLTYPE hkPresent(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd,
                                           const RGNDATA* dirty) {
    g_aaDone = false;
    g_fresh3DCount = 0;
    overlay::OnPresent(dev);
    smoke::OnPresent();
    hooks::DisplayTick();
    return Orig(dev).Present(dev, src, dst, wnd, dirty);
}

static HRESULT STDMETHODCALLTYPE hkSetSamplerState(IDirect3DDevice9* dev, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) {
    auto& o = Orig(dev);
    if (g_ownDraw) return o.SetSamplerState(dev, sampler, type, value);
    // Pixel shader samplers only (vertex texture samplers start at 256).
    if (g_cfg.anisotropy > 0 && sampler < D3DVERTEXTEXTURESAMPLER0) {
        if (type == D3DSAMP_MINFILTER && (value == D3DTEXF_LINEAR || value == D3DTEXF_ANISOTROPIC)) {
            LOG_FIRST_CALL("First min filter forced to anisotropic x{}", MaxAniso());
            o.SetSamplerState(dev, sampler, D3DSAMP_MAXANISOTROPY, MaxAniso());
            value = D3DTEXF_ANISOTROPIC;
        } else if (type == D3DSAMP_MAXANISOTROPY) {
            value = MaxAniso();
        }
    }
    return o.SetSamplerState(dev, sampler, type, value);
}

// Discovery logging: tells us which internal buffers are tied to 1280x720.
// The call stack (innermost first, exe addresses at base 0x400000) shows
// which game code chose each size; frames outside the exe are skipped.
static std::string CallerStack() {
    void* frames[16];
    USHORT n = RtlCaptureStackBackTrace(1, 16, frames, nullptr);
    std::string out;
    char buf[16];
    for (USHORT i = 0; i < n; ++i) {
        if (!InExe(frames[i])) continue;
        snprintf(buf, sizeof(buf), "%s%06X", out.empty() ? "" : " < ", (unsigned)ExeVA(frames[i]));
        out += buf;
    }
    return out;
}
static HRESULT STDMETHODCALLTYPE hkCreateTexture(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage,
                                                 D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** tex, HANDLE* sh) {
    if (g_cfg.logRenderTargets && (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)))
        spdlog::info("RT texture {}x{} fmt {} usage {:#x} stack {}", w, h, (int)fmt, usage, CallerStack());
    return Orig(dev).CreateTexture(dev, w, h, levels, usage, fmt, pool, tex, sh);
}
static HRESULT STDMETHODCALLTYPE hkCreateRenderTarget(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms,
                                                      DWORD q, BOOL lock, IDirect3DSurface9** s, HANDLE* sh) {
    if (g_cfg.logRenderTargets) spdlog::info("RT surface {}x{} fmt {} ms {} stack {}", w, h, (int)fmt, (int)ms, CallerStack());
    return Orig(dev).CreateRenderTarget(dev, w, h, fmt, ms, q, lock, s, sh);
}
static HRESULT STDMETHODCALLTYPE hkCreateDepthStencilSurface(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms,
                                                             DWORD q, BOOL discard, IDirect3DSurface9** s, HANDLE* sh) {
    if (g_cfg.logRenderTargets) spdlog::info("DS surface {}x{} fmt {} ms {} stack {}", w, h, (int)fmt, (int)ms, CallerStack());
    return Orig(dev).CreateDepthStencilSurface(dev, w, h, fmt, ms, q, discard, s, sh);
}

static void HookDevice(IDirect3DDevice9* dev) {
    D3DCAPS9 caps{};
    if (SUCCEEDED(dev->GetDeviceCaps(&caps)) && caps.MaxAnisotropy) g_deviceMaxAniso = caps.MaxAnisotropy;
    spdlog::info("Anisotropy: {} (device max {})", g_cfg.anisotropy ? MaxAniso() : 0, caps.MaxAnisotropy);

    void** vtbl = *reinterpret_cast<void***>(dev);
    for (int i = 0; i < g_vtblCount; ++i)
        if (g_vtbls[i].vtbl == vtbl) { spdlog::debug("Device vtable {} already hooked", (void*)vtbl); RefreshBackBuffer(dev); return; }
    if (g_vtblCount == (int)std::size(g_vtbls)) {
        spdlog::error("Too many device vtables ({}): display fixes not applied to this device", g_vtblCount + 1);
        return;
    }
    DeviceVtbl& o = g_vtbls[g_vtblCount];
    o.vtbl = vtbl;
    o.Reset = PatchVtable(dev, kDev_Reset, hkReset);
    o.Present = PatchVtable(dev, kDev_Present, hkPresent);
    o.DrawPrimitive = PatchVtable(dev, kDev_DrawPrimitive, hkDrawPrimitive);
    o.DrawIndexedPrimitive = PatchVtable(dev, kDev_DrawIndexedPrimitive, hkDrawIndexedPrimitive);
    o.SetRenderTarget = PatchVtable(dev, kDev_SetRenderTarget, hkSetRenderTarget);
    o.SetViewport = PatchVtable(dev, kDev_SetViewport, hkSetViewport);
    o.SetSamplerState = PatchVtable(dev, kDev_SetSamplerState, hkSetSamplerState);
    // Patched unconditionally so the originals are always known; the hooks
    // themselves only log when LogRenderTargets is on.
    o.CreateTexture = PatchVtable(dev, kDev_CreateTexture, hkCreateTexture);
    o.CreateRenderTarget = PatchVtable(dev, kDev_CreateRenderTarget, hkCreateRenderTarget);
    o.CreateDepthStencilSurface = PatchVtable(dev, kDev_CreateDepthStencilSurface, hkCreateDepthStencilSurface);
    ++g_vtblCount; // publish only once every original is stored
    spdlog::info("Hooked device vtable {} ({} so far)", (void*)vtbl, g_vtblCount);
    RefreshBackBuffer(dev);
}

// ---------------------------------------------------------------- factory

static HRESULT STDMETHODCALLTYPE hkCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                                D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    if (focus && !g_hwnd) g_hwnd = focus;
    D3DPRESENT_PARAMETERS gamePP{};
    if (pp) gamePP = *pp;
    FixPresentParams(pp, focus);
    HRESULT hr = oCreateDevice(d3d, adapter, type, focus, flags, pp, out);
    if (FAILED(hr) && pp) {
        spdlog::error("CreateDevice failed ({:#x}) with our settings, retrying with the game's", (unsigned)hr);
        *pp = gamePP;
        hr = oCreateDevice(d3d, adapter, type, focus, flags, pp, out);
    }
    if (SUCCEEDED(hr) && out && *out) {
        spdlog::debug("CreateDevice: device {} vtable {} type {} flags {:#x}", (void*)*out,
                      (void*)*reinterpret_cast<void***>(*out), (int)type, flags);
        HookDevice(*out);
        // The game's code is loaded and running by now, so game-code
        // patches (pattern scans in .text) are applied from here.
        D3DCAPS9 caps{};
        if (SUCCEEDED((*out)->GetDeviceCaps(&caps)))
            hooks::PatchShadowResolution(std::min(caps.MaxTextureWidth, caps.MaxTextureHeight));
        hooks::PatchSkipLogos();
        hooks::PatchAutoLoad();
        hooks::FindDisplayRebuild();
        hooks::FindFrameRate();
        hooks::ApplyBorderless(pp->hDeviceWindow ? pp->hDeviceWindow : focus);
    }
    return hr;
}

static IDirect3D9* WINAPI hkDirect3DCreate9(UINT sdk) {
    IDirect3D9* d3d = oDirect3DCreate9(sdk);
    spdlog::info("Direct3DCreate9({}) -> {}", sdk, (void*)d3d);
    if (d3d && !oCreateDevice) oCreateDevice = PatchVtable(d3d, kD3D9_CreateDevice, hkCreateDevice);
    return d3d;
}

namespace hooks {
void InstallD3D9() {
    oDirect3DCreate9 = (Direct3DCreate9_t)HookImport("d3d9.dll", "Direct3DCreate9", (void*)hkDirect3DCreate9);
    if (!oDirect3DCreate9) spdlog::error("Could not hook Direct3DCreate9: display fixes disabled");
}
}
