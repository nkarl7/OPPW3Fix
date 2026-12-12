#pragma once
#include <windows.h>

// Replace an entry in oppw3.exe's import table. Only calls made by the game's
// own code are redirected, so DXVK, ReShade and the Steam overlay are untouched.
// Returns the original function, or nullptr if the import was not found.
void* HookImport(const char* dll, const char* func, void* replacement);
