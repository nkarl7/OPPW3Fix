# OPPW3Fix

An all-in-one fix for **ONE PIECE PIRATE WARRIORS 3** (Steam, DX9).
Extract it into the game folder and play: every setting has a sensible
default, and an in-game menu changes them live.

## Features

**Graphics**
- Native internal resolution: the game renders at your output resolution
  instead of 1280x720 stretched, including above 1080p. The UI scales with it.
- Borderless fullscreen at your desktop resolution (16:9), or a custom
  output resolution.
- SMAA anti-aliasing on the 3D image, optionally with an extra FXAA-style
  pass (SMAA + FXAA); the HUD stays sharp.
- Anisotropic filtering up to 16x.
- Sharper shadows: shadow map up to 8192 (default 4096; the game uses 1024).

**Frame rate**
- Runs at your monitor's refresh rate by default, at normal game speed.
  Menus, popups, loading screens, the Crew gallery and the Story episode
  wheel are fixed to run at the right speed above 60.
- Exact frame pacing: the game's own clock drifts and runs at about 59 fps.
- Or: a true 60 fps, the game's own 30 fps mode, or a fixed rate from 60 to
  1000. The game's own frame rate option follows this setting.

**Quality of life**
- Intro skip: no startup logos or intro movies; the game's short DLC check
  at startup stays.
- Automatic save loading: no save prompts at startup.
- The 37 empty placeholder movies are skipped cleanly instead of showing a
  black screen.
- Alt+F4 and the Windows key work (each can be turned off).

**Settings menu**
- Press **F8** in game (the key can be changed). Mouse, keyboard or
  controller.
- Every setting applies at once, display settings included (the screen goes
  black for a moment), and is saved to `OPPW3Fix.ini`. Hand edits to the ini
  are picked up while the game runs.
- A one-time welcome notice at first start names the menu key.

## Install

1. Extract the zip into the game folder, next to `oppw3.exe` (usually
   `Steam\steamapps\common\OPPW3`).
2. Start the game from Steam. Press **F8** for the settings menu.

The zip contains:

- `winmm.dll`: [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)
  (32-bit), which loads the fix
- `OPPW3Fix.asi`: the fix
- `OPPW3Fix.ini`: the settings, with a comment for each one (recreated with
  the defaults if deleted)
- `OPPW3Fix-LICENSE.txt` and `THIRD_PARTY_LICENSES.txt`

No Visual C++ redistributable is needed.

**Controllers:** the loader goes in as `winmm.dll`, which leaves
`dinput8.dll` free for controller wrappers such as
[Xidi](https://github.com/samuelgr/Xidi) (tested with Xidi 5). Don't install
anything else as `winmm.dll`: use Xidi's `dinput8.dll`, not its `winmm.dll`.

### Mod not loading?

If F8 does nothing and there is no `OPPW3Fix.log` in the game folder, the
game isn't picking up `winmm.dll`. Rename it to one of these (rename it,
don't keep two copies):

1. `dinput8.dll`: a user confirmed that this works. If you use Xidi, replace
   its `dinput8.dll` with the renamed file and keep `Xidi.32.dll` in the
   folder: the loader picks it up by itself.
2. `d3d9.dll`: should work too, but is not tested. Not possible together with
   anything else that uses that name, such as DXVK or ReShade.

Other names won't work: the game doesn't load them itself.

### Steam Deck / Linux

Proton uses its own `winmm.dll` by default, so the fix may not load at all.
To make it use the one from the zip:

1. In Steam, right-click the game > **Properties** > **General**.
2. Paste this into **Launch Options**:

   ```
   WINEDLLOVERRIDES="winmm=n,b" %command%
   ```

If you use other mods that come as a DLL in the game folder, add their names
(without `.dll`) before the `=`, separated by commas. For example, for a mod
that uses `dinput8.dll`:

```
WINEDLLOVERRIDES="winmm,dinput8=n,b" %command%
```

If you renamed `winmm.dll`, use the new name here instead of `winmm`.

The fix has not been tested on Steam Deck or Linux yet: reports are welcome.

## Known limitations

- 16:9 only for now; ultrawide is planned.
- In the 30 fps mode a few fades (e.g. the Skip scene fade) run at half
  speed.

## Uninstall

Delete `winmm.dll` (or the name you gave it), `OPPW3Fix.asi`, `OPPW3Fix.ini` and `OPPW3Fix.log` from
the game folder.

## Reporting problems

Set `Verbose = true` in `OPPW3Fix.ini`, reproduce the problem, and attach
`OPPW3Fix.log` from the game folder.

## Building

You need Visual Studio 2022 (C++ workload, with the Windows SDK: its
`fxc.exe` compiles the SMAA shaders) and CMake 3.24 or later. The game is
32-bit:

```
cmake -B build -A Win32
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The output is `build/Release/OPPW3Fix.asi`. Dependencies (spdlog,
safetyhook with Zydis, SMAA, Dear ImGui) are downloaded by CMake, and the
C++ runtime is linked statically.

Tests: `unit_tests` (settings and pattern scanning, also run in CI) and an
in-game smoke test (`tests/smoke_test.ps1`).

The GitHub Actions workflow builds, tests and packages the release zip
(`OPPW3Fix-v<version>`) on every push. The version comes from
`project(OPPW3Fix VERSION ...)` in `CMakeLists.txt`.

## How it works

The game's own code is only ready to be patched once the game is running,
so the fix starts by redirecting the game's calls into Windows and Direct3D
through its import table:

- `CreateWindowExA`, `SetWindowLongA`, `SetWindowPos`: borderless window
- `Direct3DCreate9`: the device, render targets, anisotropic filtering, SMAA
  and the settings menu
- `CoCreateInstance`: the DirectShow movie player (placeholder skip)
- `DirectInput8Create`: keeps input from the game while the menu is open
- `SetWaitableTimer`: the game's frame clock (frame rate and pacing)
- `RegQueryValueExA`: the game's own frame rate option, which follows
  `FrameRate`

Only the game's own calls are affected; DXVK, ReShade and the Steam overlay
are left alone. Patches to the game's own code are applied after it has
created its D3D9 device, when that code is guaranteed to be ready. They
are found by pattern scans at runtime; if a pattern is missing, only that
feature is turned off. The exe on disk is never modified, and the mod never
goes online.

## License

MIT, see [LICENSE](LICENSE). Third-party software and its licences:
[THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
