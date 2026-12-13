// SMAA 1x (preset High) on the game's final 3D image, before the HUD.
//
// The game renders the finished scene into a full-size render-target texture
// and then copies it to the back buffer with one draw, before drawing the HUD
// hooks_d3d9.cpp spots that copy draw and
// calls Apply() with the texture: SMAA runs its three passes, writes the
// result back into the game's texture, and the game's copy then runs as
// usual, so whatever it does (fades included) is kept and the HUD stays sharp.
// Comic scenes also lay 3D models over the image with later draws; those
// layers get their own pass, with alpha edges (see hooks_d3d9.cpp).
// AntiAliasing = SMAA+FXAA adds an FXAA-style pass after SMAA (our own
// shader, src/shaders/fxaa_d3d9.hlsl).
//
// SMAA: https://github.com/iryoku/smaa (MIT). Shaders are compiled at build
// time (src/shaders/smaa_d3d9.hlsl).
#include "common.hpp"
#include "smaa.hpp"

#include "AreaTex.h"
#include "FxaaAlphaPS.h"
#include "FxaaPS.h"
#include "FxaaVS.h"
#include "SearchTex.h"
#include "smaa_BlendPS.h"
#include "smaa_BlendVS.h"
#include "smaa_EdgeAlphaPS.h"
#include "smaa_EdgePS.h"
#include "smaa_EdgeVS.h"
#include "smaa_WeightPS.h"
#include "smaa_WeightVS.h"

#define LOG_ONCE_INFO(...) do { static bool once_ = false; if (!once_) { once_ = true; spdlog::info(__VA_ARGS__); } } while (0)
#define LOG_ONCE_WARN(...) do { static bool once_ = false; if (!once_) { once_ = true; spdlog::warn(__VA_ARGS__); } } while (0)

namespace {
template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

struct Target {
    IDirect3DTexture9* tex = nullptr;
    IDirect3DSurface9* surf = nullptr;
    bool Create(IDirect3DDevice9* d, UINT w, UINT h) {
        if (FAILED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, nullptr)))
            return false;
        return SUCCEEDED(tex->GetSurfaceLevel(0, &surf));
    }
    void Release() { SafeRelease(surf); SafeRelease(tex); }
};

struct Resources {
    IDirect3DDevice9* dev = nullptr; // not AddRef'd: identity only
    // Survive a device Reset.
    IDirect3DVertexShader9* edgeVS = nullptr; IDirect3DPixelShader9* edgePS = nullptr, *edgeAlphaPS = nullptr;
    IDirect3DVertexShader9* weightVS = nullptr; IDirect3DPixelShader9* weightPS = nullptr;
    IDirect3DVertexShader9* blendVS = nullptr; IDirect3DPixelShader9* blendPS = nullptr;
    IDirect3DVertexShader9* fxaaVS = nullptr; IDirect3DPixelShader9* fxaaPS = nullptr, *fxaaAlphaPS = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DTexture9* area = nullptr;
    IDirect3DTexture9* search = nullptr;
    bool srgb = false;
    // Lost on Reset (default pool / state).
    Target edges, blend, out;
    UINT w = 0, h = 0;
    IDirect3DStateBlock9* state = nullptr;

    void ReleaseDefaultPool() { edges.Release(); blend.Release(); out.Release(); SafeRelease(state); w = h = 0; }
    void ReleaseAll() {
        ReleaseDefaultPool();
        SafeRelease(edgeVS); SafeRelease(edgePS); SafeRelease(edgeAlphaPS);
        SafeRelease(weightVS); SafeRelease(weightPS);
        SafeRelease(blendVS); SafeRelease(blendPS);
        SafeRelease(fxaaVS); SafeRelease(fxaaPS); SafeRelease(fxaaAlphaPS);
        SafeRelease(decl); SafeRelease(area); SafeRelease(search);
        dev = nullptr;
    }
};
Resources g;
bool g_failed = false; // give up after a setup error instead of retrying every frame

bool Fail(const char* what, HRESULT hr) {
    spdlog::error("SMAA: {} failed ({:#x}), anti-aliasing off", what, (unsigned)hr);
    g_failed = true;
    g.ReleaseAll();
    return false;
}

