# Changelog

## 0.4.2 — 2026-12-25
- **A new icon, a dripping paw,** in the start menu and on the loading screen too, in the same colours. It fills its place; before,
  phones put the cat small into a white square.
- **A new start menu** that uses the whole screen: Play on the left, the options on the right, the rarely needed ones under "More".
- **The game's own paw** in the start menu and on the loading screen, taken from your `Mewgenics.exe` once the game is imported. The
  app does not contain it, so on the home screen it keeps its own icon.
- **"Open the game directly":** the icon skips the menu. A "Menu" button on the loading screen leads back to it, and so does holding
  the app's icon. After a start that failed the menu shows by itself.
- **Holding the app's icon** offers Play, Menu and Mods.
- **A shorter start:** 8.6 s instead of 13.7 s until the first picture on a OnePlus 12 (mean of 4 and 4 starts, by turns). The checksum of the 5 GB `resources.gpak` is taken once and again when the file
  changes, not at every start; files are read in one piece; translated shaders are kept; the translator uses vector instructions
  where it took vectors apart before. The first start after the update prepares the game once more.
- **Less work per frame in the house,** on a PC a quarter less for the game's thread without the graphics driver. On a OnePlus 12, which
  held 60 FPS before too, no difference could be measured. Numbers the game reads from its save hundreds of times in every frame are remembered until the save changes, and looking up
  children by name no longer copies the name. Sound channels in which nothing plays are not mixed
  (the other threads together: about a fifth less work on the phone).
- **Less work after the start:** the pictures of the game are unpacked by Android's own zlib and compressed almost three times as fast (on a PC),
  with the same result.
- **Less waiting for memory while loading:** small blocks the game gave back are kept for it, 80 % of its requests instead of 28 %.
- **The start again:** 8.3 to 6.1 s on a OnePlus 12 (4 and 4 starts). The shapes the game cuts its drawings into, 135 000 of them at every start, are kept (about 80 MB), and
  four threads instead of one unpack the pictures that are needed at once.
- **The picture stands still for less time on the way into a fight:** 0.50 instead of 0.62 s on a OnePlus 12 (6 and 6 times) since PNG files
  are read by Android's zlib and vector instructions, on top of about 2 to 1 s from the threads above.
- **Fix: "Import PC save" refused good saves on newer versions of Android** ("TEXT value in properties.data"). The check now leaves
  the save as it is where Android's SQLite knows the game's kind of tables.
- **Fix: the game closed when it saved, with a save copied in by hand** (over a cable or with a file manager) that the app may read
  but not write. Such a file is replaced by a copy that is the app's own, before the game opens it.
- **Fix: broken drawings on some Adreno GPUs** (seen on an Adreno 740, not on the 750 of a OnePlus 12), since the fix for the stutter in
  0.4.0. New shapes now go through a new small buffer each time.
- The three errors were found and described by MewDroid Duo; the fixes here are our own code. They were checked on a PC and an
  emulator; nobody has tried this version on an Adreno 740 yet.
- Logs say more about speed: the screen the game is on, the work of its other threads, the heat and the clock limits of the phone.
- Exported logs hold the five starts before the last one too.
- **After a crash of the game the log says where it happened,** and the start menu shows the first line of it. Before, the log just ended.

The layout of the menu and the direct start follow MewDroid Duo. Keeping the shaders is an idea from MaximilianoCortes/mewdroid-DS.

## 0.4.1 — 2026-12-23
- **Frame rate limit in the start menu:** 30, 60 or no limit. On a slower phone a steady 30 looks better than a rate that jumps,
  and the phone stays cooler. A new installation starts with 60; one that has run before keeps what it has.
- **The game's language in the start menu**, all ten of them. A new installation starts in the language of the phone if the game
  has it.
- Exported logs name the frame rate limit.

Both are the game's own settings (`settings.txt`), shown the way MewDroid Duo does it. The runtime is the one of 0.4.0.

## 0.4.0 — 2026-12-23
First version of this continuation of the original port (0.3.7 by zwaetschge). Look and launcher are those of the original.
It has its own app id (`io.github.ysosrsss.mewgenics`), so it installs next to the original port and next to MewDroid Duo.
Measured on a OnePlus 12 (Snapdragon 8 Gen 3, Android 16), on a warm phone, in the house with 8 cats and rain.

