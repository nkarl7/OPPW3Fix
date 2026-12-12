// Shadow-map resolution.
//
// The game creates its shadow map (an A8R8G8B8 render target plus a D24S8
// depth texture) at a fixed 1024x1024, with the size as immediates in the
// code at 0x5F8D00. We rewrite those four
// immediates. The code is in .text, so this runs after the device exists
// and before the shadow map is created (about 1.5 s later).
#include "common.hpp"
#include <cstring>
#include <d3d9.h>

namespace {
// mov [esp+5C], 400h / mov [esp+60], 400h / mov [esp+64], 1: render-target descriptor
constexpr uint8_t kDesc[] = { 0xC7, 0x44, 0x24, 0x5C, 0x00, 0x04, 0x00, 0x00,
                              0xC7, 0x44, 0x24, 0x60, 0x00, 0x04, 0x00, 0x00,
                              0xC7, 0x44, 0x24, 0x64, 0x01, 0x00, 0x00, 0x00 };
// push 400h / push 400h / mov ecx, edi / call: depth texture
constexpr uint8_t kDepth[] = { 0x68, 0x00, 0x04, 0x00, 0x00, 0x68, 0x00, 0x04, 0x00, 0x00, 0x8B, 0xCF, 0xE8 };
} // namespace

namespace {
uint8_t* g_desc = nullptr;
uint8_t* g_depth = nullptr;
DWORD g_maxTexture = 0;
uint32_t g_current = 1024; // what the code holds now

// ---- resizing the shadow map that already exists ----
// The code above only runs once. When the device is reset (a display
// rebuild), the engine recreates every video-memory resource from records it
// keeps in two linked lists on its device object, at the size it stored then
// To change the size live, those two records
// are rewritten before the rebuild.
uint8_t** g_engineDevice = nullptr; // address of the engine device pointer
bool g_listsChecked = false;

bool FindEngineLists() {
    if (g_listsChecked) return g_engineDevice != nullptr;
    g_listsChecked = true;
    // 0x6FD42E: mov ecx, [settings DispUnit] / mov edi, [engine device] / cmp ecx, 3
    uint8_t* dev = FindUnique(".text", "8B 0D ?? ?? ?? ?? 8B 3D ?? ?? ?? ?? 83 F9 03 73 ?? 85 C9");
    // In the reset (0x70DFC0): surfaces at [dev+38h] (next +0Ch, D3D object +8),
    // textures at [dev+30h] (next +2Ch, D3D object +8, size words +20h/+22h).
    bool layout = FindUnique(".text", "8B 73 38 85 F6 74 ?? 8B 4E 08 85 C9 74 ?? 8B 01 51 FF 50 08 C7 46 08 00 00 00 00 8B 76 0C 85 F6 75 ?? 8B 73 30") &&
                  FindUnique(".text", "C7 46 08 00 00 00 00 8B 76 2C 89 75 C0 85 F6 75 ?? 8B 43 44") &&
                  FindUnique(".text", "8B 45 C0 0F B7 7E 22 0F B7 76 20");
    if (!dev || !layout || !InExe(*reinterpret_cast<void**>(dev + 8))) {
        spdlog::warn("Shadow resolution: engine resource lists not found; a new size applies after a restart");
        return false;
    }
    g_engineDevice = *reinterpret_cast<uint8_t***>(dev + 8);
    return true;
}

template <class T> T Field(uint8_t* rec, int off) { return *reinterpret_cast<T*>(rec + off); }

// Rewrite the stored size of the shadow map's surface and depth texture.
bool ResizeExisting(uint32_t from, uint32_t to) {
    if (!FindEngineLists() || !*g_engineDevice) return false;
    uint8_t* engine = *g_engineDevice;
    uint8_t* surfRec = nullptr;
    uint8_t* texRec = nullptr;
    int guard = 0;
    for (uint8_t* r = Field<uint8_t*>(engine, 0x38); r && ++guard < 10000; r = Field<uint8_t*>(r, 0x0C)) {
        auto* s = Field<IDirect3DSurface9*>(r, 0x08);
        D3DSURFACE_DESC d{};
        if (s && SUCCEEDED(s->GetDesc(&d)) && d.Usage == D3DUSAGE_RENDERTARGET && d.Format == D3DFMT_A8R8G8B8 &&
            d.Width == from && d.Height == from) {
            if (surfRec) { spdlog::warn("Shadow resolution: several {0}x{0} surfaces, not resized live", from); return false; }
            surfRec = r;
        }
    }
    guard = 0;
    for (uint8_t* r = Field<uint8_t*>(engine, 0x30); r && ++guard < 100000; r = Field<uint8_t*>(r, 0x2C)) {
        auto* t = Field<IDirect3DTexture9*>(r, 0x08);
        D3DSURFACE_DESC d{};
        if (t && t->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(t->GetLevelDesc(0, &d)) && (d.Usage & D3DUSAGE_DEPTHSTENCIL) &&
            d.Width == from && d.Height == from && Field<uint16_t>(r, 0x20) == from && Field<uint16_t>(r, 0x22) == from) {
            if (texRec) { spdlog::warn("Shadow resolution: several {0}x{0} depth textures, not resized live", from); return false; }
            texRec = r;
        }
    }
    if (!surfRec || !texRec) {
        spdlog::warn("Shadow resolution: shadow map {}x{} not found ({}{}), new size applies after a restart",
                     from, from, surfRec ? "" : "surface ", texRec ? "" : "depth");
        return false;
    }
    // Surface: its descriptor holds width and height as two of the dwords
    // at +10h..+1Ch (copied out for the re-create at 0x70E8DB).
    int hits = 0;
    for (int off = 0x10; off <= 0x1C; off += 4) hits += Field<uint32_t>(surfRec, off) == from;
    if (hits != 2) {
        spdlog::warn("Shadow resolution: surface record layout unexpected ({} size fields), not resized live", hits);
        return false;
    }
    for (int off = 0x10; off <= 0x1C; off += 4)
        if (Field<uint32_t>(surfRec, off) == from) *reinterpret_cast<uint32_t*>(surfRec + off) = to;
    *reinterpret_cast<uint16_t*>(texRec + 0x20) = static_cast<uint16_t>(to);
    *reinterpret_cast<uint16_t*>(texRec + 0x22) = static_cast<uint16_t>(to);
    spdlog::info("Shadow resolution: existing shadow map {}x{} -> {}x{} (applied at the display rebuild)", from, from, to, to);
    return true;
}
} // namespace