bool UploadLookup(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT fmt, UINT bpp, const unsigned char* src,
                  IDirect3DTexture9** out) {
    HRESULT hr = d->CreateTexture(w, h, 1, 0, fmt, D3DPOOL_MANAGED, out, nullptr);
    if (FAILED(hr)) return Fail("lookup texture", hr);
    D3DLOCKED_RECT lr;
    if (FAILED(hr = (*out)->LockRect(0, &lr, nullptr, 0))) return Fail("lookup texture lock", hr);
    for (UINT y = 0; y < h; ++y)
        memcpy(static_cast<BYTE*>(lr.pBits) + y * lr.Pitch, src + y * w * bpp, w * bpp);
    (*out)->UnlockRect(0);
    return true;
}

bool Setup(IDirect3DDevice9* d) {
    if (g.dev == d && g.edgeVS) return true;
    g.ReleaseAll();
    g.dev = d;
    HRESULT hr;
#define SHADER(kind, var, bytes) \
    if (FAILED(hr = d->Create##kind##Shader(reinterpret_cast<const DWORD*>(bytes), &var))) return Fail(#bytes, hr)
    SHADER(Vertex, g.edgeVS, kSmaaEdgeVS);
    SHADER(Pixel, g.edgePS, kSmaaEdgePS);
    SHADER(Pixel, g.edgeAlphaPS, kSmaaEdgeAlphaPS);
    SHADER(Vertex, g.weightVS, kSmaaWeightVS);
    SHADER(Pixel, g.weightPS, kSmaaWeightPS);
    SHADER(Vertex, g.blendVS, kSmaaBlendVS);
    SHADER(Pixel, g.blendPS, kSmaaBlendPS);
    SHADER(Vertex, g.fxaaVS, kFxaaVS);
    SHADER(Pixel, g.fxaaPS, kFxaaPS);
    SHADER(Pixel, g.fxaaAlphaPS, kFxaaAlphaPS);
#undef SHADER
    const D3DVERTEXELEMENT9 elems[] = {
        { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        { 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
        D3DDECL_END(),
    };
    if (FAILED(hr = d->CreateVertexDeclaration(elems, &g.decl))) return Fail("vertex declaration", hr);
    // Area texture is two-channel (R,G) -> A8L8 (SMAA reads .ra in HLSL 3);
    // search texture is one-channel -> L8.
    if (!UploadLookup(d, AREATEX_WIDTH, AREATEX_HEIGHT, D3DFMT_A8L8, 2, areaTexBytes, &g.area)) return false;
    if (!UploadLookup(d, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, D3DFMT_L8, 1, searchTexBytes, &g.search)) return false;

    // Blend in linear light where the hardware can (as the SMAA demo does).
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    d->GetCreationParameters(&cp);
    if (SUCCEEDED(d->GetDirect3D(&d3d)) && d3d) {
        D3DDISPLAYMODE mode{};
        d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &mode);
        g.srgb = SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format,
                                                  D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_SRGBREAD | D3DUSAGE_QUERY_SRGBWRITE,
                                                  D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8));
        d3d->Release();
    }
    spdlog::info("SMAA: ready (preset High, {} blending)", g.srgb ? "linear" : "gamma");
    return true;
}

bool EnsureTargets(IDirect3DDevice9* d, UINT w, UINT h) {
    if (g.w == w && g.h == h && g.state) return true;
    g.ReleaseDefaultPool();
    HRESULT hr;
    if (!g.edges.Create(d, w, h) || !g.blend.Create(d, w, h) || !g.out.Create(d, w, h)) return Fail("render targets", E_OUTOFMEMORY);
    if (FAILED(hr = d->CreateStateBlock(D3DSBT_ALL, &g.state))) return Fail("state block", hr);
    g.w = w; g.h = h;
    spdlog::info("SMAA: {}x{} buffers created", w, h);
    return true;
}

struct Vertex { float x, y, z, w, u, v; };

void Sampler(IDirect3DDevice9* d, DWORD s, IDirect3DBaseTexture9* t, D3DTEXTUREFILTERTYPE filter, bool srgb) {
    d->SetTexture(s, t);
    d->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetSamplerState(s, D3DSAMP_MINFILTER, filter);
    d->SetSamplerState(s, D3DSAMP_MAGFILTER, filter);
    d->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, srgb);
}

void Pass(IDirect3DDevice9* d, IDirect3DSurface9* rt, IDirect3DVertexShader9* vs, IDirect3DPixelShader9* ps,
          bool srgbWrite, const Vertex* quad, const float* metrics) {
    d->SetRenderTarget(0, rt);
    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 0.0f, 0);
    d->SetVertexShader(vs);
    d->SetPixelShader(ps);
    d->SetVertexShaderConstantF(0, metrics, 1);
    d->SetPixelShaderConstantF(0, metrics, 1);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, srgbWrite);
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
}
} // namespace

