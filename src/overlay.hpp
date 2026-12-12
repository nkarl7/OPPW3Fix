#pragma once
#include <d3d9.h>

// In-game settings menu (Dear ImGui). Nothing is created or shown until the
// menu key is first pressed.
namespace overlay {
void OnPresent(IDirect3DDevice9* dev); // hotkey, ini reload, drawing
void OnLostDevice();                    // before IDirect3DDevice9::Reset
void OnResetDone();                     // after a successful Reset
bool IsOpen();                          // the game gets no input while open
} // namespace overlay