namespace hooks {
// Write g_cfg.shadowResolution into the code. Takes effect the next time the
// game creates its shadow map. Safe to call again (the settings menu does).
bool SetShadowResolution() {
    if (!g_desc || !g_depth) return false;
    uint32_t v = static_cast<uint32_t>(g_cfg.shadowResolution);
    if (g_maxTexture && v > g_maxTexture) {
        spdlog::warn("Shadow resolution {} is above the GPU limit, using {}", v, g_maxTexture);
        v = g_maxTexture;
    }
    if (v == g_current) return true;
    bool ok = WriteBytes(g_desc + 4, &v, 4) && WriteBytes(g_desc + 12, &v, 4) &&
              WriteBytes(g_depth + 1, &v, 4) && WriteBytes(g_depth + 6, &v, 4);
    if (!ok) { spdlog::error("Shadow resolution: patch failed ({})", GetLastError()); return false; }
    const uint32_t old = g_current;
    g_current = v;
    spdlog::info("Shadow resolution: {}x{} (code at {:#x}, {:#x})", v, v, ExeVA(g_desc), ExeVA(g_depth));
    // Already created (in game): also resize it. Returns whether a display
    // rebuild will show the change.
    return ResizeExisting(old, v);
}

void PatchShadowResolution(DWORD maxTextureSize) {
    static bool done = false;
    if (done) return;
    done = true;
    g_maxTexture = maxTextureSize;
    // Found while the code still holds 1024, so later changes can be made live.
    g_desc = FindUnique(".text", kDesc, sizeof(kDesc));
    g_depth = FindUnique(".text", kDepth, sizeof(kDepth));
    if (!g_desc || !g_depth) {
        spdlog::error("Shadow resolution: code not found ({}{}), skipped", g_desc ? "" : "descriptor ", g_depth ? "" : "depth");
        g_desc = g_depth = nullptr;
        return;
    }
    SetShadowResolution();
}
} // namespace hooks