New here:
- **Fix: frozen picture after coming back from another app.** The game took the pause for one very long frame and then paid it
  back with steps of 0: music played, the picture stood still for about 0.4 x the time away. The game's clock now stops in the
  background.
- **Fix: a stutter every few seconds.** The game adds new shapes to one 80 MB buffer; for 160 bytes the Adreno driver copied all
  of it (37 ms). Such writes now go through a small staging buffer.
- A loading screen in place of the black one while the game starts.
- **Mods in the start menu:** add from a ZIP file or a folder, switch on and off, delete. Mods with a Windows DLL are switched
  off, with a note that a DLL does not run here. Checked with a small test mod that changes a text in the house.
- **Fix: importing a game update.** `Mewgenics.exe` is always copied, and `resources.gpak` whenever its size or date differs.
  Before, a new file of the same size as the old one was skipped. An import that stops half way leaves the old version whole.

From [MewDroid Duo](https://github.com/espi0207/mewdroid-duo) by espi0207, without its second screen, menu and look:
- **Its faster JIT (0.5.0).** The whole game is translated once before the first start (11 s on a OnePlus 12, with a progress
  bar). House: 11-12 fps in 0.3.7, about 60 now.
- One window and GL context, per-thread `free` quarantine, performance hints for the CPU (Android 13+).
- A missing file no longer costs a read of its folder (0.5.1): the game looks for its save's side files 480 times a second.
- No crash when the adventure box picks up a cat at the end of the night (a bug of the game itself).
- Mods: every folder in `files/game/mods/` is loaded.
- The functions that run on the host are found by their code in versions of the game nobody has listed (0.5.1); here also the
  two behind the crash at the end of the night.
- Importing a PC save works on Android 13 and older too, and the system bars no longer stay over the game on Android 13.
- The logs of the last five starts are kept; a save export can no longer pick the wrong slot.

Also: declared as a game, so that the phone's game mode knows it.

## 0.3.7 — 2026-12-10
- **Qualcomm Adreno Battle-Turn TBO Stall Fix (Issue #12):**
  - `runtime/src/gl_es.c`: Restricted the `v0.3.5`/`v0.3.6` `glBufferData(GL_TEXTURE_BUFFER, ...)` → `glTexBuffer` re-attach workaround strictly to ARM Mali GPUs (or drivers that reject initial `glTexBuffer` with `0x501`/`0x502`).
  - On Qualcomm Adreno (e.g. Adreno 840 / Snapdragon 8 Elite, Adreno 7xx/6xx), `glBufferData` on `GL_TEXTURE_BUFFER` now passes straight through without invalidating the TBO descriptor or triggering driver flushes on every turn-overlay update, while preserving 100% of the Mali-G52/G57 fix (#9).

## 0.3.6 — 2026-12-10
- **Mali-G52/G57 Per-Texture-Unit TBO Tracking Fix (Issue #9):**
  - `runtime/src/gl_es.c`: Tracked `glActiveTexture` (`GL_TEXTURE0..31`) and replaced the single global `g_bound_tbo_tex` scalar with a per-unit `g_bound_tbo_tex[32]` array.
  - Fixes a `v0.3.5` regression where `es_glBufferData(GL_TEXTURE_BUFFER, ...)` restored a TBO handle from a *different* texture unit onto the currently active texture unit, causing intermittent screen glitches and lighting shifts during gameplay on Mali-G52.
  - Also records TBO links before the `texbuf_is_seen` fast-path return in `es_glTexBuffer` so re-bound TBO buffers stay tracked with zero `glGetError()` overhead.

## 0.3.2 — 2026-12-09
- **Mali-G57 / Valhall `glTexBuffer` regression fix & Steam `1.1` shader hardening:**
  - `runtime/src/gl_es.c`: `glTexBuffer{,ARB,EXT,OES}` and `glTexBufferRange{,EXT,OES}` now execute
    directly first (matching `v0.3.0` behavior on drivers such as Mali-G57 MC2 where pre-binding
    `GL_TEXTURE_BUFFER` could corrupt `bitmap_atlas_info`); only if the driver rejects an unbound
    handle with `GL_INVALID_OPERATION` (`0x502`) and `!glIsBuffer(buf)` is the buffer materialized
    via `GL_ARRAY_BUFFER` (`0x8892`) and retried once with diagnostic logging.
  - `runtime/src/glsl_xlate.cpp`: Generalized `rewrite_for_mali()` to split **all** `mat2x4`
    inter-stage varyings (in any `struct` or standalone `in`/`out`) into plain `vec4` pairs and log
    a warning if any `mat2x4` varying remains in emitted ESSL — protecting against Steam `1.1`+
    shader changes on ARM Mali Valhall GPUs.
- **1-Tap Export Log (GitHub) via Android SAF:**
  - Added **Export Log (GitHub)** / **Log für GitHub exportieren** (`ACTION_CREATE_DOCUMENT`) with
    a diagnostic header (APK/mode, device/ABI, render resolution, active GLES renderer) and
    teardown-spam filtering, localized in English and German.

## 0.3.1 — 2026-12-05
- **Mali `glTexBuffer` fix (Issues #3 & #7, credit: `LukeValen`):**
  - OpenGL ES 3.2 on ARM Mali strictly rejects `glTexBuffer` / `glTexBufferRange` with
    `GL_INVALID_OPERATION` when passed a bare `glGenBuffers()` handle that has never been bound
    with `glBindBuffer(GL_TEXTURE_BUFFER, buf)` yet (desktop GL accepts it).
  - `runtime/src/gl_es.c` now intercepts `glTexBuffer{,ARB,EXT,OES}` and
    `glTexBufferRange{,EXT,OES}` and materializes any unbound buffer object via `glBindBuffer`
    first, restoring full texture-buffer rendering on Mali GPUs alongside the `0.2.4` shader fixes.
- **Full English + German Launcher Localization (Issue #7):**
  - Added Android string resources in English (default, `res/values/strings.xml`) and German
    (`res/values-de/strings.xml`) across `Launcher`, `GameImporter`, and `SaveManager` so the app
    automatically matches the device language.
  - Added a one-tap **Clear JIT cache** button in the Lazy JIT launcher.

## 0.3.0 — 2026-12-04
- **Clean-Room On-Device Cranelift ARM64 Lazy JIT (`--lazy` / `W64_LAZY_JIT=1`):**
  - Added a clean-room Rust `jit/` crate (`iced-x86 1.22` + `cranelift-codegen 0.138`) that decodes
    and JIT-compiles functions directly from the user's own `Mewgenics.exe` on-device to native
    ARM64 machine code — **zero lifted game code** in the APK (`libmain.so` shrinks from ~78 MB to
    ~12 MB, allowing clean-room APK distribution with zero copyrighted game bytes).
  - **Dynamic Win64 PE Import Binding:** Resolves all 456 PE imports at load time directly from
    `Mewgenics.exe`'s Import Directory (`DataDirectory[1]`), removing the single-SHA-256 build lock
    so any Win64 Steam update of `Mewgenics.exe` can run.
  - **Persistent ASLR-safe On-Device Code Cache:** Compiled functions are cached in
    `user/jit_cache/mewjit-v1-aarch64-<sha16>.bin` and reloaded across restarts in ~200 ms
    (7,578 cached functions reloaded in 191 ms on Galaxy Tab S8 Ultra; 100–120 FPS).
  - **Mega-Function Chunking & C++ EH Support:** Functions > 1,024 instructions (such as 256 KB C++
    static initializers) are cleanly chunked with lazy `SE_TAIL_PENDING` transitions while preserving
    Win64 `.pdata` C++ exception-handling landing pads across chunks.
  - **Hot Host Overrides Preserved:** `stb_dxt` and `miniz` native C overrides remain active on
    matching Steam builds via `w64_jit_skip_va`.
  - **Launcher UI:** Displays `Clean-Room Lazy JIT für Android (v0.3.0)` and live on-device
    `JIT-Cache` size; validates any Win64 PE32+ `Mewgenics.exe` on import.
  - **Expert AOT Mode Intact:** Classic static C recompilation (`tools/build.sh /game/Mewgenics.exe`)
    continues to work unchanged alongside `--lazy`.

## 0.2.4 — 2026-12-04
- **SteamFriends018 crash fix (Issue #5):** Fixed an off-by-one in the `ISteamFriends` vtable stub
  where `GetFriendCount` (`#2`) returned `1` instead of `0` and `GetFriendPersonaName` (`#6`)
  returned `NULL`, causing a reproducible null-pointer `SIGSEGV` once the game queries Steam
  friends.
- **Mali-G615 / Dimensity 8300 white-screen fix (Issues #2 & #3):** Split `mat2x4 color_xform`
  inside `struct vertex` into two `vec4` varyings and enabled SPIRV-Cross I/O block flattening
  (`force_flattened_io_blocks`) so no `struct` or non-square matrix varyings cross the VS→FS
  boundary on ARM Mali Valhall drivers; also guarded `log2(0)` in `mip_level()`.
- **Clean `:game` process isolation & crash diagnostics (Issue #6):** `MewActivity` now runs in its
  own `:game` process and always terminates cleanly on exit so relaunching never collides with a
  stale `0x140000000` mapping; if the game exits unexpectedly, the launcher now shows a clear note
  pointing to `user/runtime.log` instead of looking like missing game files.

## 0.2.3 — 2026-12-02
- **Caves crash fix (Mali / Dimensity & all OpenGL ES drivers):** `GL_RGBA16F` HDR framebuffers in
  Caves were created with desktop-style `GL_UNSIGNED_BYTE` type, which OpenGL ES rejects with
  `GL_INVALID_OPERATION` (`0x502`), leaving an incomplete FBO (`0x506`) that crashed Mali drivers
  before battle. Float textures (`RGBA16F`, `RGBA32F`, `RGB16F`, `R/RG16F/32F`) and float
  renderbuffers now use valid ES types/caps and MSAA sample clamping; `uniform sampler2D noise`
  (renamed to `_noise` by SPIRV-Cross in Caves godrays & vignette shaders) is now resolved cleanly.
- **Smoother rain & battles:** Eliminated per-blit `glGetIntegerv`/`glGetError` pipeline stalls on
  non-MSAA framebuffers, added a 16 MB warm cache in the memfd arena to prevent `fallocate` +
  page-fault stutter on transient particle/combat buffers, and added a 1280 px Performance render
  preset alongside 1920 px Standard and Native resolution.
- **PC Save Import & Export:** Import `.sav` files from Steam (`steamcampaign01..03.sav`) into any
  slot right in the launcher (with automatic backup & `owner_steamid` alignment), plus export back
  to PC.
- **Easy Right-Click & Middle-Click (Tactical View):** Added a compact draggable/collapsible
  floating `R` / `M` helper pill (tap `R` for one-shot right-click, long-press `R` to lock; tap `M`
  to toggle middle-click / tactical view) plus 3-finger tap for middle-click and wider 2-finger
  right-click timing.

## 0.2.2 — 2026-11-24
- DXT texture atlases are decoded to RGBA8 on every OpenGL ES driver. Drivers that expose S3TC
  (Adreno 840, Galaxy Z Fold8) showed battles without floor and with broken scenery, because the
  game allocates compressed atlases with `glTexImage3D`, which ES does not allow.

## 0.2.1
- "Save and Quit to Desktop" exits cleanly (two CRT atexit thunks were missing from the lift).
- x87 control-word instructions of the CRT are handled.
- Game data is also found in the app's OBB folder (`Android/obb/ch.plum.mewgenics/`).

## 0.2.0
- Renders at up to 1920 px width and lets the compositor scale (storage/inventory screens 22 → 60+
  fps on a 2960×1848 tablet); launcher option for full resolution.
- Reliable finger drags (cats, items, collars), first tap previews / second tap confirms.
- Relaunching from the home screen returns to the running game.
- Short-lived game threads free their memory.
- Lifter: functions after `ret`/`int3` padding are found (fixed a crash in the first battle).

## 0.1.0
- First Android build: boot, menus, saves, map, first battle; low-memory profile and memfd arena so
  the game stays under vendor memory limits; GLSL 150 → ESSL translation; DXT decode; touch → mouse.
