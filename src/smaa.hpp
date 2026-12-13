#pragma once
#include <d3d9.h>

namespace smaa {
// Anti-alias the game's final scene texture in place. alphaEdges: also find
// edges in the alpha channel (a layer drawn over a transparent background).
// fxaa: follow with the FXAA-style pass (AntiAliasing = SMAA+FXAA).
void Apply(IDirect3DDevice9* dev, IDirect3DTexture9* scene, bool alphaEdges = false, bool fxaa = false);
void OnLostDevice(); // before IDirect3DDevice9::Reset
} // namespace smaa
