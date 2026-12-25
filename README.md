# Mewgenics – Android port

An unofficial Android (arm64) port of the PC version of **Mewgenics**, running on its own small Win64 runtime with SDL3 and
OpenGL ES — no emulator, no Wine, no Box64. **Bring your own copy of the game.**

This continues the original port by **zwaetschge** (0.3.7), whose repository is gone. It keeps the original look and adds
fixes and speed.

**Download:** the APK is in [Releases](../../releases/latest). For updates, add `https://github.com/ysosrsss/mewgenics-android` to
[Obtainium](https://github.com/ImranR98/Obtainium). Then see [Install and play](#install-and-play).

**What is better than in 0.3.7** (measured on a OnePlus 12, warm phone, house with 8 cats and rain):

| | 0.3.7 | this version |
|---|---|---|
| Frames per second in the house | 11–12 | about 60 |
| Stutter of ~40 ms every few seconds | yes | gone |
| Picture frozen after coming back from another app | up to 0.4 × the time away | gone |
| Mods (add, switch on and off in the start menu), logs of the last five starts | no | yes |

Since 0.4.2 the game also starts faster: 6 to 7 s until the first picture on the same phone, about 14 s in 0.4.1. Frames per
second are the same as in 0.4.1.

Details: [CHANGELOG.md](CHANGELOG.md). The changes were made with the help of AI (Claude Code) and tested on one
phone, a OnePlus 12: the house, the end of the day, saves, the first fights in The Alley, switching to other apps, and a small
mod. The game also played 235 random fights by itself in one night (5.6 hours), all of them at 60 FPS. Not tested by hand yet: saving
and loading on a phone with 0.4.2 (it was tested with 0.4.0), big fights, the Caves, mods made by others, and other devices. If something goes wrong, please open an
issue with the log (**More**, then **Export log** in the start menu).

Two modes are supported:
- **Clean-Room Lazy JIT (`--lazy`, default / recommended):** An on-device Rust + `iced-x86` +
  **Cranelift ARM64** JIT compiles functions directly from **your own** Steam `Mewgenics.exe` on
  first run and caches native ARM64 code on-device (`user/jit_cache/`). The APK contains **zero
  copyrighted game code and zero game assets** (~12 MB `libmain.so`), works across Steam updates of
  `Mewgenics.exe`.
- **Expert AOT Static Recompilation:** Translates `Mewgenics.exe` to C ahead of time with `pcrecomp`
  and compiles natively with the Android NDK on your own machine (for `1.1.21239`).

**Nothing from the game is distributed here.** You supply `Mewgenics.exe` and `resources.gpak` from
**your own** Steam copy on the device. Mewgenics is © Glaiel Games / Edmund McMillen and Tyler
Glaiel; this project is not affiliated with or endorsed by them.

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/images/battle-fold8.jpg" alt="Battle with move preview on a Galaxy Z Fold8, 120 fps"><br><sub>Battle with move preview on a Galaxy Z Fold8 (German UI), 120 fps</sub></td>
    <td width="50%"><img src="docs/images/battle-alley.jpg" alt="Battle in The Alley"><br><sub>Battle in The Alley (Galaxy Tab S8 Ultra)</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/house.jpg" alt="The house: breeding, End Day, adventure box"><br><sub>The house: breeding, End Day, the adventure box</sub></td>
    <td width="50%"><img src="docs/images/map-alley.jpg" alt="Adventure map"><br><sub>Adventure map</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/collars.jpg" alt="Equipping class collars by dragging"><br><sub>Class collars, equipped by dragging with a finger</sub></td>
    <td width="50%"><img src="docs/images/main-menu.jpg" alt="Main menu"><br><sub>Main menu</sub></td>
  </tr>
</table>

## Status

Playable. Verified on device (original port): boot, menus, saves, the tutorial battle, map events, inventory,
boss fight, the house (breeding, End Day / night / next day, kittens), adventures with class
collars and equipment, suspend/resume, "Save and Quit". Details and evidence: [`port/RECOMP_STATUS.md`](port/RECOMP_STATUS.md).

| Device | GPU | Result |
|---|---|---|
| OnePlus 12 (Android 16) | Adreno 750 | 60 fps, tested with this version |
| Galaxy Tab S8 Ultra (Android 16) | Adreno 730 | 60–120 fps, reported by the original port |
| Galaxy Z Fold8 (Android 17) | Adreno 840 | 120 fps, reported by the original port |

Requirements: arm64 Android 10+, OpenGL ES 3.1, ~8 GB RAM or more (the game uses ~3.5 GB with the
built-in low-memory profile), ~6 GB free storage for the game data.

## Build

### Option A: Clean-Room Lazy JIT APK (recommended, ~3 minutes, no EXE needed at build time)

```sh
git clone <this repository> mewgenics-android && cd mewgenics-android
docker build -t mewgenics-build docker/                     # Rust + NDK + Android SDK
docker run --rm -v "$PWD":/w mewgenics-build tools/build.sh --lazy
```

This compiles `jit/` (`libmewjit.a`), links `libmain.so` (~12 MB, zero lifted code), and writes
`out/Mewgenics-Android-Lazy-<version>.apk`.

### Option B: Expert AOT Static Recompilation (requires Steam build `1.1.21239`)

Not tested since 0.3.7. An APK built this way contains code made from the game: keep it to yourself.

You need the Steam build the AOT lift settings target: `Mewgenics.exe` **1.1.21239**, SHA-256
`4127cd6a792ae528bca6f65a8873dd61789591937d87656c2b586a5e30eb77ea`, Docker, and ~20 GB of disk.

```sh
docker run --rm -v "$PWD":/w -v "/path/to/steamapps/common/Mewgenics":/game:ro \
  mewgenics-build tools/build.sh /game/Mewgenics.exe
```

`tools/build.sh` fetches the pinned third-party sources (`tools/fetch_deps.sh`), catalogues and lifts
the executable to C (`gen/`, ~56,000 functions), compiles everything for arm64 (30–60 minutes the
first time) and writes `out/Mewgenics-Android-<version>.apk`. To sign with your own key set
`MEW_KEYSTORE`, `MEW_KEYSTORE_PASSWORD`, `MEW_KEY_ALIAS`, `MEW_KEY_PASSWORD` (pass them with `-e`).

## Install and play

1. Install the APK from [Releases](../../releases/latest), or your own: `adb install -r out/Mewgenics-Android-Lazy-<version>.apk`.
2. Put `Mewgenics.exe` and `resources.gpak` (5.1 GB) from your Steam folder on the device — either
   in the launcher with "Import game data" (pick the Mewgenics folder), or copy both files to
   `Android/data/io.github.ysosrsss.mewgenics/files/game/` or `Android/obb/io.github.ysosrsss.mewgenics/`.
3. Start "Mewgenics" and tap "Play". The first start translates the game (11 s on a OnePlus 12) and builds the texture
   atlases (~30 s).

**Coming from the original port or MewDroid Duo?** This app has its own id and installs next to them. Export your save there
("Export save") and import it here ("Import PC save"). The game files have to be copied again.

**Game updates:** when Steam updates Mewgenics, import `Mewgenics.exe` and `resources.gpak` again, always both from the same
version; the game is then translated once more. Tested with 1.1.21239. The beta 1.2.21765 is known to the app, but was only
tested in MewDroid Duo. In any other version the app looks for the game's hottest functions by their code; where it does not
find one, that part only runs slower.

**Mods:** **Add mod** on the start screen takes a ZIP file or a folder. Tick a mod to switch it on; it works from the next
start of the game. Mods that change game files (folders like `data`, `swfs`, `textures`, `audio`, `levels`) can work. Mods with a
DLL, and mod loaders like Mewjector, cannot: a DLL is a Windows program. Unpack 7z and RAR archives first. The mods are in
`Android/data/io.github.ysosrsss.mewgenics/files/game/mods/`, loaded in the order of their folder names.

Touch controls: tap = click (on a battle tile the first tap previews the move, the second confirms —
the game's own hover-then-click), drag with one finger = drag (cats into the house, items),
two-finger tap = right click, three-finger tap = middle click (tactical view), Android back = Escape
(pause menu). A compact draggable/collapsible floating **R / M** helper pill (enabled by default in
the launcher) makes right-click (tap `R` for one-shot right click, long-press `R` to lock) and
middle-click / tactical view (tap `M` to toggle) effortless with one thumb.

The launcher offers three render resolution presets: **Performance (1280 px)** for smooth rain and
heavy battles on mid-range/Mali GPUs, **Standard (1920 px)**, and **Full display resolution**
(sharper, slower). It also has a **frame rate limit** (30 for slower phones, 60, or none) and the **language of the game**; both
are the game's own settings. On Android a low-memory profile is forced in `settings.txt`
(`texture_scale_big 0.5`, `curve_resolution 2.5`, smaller sound cache, no MSAA), because some vendors
kill foreground apps above ~4 GB of anonymous memory. Saves live in
`Android/data/io.github.ysosrsss.mewgenics/files/user/` and can be imported from PC (`steamcampaign01..03.sav`)
or exported right from the launcher.

## How it works

- **Execution (Lazy JIT or AOT):**
  - *Lazy JIT (`jit/`, `runtime/src/w64_jit.c`):* Clean-room Rust crate using `iced-x86` and
    `cranelift-codegen` compiles x86-64 functions directly from the mapped PE image to native ARM64
    machine code on demand (with 1,024-instruction chunking for huge functions, Win64 `.pdata` C++
    EH support, and an ASLR-safe persistent disk cache in `user/jit_cache/`).
  - *Expert AOT Lift:* [pcrecomp](https://github.com/sp00nznet/pcrecomp)'s `generate64` (pinned,
    plus [`tools/patches/pcrecomp-mewgenics.patch`](tools/patches/pcrecomp-mewgenics.patch)) turns
    every function into C; `tools/directcalls.py` and `tools/shadowcpu.py` make direct calls and
    keep the register file in locals for speed.
- **Runtime** (`runtime/src`): PE loader at the preferred base, TEB/PEB/TLS, the kernel32 surface
  the CRT and game use, Win32 GUI stubs, Steam API stubs (there is no Steam on Android),
  Win64-varargs printf, host replacements for the hottest library code (miniz, stb_dxt).
- **SDL**: the game links SDL 3.2.12 statically *with dynapi*; the runtime answers
  `SDL_DYNAPI_entry` and fills its jump table with thunks to the real SDL3 on Android.
- **OpenGL → GLES**: 3,293 generated GL thunks (Khronos `gl.xml`); GLSL 150 shaders are translated to
  ESSL 3.10 at run time with glslang + SPIRV-Cross; DXT textures are decoded to RGBA8; blit, cap and
  format differences are handled in `gl_es.c`.
- **Android app** (`android/`): launcher (data import, options) + an SDL activity; touch → mouse
  mapping with right click and drag support lives in `runtime/src/sdl_bridge.c`.

Repository layout: `jit/` clean-room Cranelift ARM64 Lazy JIT crate · `runtime/` Win64 runtime ·
`tools/` catalog, lift passes, generators, build scripts · `config/` per-build AOT lift settings ·
`host/` Linux debug host · `android/` the app · `docker/` build image · `port/RECOMP_STATUS.md`
status/evidence · `AGENTS.md` developer notes.

## Development

A Linux debug host (Xvfb + Mesa, desktop GL or GLES) runs the same runtime and lifted code:
`tools/build_host_deps.sh`, `tools/build_stale.sh`, `tools/hostlink.sh`, then
`GAME_DIR=/path/to/Mewgenics tools/hostrun.sh <name> <seconds>`. Debug switches (`W64_*`
environment variables: tracing, GL error checks, profiler, scripted input, frame capture) and the
device workflow are described in [`AGENTS.md`](AGENTS.md).

## Credits

- **zwaetschge**: the original port, which this continues.
- **espi0207**: [MewDroid Duo](https://github.com/espi0207/mewdroid-duo), where much of the speed comes from. If you have a
  device with two screens, use that one.

## License

The code in this repository is MIT licensed (see [`LICENSE`](LICENSE)). Third-party components and
their licenses: [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). The game, its code and its data
are not covered and remain the property of their owners.