namespace smaa {
void Apply(IDirect3DDevice9* d, IDirect3DTexture9* scene, bool alphaEdges, bool fxaa) {
    if (g_failed || !Setup(d)) return;
    D3DSURFACE_DESC desc{};
    if (FAILED(scene->GetLevelDesc(0, &desc)) ||
        (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8)) {
        LOG_ONCE_WARN("SMAA: scene texture format {} not supported, skipped", (int)desc.Format);
        return;
    }
    if (!EnsureTargets(d, desc.Width, desc.Height)) return;
    IDirect3DSurface9* sceneSurf = nullptr;
    if (FAILED(scene->GetSurfaceLevel(0, &sceneSurf))) return;

    g_ownDraw = true;
    IDirect3DSurface9* oldRT = nullptr;
    IDirect3DSurface9* oldDS = nullptr;
    d->GetRenderTarget(0, &oldRT);
    d->GetDepthStencilSurface(&oldDS);
    g.state->Capture();

    const float w = static_cast<float>(desc.Width), h = static_cast<float>(desc.Height);
    const float metrics[4] = { 1.0f / w, 1.0f / h, w, h };
    // Full-screen quad, shifted half a pixel (D3D9 pixel centres).
    const float ox = -1.0f / w, oy = 1.0f / h;
    const Vertex quad[4] = {
        { -1 + ox,  1 + oy, 0.5f, 1, 0, 0 }, { 1 + ox,  1 + oy, 0.5f, 1, 1, 0 },
        { -1 + ox, -1 + oy, 0.5f, 1, 0, 1 }, { 1 + ox, -1 + oy, 0.5f, 1, 1, 1 },
    };

    d->SetDepthStencilSurface(nullptr);
    d->SetVertexDeclaration(g.decl);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    for (DWORD s = 3; s < 8; ++s) d->SetTexture(s, nullptr);

    // 1. Edges (luma, gamma space; plus alpha for layers).
    Sampler(d, 0, scene, D3DTEXF_LINEAR, false);
    d->SetTexture(1, nullptr); d->SetTexture(2, nullptr);
    Pass(d, g.edges.surf, g.edgeVS, alphaEdges ? g.edgeAlphaPS : g.edgePS, false, quad, metrics);
    // 2. Blending weights.
    Sampler(d, 0, g.edges.tex, D3DTEXF_LINEAR, false);
    Sampler(d, 1, g.area, D3DTEXF_LINEAR, false);
    Sampler(d, 2, g.search, D3DTEXF_POINT, false);
    Pass(d, g.blend.surf, g.weightVS, g.weightPS, false, quad, metrics);
    // 3. Neighbourhood blending into our output, then back into the game's texture.
    Sampler(d, 0, scene, D3DTEXF_LINEAR, g.srgb);
    Sampler(d, 1, g.blend.tex, D3DTEXF_LINEAR, false);
    d->SetTexture(2, nullptr);
    Pass(d, g.out.surf, g.blendVS, g.blendPS, g.srgb, quad, metrics);
    if (fxaa) {
        // 4. FXAA-style pass on SMAA's result (gamma space; alpha edges
        // too for layers), into the edges target, free again after step 2.
        Sampler(d, 0, g.out.tex, D3DTEXF_LINEAR, false);
        d->SetTexture(1, nullptr);
        Pass(d, g.edges.surf, g.fxaaVS, alphaEdges ? g.fxaaAlphaPS : g.fxaaPS, false, quad, metrics);
        d->StretchRect(g.edges.surf, nullptr, sceneSurf, nullptr, D3DTEXF_POINT);
    } else {
        d->StretchRect(g.out.surf, nullptr, sceneSurf, nullptr, D3DTEXF_POINT);
    }

    g.state->Apply();
    d->SetRenderTarget(0, oldRT);
    d->SetDepthStencilSurface(oldDS);
    if (oldRT) oldRT->Release();
    if (oldDS) oldDS->Release();
    sceneSurf->Release();
    g_ownDraw = false;
    LOG_ONCE_INFO("SMAA: first frame done ({}x{})", desc.Width, desc.Height);
    if (fxaa) LOG_ONCE_INFO("SMAA: first frame with FXAA done");
    if (alphaEdges) LOG_ONCE_INFO("SMAA: first layer done (3D drawn over the image, e.g. comic scenes)");
}

void OnLostDevice() { g.ReleaseDefaultPool(); }
} // namespace smaa
