# Changelog

The version lives in one place: `project(OPPW3Fix VERSION ...)` in
`CMakeLists.txt`. The mod logs it at startup (`OPPW3Fix v1.0.0 loaded`)
and CI names the release package after it. Versions follow
[Semantic Versioning](https://semver.org/).

## 1.0.0 (unreleased)

First release.

- Native internal resolution: the game renders at the output resolution
  instead of 1280x720 stretched, including above 1080p.
- Borderless fullscreen at the desktop resolution (16:9).
- High frame rates: the monitor's refresh rate by default, at normal game
  speed, with exact frame pacing; or a true 60 fps, the game's own 30 fps
  mode, or a fixed rate from 60 to 1000. Menus, popups, loading screens,
  the Crew gallery and the Story episode wheel run at the right speed.
- SMAA on the 3D image (the HUD stays sharp).
- Anisotropic filtering up to 16x.
- Sharper shadows: shadow map up to 8192 (default 4096; game: 1024).
- Intro skip (startup logos and intro movie) and automatic save loading.
- The 37 empty placeholder movies are skipped cleanly.
- Alt+F4 and the Windows key work (each can be turned off).
- In-game settings menu (F8): mouse, keyboard or controller; every setting
  applies live and is saved to `OPPW3Fix.ini`. A one-time welcome notice
  names the menu key.
