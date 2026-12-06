# Asphalt 5 — Native Windows x86-64 Port (Multi-Edition)

Static ARMv7 / Ghidra P-code -> C11 -> MinGW-w64 x86-64 recompilation of **Asphalt 5** for Windows, supporting three Android editions out of a single installer and codebase:

- **Asphalt 5 HD 3.3.7** (`1024x600` design UI, Samsung Galaxy Tab) — native in-game OpenGL Gameloft CDN downloader or local `gamedata/`
- **Asphalt 5 3.4.1** (`854x480` WVGA design UI) — native in-game OpenGL Gameloft CDN downloader or local `gamedata_341/`
- **Asphalt 5 3.2.4 Sony Ericsson** (`854x480` WVGA design UI) — offline local `GloftA5HD` / `gamedata_324/` data pack with APK + Vorbis audio support

> **No copyrighted game files are included.** You must supply your own legally owned APK (and `GloftA5HD` data folder for 3.2.4 SE). There is no ARM interpreter, emulator, or Android runtime in the shipped binaries. See [NOTICE.md](NOTICE.md).

## Features

- **Native Graphics (Win32 + ANGLE EGL / GLES 1.1)**: Borderless fullscreen at desktop resolution (and windowed mode toggle via `Alt+Enter` / `F11`), `Per-Monitor V2` DPI awareness, `16:9` / multi-aspect viewport scaling, MSAA & Anisotropic Filtering, Ultra LOD & Draw Distance hooks, and software PVRTC / compressed texture support.
- **Native PC Audio (`audio_win32.c` + `stb_vorbis.c`)**: WASAPI event-driven float32 audio engine (`48 kHz`) mixing `vox::DriverAndroid` `AudioTrack` PCM streams and decoded `.ogg` / `.mp3` soundtrack & SFX without crackling or buffer starvation.
- **Native PC Menus (Controls & Video)**: Custom PC `Controls` and `Video` screens integrated into the native Gameloft menu shell (`Options -> Controls / Video`), supporting keyboard rebinding, Xbox XInput / WinMM controllers, deadzone, sensitivity, auto-acceleration, resolution, FPS limit, draw distance, fog, anisotropy, MSAA, and MPH/KMH units.
- **Built-in Gameloft CDN Installer (`3.3.7` & `3.4.1`)**: When game data is absent, launching `3.3.7` or `3.4.1` renders the native OpenGL Gameloft Game Installer screen (`interface_menu_01.png`) and downloads/verifies the official data pack via WinHTTP Range requests.

## Quick Start (Standalone Multi-Edition Installer)

Download **`Asphalt5_Installer.exe`** from the GitHub Releases page — no compiler, Python, or external dependencies required:

1. Run `Asphalt5_Installer.exe`.
2. Select your **Edition** (`3.3.7 HD`, `3.4.1`, or `3.2.4 SE`), or browse directly for your `.apk` and the installer will auto-detect the matching edition.
3. For **`3.2.4 SE`**, select your `GloftA5HD` (or `gamedata_324`) data folder. For **`3.3.7`** and **`3.4.1`**, you can select an existing `gamedata` folder or leave it blank to download data automatically in-game on first launch.
4. Pick a target install folder (default `C:\Games\Asphalt5`; all three editions can coexist side-by-side in the same folder) and click **Install**.
5. Launch **`Asphalt5_337.exe`**, **`Asphalt5_341.exe`**, or **`Asphalt5_324.exe`** (or the `Debug Logs` shortcut to save `asphalt5_<edition>_debug.log`).

## Source Build & Installer Packaging

Requires Windows x64, Python 3.10+, MinGW-w64 (`gcc` / `windres`), Ghidra (for P-code export), ANGLE DLLs (`libEGL.dll`, `libGLESv2.dll`, `d3dcompiler_47.dll`), and `.NET Framework 4` `csc.exe` (for the installer).

```powershell
# Verify & build 3.3.7 (default), 3.4.1, or 3.2.4
python tools/build_win.py --edition 3.3.7 --jobs 8
python tools/build_win.py --edition 3.4.1 --jobs 8
python tools/build_win.py --edition 3.2.4 --jobs 8

# Build standalone multi-edition installer (build/installer/Asphalt5_Installer.exe)
python tools/build_installer.py --rebuild-game
```

## Runtime Environment Variables

- `ASPHALT5_WINDOWED=1`: Start in windowed mode
- `ASPHALT5_NO_AUDIO=1`: Disable audio output
- `ASPHALT5_NO_INSTALLER=1`: Skip startup game-data verification
- `ASPHALT5_MAX_FRAMES=N`: Exit cleanly after `N` rendered frames
- `ASPHALT5_DUMP_FRAME=1`: Save milestone frames to `build/frame_XXXX.ppm`
- `--debug-log` (CLI flag) or `ASPHALT5_DEBUG_LOG=1`: Write runtime diagnostic log to `asphalt5_<edition>_debug.log`

## Support

If this project helped preserve a piece of mobile racing history, you can support development on Ko-fi:

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/mrbaazzman)

## License & Legal

The host runtime, recompilation toolchain, installer, and documentation are licensed under the **MIT License** ([LICENSE](LICENSE)). All game trademarks and original assets remain the property of **Gameloft SE** ([NOTICE.md](NOTICE.md)).
