#pragma once
#include <d3d9.h>

namespace smaa {
// Anti-alias the game's final scene texture in place.
void Apply(IDirect3DDevice9* dev, IDirect3DTexture9* scene);
void OnLostDevice(); // before IDirect3DDevice9::Reset
} // namespace smaa
