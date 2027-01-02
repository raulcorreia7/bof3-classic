# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/), and this project
adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.5.2] - 2027-01-02

### Added

- Added a Modern JRPG default keyboard layout alongside a selectable Classic preset (#116).
- Added shared local and CI fast gates (`make check-fast`, `make preflight`) covering formatting,
  Ruff, shader validation, Android tests/DEX, `clang-tidy` across all 42 Classic units, and
  `ripwire` architecture and quality-delta checks (#102, #103, #115).

### Changed

- Aligned retail Cross and Triangle actions and stopped `Escape` from quitting the game immediately,
  reserving quit for explicit shortcuts (#116).
- Flattened Classic application sources into `src/app/` and decomposed core video and app loops into
  shallow dispatchers (#100, #117).
- Updated `third_party/bof3-decomp` to `4122a42b8e` (#104, #106, #108, #109, #111, #113).

### Fixed

- Preserved projected spell radii, returned `sq` from `VectorNormal`, matched actor and gauge
  callbacks with row-based palette-bank access, and synced native equipment bounds guards from
  `bof3-decomp` (#104, #106, #111, #113).
- Released native slot storage on game module unload, freed the logo decoder when quitting during
  playback (0 AddressSanitizer leaks), and avoided loading a second C++ runtime with the Linux game
  module (#111, #112).
- Derived monotonic Android `versionCode` values from the project version (`500299` for `0.5.2`) so
  release upgrades sort reliably above development and release-candidate builds (#114).
- Fixed Linux x64 release packaging verification on Ubuntu 24.04 when `readelf --notes` returns exit
  status 1 on SDL3 FDO metadata notes after decoding the GNU x86-64 ISA property.

## [0.5.0] - 2026-12-30

### Added

- **Porting & Platforms**
  - Added the generic `IGenericPort` porting seam and split the software rasterizer into a
    zero-SDL3 `bof3_raster` target (#95).
  - Added Linux MinGW-w64 cross-compilation support for Windows x64 releases (#94).

### Fixed

- **Platform, Console & Decomp**
  - Hardened platform, console, build, and test paths across desktop and headless configurations
    (#97).
  - Synced `third_party/bof3-decomp` with bounds and 64-bit portability fixes (`397b8a3c`).

## [0.4.20] - 2026-12-29

### Fixed

- **Android**
  - Fixed a startup crash on Android devices such as the Galaxy A54 caused by a mismatched disc
    status signature between native code and Java, and added tests that check those signatures
    against `android/NativeDisc.java` (#86, #88).
  - Enabled 16 KB page alignment for the bundled SDL3 library alongside the app binary so it loads
    properly on Android 15 and newer (#88).
- **PlayStation 1 Accuracy**
  - Restored original 1x PlayStation timing by default with accurate NTSC (59.8173 Hz) and PAL
    (49.7468 Hz) refresh rates (#89).
  - Fixed audio startup clicks, smoothed volume limiting, and added fade ramps when pausing and
    resuming (#89).
  - Fixed several graphics, sound, and disc handling bugs, including overlapping VRAM copies,
    horizontally flipped sprites sampling an extra texel, stale texture page state, full-VRAM
    clears, and sound state resets (#89).
  - Improved 8-way isometric analog stick movement and stopped `Alt+Enter` fullscreen toggles from
    also pressing `Start` (#89).

### Changed

- **Portability & Builds**
  - Simplified the internal host layer around a single platform interface supporting Vulkan,
    OpenGL ES, and software rendering across desktop and Android (#86, #87, #89).
  - Fixed release build errors on Linux, Windows, and Android and fixed the macOS packaging smoke
    check (#92).
  - Lowered peak memory and CPU usage during builds and CI by capping link and LTO concurrency,
    shrinking sanitizer debug symbols, and enabling build caching (#84).
  - Refreshed `README.md`, `docs/porting.md`, and contributor guidelines in `AGENTS.md` (#90).

## [0.4.18] - 2026-12-25

### Changed

- **Decomp & Overlays**
  - Updated `third_party/bof3-decomp` to 428/428 `MATCHING=1` (`d11b3fe506`).
  - Switched EMI overlay resolution in `src/game/emi.cpp` to deterministic `(emi_slot, emi_entry)`
    lookup via `HOOK_EMI_NEXT_ENTRY` and `native_find_image_by_emi`.
  - Replaced the unbundled `Area_RunSetupStream` compile-definition override with the upstream
    `HOOK_AREA_SETUP_RECORDS` hook.
- **Build System**
  - Cleaned up redundant CMake target lists and link-group wrapper checks across
    `CMakeLists.txt`, `cmake/Toolchain.cmake`, and `src/game/CMakeLists.txt`.

## [0.4.17] - 2026-12-24

### Fixed

- **World Map & Overlays**
  - Updated `bof3-decomp` with the native overlay module ID fix so all 424 native images match
    retail EMI tables (resolves the Rei-to-Yraal `area016` crash).
  - Updated safety seam names and cleared archive header warnings.
- **Build & CI**
  - Updated `setup-android` to `v4.0.4` and aligned release version metadata for all desktop and
    Android packages.

## [0.4.15] - 2026-12-24

### Fixed

- **Build & CI**
  - Routed Android release builds only to Android-capable runners (`SELF_HOSTED_ANDROID_RUNNER` or
    `ubuntu-26.04`) instead of falling back to Linux-only runners without the Android SDK.
  - Dropped heavy `clang-analyzer-*`, `misc-include-cleaner`, and
    `bugprone-unchecked-optional-access` passes from `.clang-tidy` and added fast `ccache` flags.

## [0.4.14] - 2026-12-24

### Fixed

- **Gameplay**
  - Fixed the Adult Dauna Mine Garr mine-cart interaction on 64-bit native builds by computing
    sibling-field offsets with `FIELD_DELTA` / `SIBLING_ADDR` / `SIBLING_REF` instead of hardcoded
    32-bit negative displacements.

### Changed

- **Build & Licensing**
  - Restored Classic's original code license to `MITNC-1.0` (`bof3-decomp` remains `CC0-1.0`).
  - Enabled `BOF3_DECOMP_NATIVE_BUNDLE=ARCHIVE` for faster native compilation and added Android
    16 KB ELF page alignment.
  - Trimmed redundant CI steps and added `CCACHE_DEPEND=1` caching.

## [0.4.13] - 2026-12-24

### Fixed

- **Gameplay**
  - Fixed the Adult Dauna Mine Garr mine-cart interaction on 64-bit native builds by computing
    sibling-field offsets with `FIELD_DELTA` / `SIBLING_ADDR` / `SIBLING_REF` instead of hardcoded
    32-bit negative displacements.

### Changed

- **Build & Licensing**
  - Enabled `BOF3_DECOMP_NATIVE_BUNDLE=ARCHIVE` for faster, lower-churn native compilation across
    all decomp domains after aligning `area030` fishing shop declarations and fixing `ccache`
    macro-only PCH invalidation (`CCACHE_DEPEND=1`).
  - Migrated Classic's original code license dedication to `CC0-1.0` and updated `README.md` with
    the `SLUS-00422` disc note.

## [0.4.12] - 2026-12-24

### Changed

- **For Players**
  - Added Steam Deck (`linux-x64-steamdeck`) and native (`linux-x64-native`) Release presets and
    refreshed `README.md` with a 3-step Quick Start, `/releases/latest` links, supported platforms,
    and `CPU_ARCH` build instructions.
  - Updated Android CI builds to target Android SDK 36 (`platforms;android-36`,
    `build-tools;36.0.0`, `ndk;30.0.16248370`) while keeping the portable `linux-x64` release archive
    on Ubuntu 24.04 with glibc 2.39 compatibility for SteamOS.
- **For Developers**
  - Bumped `third_party/bof3-decomp` to `061c0ba255` (`#4072`, `#4073`, `#4074`) and
    `third_party/psyz` to `eca5239c24` (MPL 2.0 `LICENSE` update); kept `third_party/SDL` at
    `release-3.4.22` (`4efb4a0d95`).
  - Removed `tools/decomp_python.py` and the generated `decomp-python` wrapper in
    `src/game/CMakeLists.txt`, wiring `BOF3_DECOMP_NATIVE_CACHE` directly (default
    `build/.cache/native-emit`, respecting `-D` and environment overrides).
  - Simplified CMake scripts, consolidated modules, and pruned redundant presets (`#74`).
  - Moved directory-level compile flags onto a scoped `project_options` `INTERFACE` target in
    `cmake/Toolchain.cmake` (0 first-party directory-scope flag leaks), dropped redundant internal
    `_bof3_` prefixes, and added unprefixed `CPU_ARCH` (`portable`, `x86-64-v2`, `x86-64-v3`,
    `steamdeck`, `native`).
  - Added fast linker detection, shared PCH, unity dev presets, and cached lint (`#71`), plus
    tightened module boundaries, contracts, CI speedups, and resampler cleanup (`#73`).
  - Moved PR checks (`gcc-15 g++-15`), `plan`, `android`, and `publish` GitHub-hosted CI jobs to
    `ubuntu-26.04` and updated `docs/ci.md` (`#75`).
  - Trimmed the release workflow to the four shipped platforms (`linux-x64`, `windows-x64`,
    `macos-arm64` and Android `arm64-v8a`): removed the `windows-x86` desktop target, the Android
    `x86_64` APK and the `windows-msvc-wine` job, and updated publish verification to match.

## [0.4.11] - 2026-12-23

### Fixed

- **For Players**
  - Added an explicit `OpenGL ES` renderer option in the Android launcher to match the backend
    selector, updated fallback labels and documentation, and improved Android surface-loss recovery
    when using OpenGL ES or software presentation.
  - Added Android Back button quit handling and cleared stuck touch fingers when losing focus or
    entering the background.
- **For Developers**
  - Enabled `SDL_OPENGLES ON` for Emscripten in `CMakeLists.txt`, added optional
    `android:glEsVersion="0x00020000"` in `android/AndroidManifest.xml`, and removed the private
    sibling `../decomp` fallback path from `CMakeLists.txt`.
  - Guarded `DisableBrokenLinuxHidapiDrivers()` under `#if defined(__linux__) && !defined(__ANDROID__)`
    and invoked it before `SDL_Init` in `src/platform/window/host.cpp` and `GamepadPool::OpenConnected`.
  - Retained `m_window` and `m_driver_name` in `SoftwareVideo` to recreate the renderer once on
    Android surface loss, capped consecutive present failures at 30, and rejected silent software
    fallback when probing `"opengles2"`.
  - Added `UsesSdlRendererFallback()` and `IsCpuSoftwareRenderer()` in `src/platform/window/host.{h,cpp}`,
    added `opengles` pill/string parity in `Launcher.java` and launcher layouts, and expanded
    `android/tests/test_build.py`.

## [0.4.10] - 2026-12-23

### Fixed

- **For Players**
  - Fixed Android startup failing with "Window framebuffer support not available" when Vulkan is
    unavailable or software rendering is selected by enabling SDL OpenGL ES support on Android and
    falling back to OpenGL ES if software rendering fails (`raulcorreia7/bof3-enhanced#193`).
- **For Developers**
  - Enabled `SDL_OPENGLES ON` inside `if(BOF3_ANDROID_APP)` in `CMakeLists.txt`, preserved prior
    Vulkan and backend initialization errors across renderer fallback steps in
    `src/platform/window/host.cpp`, retried `opengles2` on Android if `software` fails, and added
    a regression test in `android/tests/test_build.py`.

## [0.4.9] - 2026-12-23

### Fixed

- **For Players**
  - Improved Android GPU compatibility with automatic Vulkan, OpenGL ES, and software renderer
    fallback (`auto` default), VSync enforcement, background/foreground surface-loss recovery, and
    safer software texture recreation.
- **For Developers**
  - Added a Vulkan profile fallback ladder, atomic `SurfaceLifecycleState` transitions for render
    thread surface resume, `ScopedRenderPass` null-pass guards, and renderer fallback plan unit
    tests (`src/platform/video/gpu_sdl3_*.cpp`, `src/platform/window/host.{h,cpp}`,
    `src/platform/video/software_video.cpp`, `src/platform/android/disc_import.cpp`).

## [0.4.8] - 2026-12-23

### Changed

- **For Players**
  - Tightened README wording so setup, disc requirements, and build options are easier to scan
    (`#66`).
- **For Developers**
  - Organized changelog entries by audience (`For Players` and `For Developers`) to keep release
    notes clear and scannable (`#66`).

## [0.4.7] - 2026-12-23

### Fixed

- **For Developers**
  - Fixed Windows MinGW x64 and x86 Release test builds by using portable UTF-8 `.string().c_str()`
    paths and `_O_BINARY` file opens in `tests/platform/android_disc_import_test.cpp`.

## [0.4.6] - 2026-12-23

### Fixed

- **For Developers**
  - Checked `deflateInit2` and `deflate` return codes directly instead of using `assert` in
    `tests/platform/android_disc_import_test.cpp`, avoiding `-Werror=unused-variable` in Release
    (`-DNDEBUG`) builds.
  - Included `<fcntl.h>` on Windows in `src/platform/android/disc_import.cpp` so MinGW x64 and x86
    builds find `_O_RDONLY` and `_O_BINARY`.

## [0.4.5] - 2026-12-23

### Fixed

- **For Developers**
  - Registered the Ninja `link` job pool through the `JOB_POOLS` global property in
    `cmake/Toolchain.cmake`, fixing Release builds that failed with `unknown pool name 'link'`
    (`#62`).

## [0.4.4] - 2026-12-23

### Added

- **For Players**
  - Classic now reads standalone `.iso`, `.img`, and `.bfs` disc images directly alongside `.cue`,
    `.bin`, and extracted disc folders (`#59`).
  - Release builds now include stripped Windows x86 and Android targets.
  - Updated desktop and Steam artwork under `steam/`: `library-logo-1280x720.png`,
    `icon-{16..1024}.png`, `app-icon-184x184.jpg`, multi-size `bof3.ico`, 11-chunk PNG `bof3.icns`,
    text-free `library-hero-3840x1240.png`, `capsule-keyart-*` PNGs, and logo-composited capsules
    (`#53`).
  - Updated Android launcher artwork under `android/res/`: raster mipmaps (`ic_launcher` and
    `ic_launcher_round` across `mdpi` to `xxxhdpi`), safe-zone-padded adaptive
    `ic_launcher_fg_art.png` with a radial fade, Android 13+ monochrome vector layer,
    `drawable-xhdpi/tv_banner.png` (320x180), and `drawable-xxxhdpi/splash_emblem.png` (512x512)
    (`#53`).
  - Added an Android 12+ splash screen (`android/res/values-v31/styles.xml`), a pre-API-31 launch
    drawable (`android/res/drawable/splash_screen.xml`), and an adaptive launcher icon (`#51`).
- **For Developers**
  - Added cross-OS `Makefile` defaults, `doctor.cmake`, a PR template, and aligned
    `ANDROID_BUILD_DIR` with the `android-arm64` CMake preset.
  - Added the `linux-dev` CMake preset (`-Og -g1 -fno-omit-frame-pointer`), optional
    `BOF3_SPLIT_DWARF` (`-gsplit-dwarf`, `-gz=zstd`, `-Wl,--gdb-index`), `sccache` fallback when
    `ccache` is absent, `CCACHE_SLOPPINESS` propagation with PCH, and default Ninja `link` job
    pooling (`#56`).

### Changed

- **For Players**
  - Rebuilt the Android launcher around Vulkan by default, adding the HD splash emblem header,
    edition and status pills, native ripple and gold focus-ring buttons, larger touch targets, a GPU
    capability badge, a saved renderer picker, and universal SAF disc import (`#51`, `#57`).
  - Android disc import now runs in native C++23 with streaming ZIP extraction and zip-slip, symlink,
    entry-count, and size guards instead of Java (`#59`).
  - Retired the moving `nightly` tag and scheduled nightly release. Releases now publish from
    version tags with `SHA256SUMS.txt` checksums and notes drawn from this changelog.
- **For Developers**
  - Replaced the Android Java disc manager and programmatic theme builders with a C++23 disc core
    (`ZLIB::ZLIB`), a C11 ABI, a thin JNI bridge, and declarative Material XML layouts compiled with
    `aapt2 link --java` (`#59`).
  - Replaced PSYQ function-like and integer-constant macros with portable `PSYQ_INLINE` functions
    and grouped `enum` constants, and ported `src/console/spu/libsnd.c` to C++23
    `src/console/spu/libsnd.cpp` while keeping `extern "C"` ABI exports unchanged (`#55`).
  - Updated `third_party/bof3-decomp` through `17fcfbf3` (`#4055`, `#4057`), fixing POSIX separator
    normalization on Windows MSVC builds.
  - Release jobs now validate the tag base version against `CMakeLists.txt` and `CHANGELOG.md` and
    stage draft releases from Keep a Changelog notes.
  - Switched the first-party license to `MITNC-1.0` and updated CI and release workflows to use
    GARM-native `runs-on` fallbacks.

### Fixed

- **For Players**
  - The release publish job now picks up unversioned Android APK filenames (`#50`).
- **For Developers**
  - Suppressed Windows modal error dialogs via `SetThreadErrorMode` around `SDL_LoadObject` in
    `src/platform/window/shared_library.cpp`, added `--timeout 120` to CI `ctest` calls, and built
    all test targets before running `ctest` in Windows MSVC jobs.
  - Removed four unused `constexpr` constants in `src/console/memcard.cpp` for macOS arm64 Clang
    and rewrote `if !consteval` branches in `src/base/endian.h` for MSVC `C4702` under `/W4 /WX`.
  - Fixed `windows-msvc-wine` builds by updating `bof3_formats` to `6c4710ae`, enforcing
    MSVC-compatible options on `formats_memcard`, installing `PyYAML` in a virtual environment, and
    passing `Python3_EXECUTABLE` to CMake.
  - Fixed `windows-x86` CI by installing 64-bit host `glslang`, `python`, and `python-yaml` MSYS2
    packages while keeping the `mingw-w64-i686` compiler toolchain.
  - Removed the unused `libcard` compatibility header.

### Removed

- **For Players**
  - Removed the OpenGL ES fallback and `glEsVersion` Android manifest requirement (`#57`, `#58`).
- **For Developers**
  - Opted out of optional Vulkan 1.0 features (clip distance, depth clamping, indirect draw first
    instance, and anisotropy) for mobile GPU compatibility and enabled depth clipping on graphics
    pipelines (`#57`, `#58`).

## [0.4.3] - 2026-12-20

### Fixed

- **For Developers**
  - Kept GCC array-bounds diagnostics as warnings for decompiled native overlay code in Release
    builds, where the original game copies past a five-byte name row.

## [0.4.2] - 2026-12-20

### Fixed

- **For Developers**
  - Ran the macOS host check under Bash on Windows before MSYS2 initializes so hosted Windows
    runners package Classic cleanly.

## [0.4.1] - 2026-12-20

### Changed

- **For Developers**
  - Release builds fall back to GitHub-hosted Linux x64/arm64, macOS x64/arm64, and Windows x64
    runners when self-hosted runner variables are unset, so version releases package every desktop
    target.

## [0.4.0] - 2026-12-20

### Added

- **For Players**
  - Added an Android build and launcher. On first launch, pick the folder with the US Redump CUE and
    both BIN tracks; the app verifies and copies the disc into private storage, then starts
    *Breath of Fire III* fullscreen. Later launches skip setup and boot straight into the game.
  - Added a *Breath of Fire III* Classic video link to the README.
- **For Developers**
  - Added Android build support behind `BOF3_ANDROID_APP`, the `android-arm64` CMake preset,
    `make android` / `make android-test`, and `android/build.py` to package a Classic SDL3 Activity
    APK. Android builds Classic as a shared library against shared SDL3 with app-internal storage,
    Bionic/PsyQ shims, and disc manifest verification; host tests cover SDK/NDK discovery,
    manifest/activity wiring, and disc import.

### Changed

- **For Developers**
  - Updated `third_party/bof3-decomp` to `9eb1758e64` (area 099 callback-table fix, battle panel
    task-stride fix, and header/alias/bounds refactors).
  - Moved the desktop workflow to self-hosted runners selected via `SELF_HOSTED_*_RUNNER` variables,
    with a target plan job, a `windows-x64-msvc-wine` verification job, notices for unconfigured
    runners, and `publish` gated on every variable and job. Documented the runner policy and macOS
    cross-compile limit in `docs/ci.md`.
  - Parallelized `make format` with `xargs -P` and removed the two-worker cap on `make lint`.
  - Trimmed duplicate `--version`/`--build-info`/`--help` subprocess tests and redundant static
    assertions covered elsewhere.

### Fixed

- **For Players**
  - Fixed a crash at the Mt. Boumore elevator (area 099) by restoring the refresh-camera callback
    to its function table, and fixed battle panel view advancement to use the panel task stride.

## [0.3.2] - 2026-12-18

### Fixed

- **For Developers**
  - Fixed Linux x64 packaging verification when `readelf --notes` returns non-zero for FDO metadata
    while the GNU ISA property is still readable.

## [0.3.1] - 2026-12-18

### Added

- **For Players**
  - `--version` now shows the short Git commit and build type, and `--build-info` adds the full
    commit hash, compiler, and build target.
- **For Developers**
  - Pass `-DBOF3_BUILD_COMMIT=<sha>` when building without Git metadata.

### Fixed

- **For Developers**
  - Fixed Clang builds of the audio resampler and kept the shared-module test working with stripped
    Release binaries.

## [0.3.0] - 2026-12-18

### Added

- **For Players**
  - Added `fast_forward_audio` (`time_stretch`, `pitch_shift`, or `mute`) to control how audio
    sounds when speeding through title loading.
  - Added Steam store artwork under `steam/`.
- **For Developers**
  - Added CMake presets, the unified `build/<preset>/bin` layout, release packaging settings, and
    opt-in `BOF3_TRACE` timing and audio tracing.

### Fixed

- **For Players**
  - Fixed audio distortion and uneven timing during normal play and speed changes with band-limited
    resampling, slow drift correction, anti-aliased acceleration audio, click-free mode changes, and
    steadier frame pacing.

## [0.2.2] - 2026-12-17

### Changed

- **For Developers**
  - Pinned `third_party/bof3-decomp` to `main` `a5fda750da` (v0.2.2) and reverted multi-renderer
    (bgfx/Vulkan) selection and VEMI EMI sync from `bof3-decomp` (`#24`).
  - Hardened MinGW builds: static whole-archive `winpthread` via `target_link_options`, runtime
    archives excluded from exports, `libstdc++` linked before `winpthread` inside `-Bstatic`, `lld`
    skipped under GCC LTO, pre-installed MSYS2 reused on self-hosted Windows, IPO/LTO disabled on
    MinGW, `_SsFCALL` exported on macOS, and Mach-O leading underscores accepted in the `nm` symbol
    check.
  - Hardened audio DRC/underrun handling, callback-level DRC step freeze and period reservation,
    tile-exact GPU dirty tracking, and endian fast paths.
  - Linked the vendored SDL3 into `classic_test` for its gamepad teardown test.

### Fixed

- **For Players**
  - Fixed a gamepad teardown leak when quitting the pad pool on shutdown (`#26`).
  - Balanced audio initialization and detached the disc cleanly on shutdown (`#25`).
- **For Developers**
  - Avoided MinGW type-limit regressions (`#25`).

## [0.2.1] - 2026-12-15

### Changed

- **For Players**
  - Synced `third_party/bof3-decomp` (`main` `2265ed9946`, PR `#3811`) with 60-file native
    playability and 64-bit correctness fixes across battle effects (Fire Breath, Bone Dance,
    Identify, Cyclone, Quake, party effects), Fairy Village and Fairy Casino, 15+ area overlays
    (including Tidal Caves, Steel Beach, and Main Hall lifts), `sys_scratchpad`, and new-game
    character setup.
  - Shipped portable hardened Linux x64 (glibc <= 2.31 baseline, `--exclude-libs,ALL`,
    `-z,noexecstack`), Windows x64, and Windows x86 MSVC static runtime builds.

## [0.2.0] - 2026-12-15

### Added

- **For Players**
  - Added startup-dispatched SIMD software rendering (AVX-512BW/AVX2/SSE4.1/SSE2/NEON/Scalar) and
    Vulkan renderer optimizations for up to 3.4x faster low-end performance, plus VSync pacing and
    Gamescope/SteamOS fixes.
  - Added 32-bit Windows x86 MSVC builds alongside Linux x64 and Windows x64.
- **For Developers**
  - Added Windows MSVC and `msvc-wine` CMake presets (`CMakePresets.json`), CMake 3.28 minimum
    support, MIT `LICENSE`, refreshed `NOTICE` / `NOTICE-game`, and offline builds from pinned
    submodules plus vendored minicoro.

### Changed

- **For Players**
  - Classic stays 1:1 faithful to the original PlayStation release with no mod loader; use Enhanced
    0.2.0 for Luau/native mods and optional QoL features.
  - Classic loads the retail game code as a separate shared module (`game.so`, `game.dylib`, or
    `game.dll`) beside the executable; keep it in the same folder as `bof3-classic`.
- **For Developers**
  - Built the game module from pinned `bof3-decomp` `main` (`e6d16bc5f3`).
  - Reorganized the source tree by console device, platform backend, and runtime (`src/base`,
    `src/console`, `src/platform`, `src/runtime`, `src/api`, `src/game`, `src/app/classic`) with
    134/134 path parity with Enhanced and removed `psyq_module_exports.c`.
  - Verified Linux x64 (glibc 2.31 baseline) and Windows x64 (MSVC static runtime) builds.

### Fixed

- **For Players**
  - Fixed 11 native battle magic/effect crashes and hangs (`battle/15`, `battle/03`, Remedy,
    Combustion, War Shout, Bone Dart, Kaiser Breath, Shadow Breath, Aura Breath, Angel Tower) and
    the 64-bit Cyclone/Flying Kick homing softlock (`BattleRange::range_x`).
  - Fixed SPU memory read/write multi-wrap handling for long transfers.
  - Fixed crashes when casting Death and Sudden Death by declaring their full retail orbit buffers.
  - Fixed a 13-byte global buffer overflow during Dragon Gene transformations (`battle/15`).
  - Fixed six 64-bit native crash and state-corruption bugs in Super Combo, Pilfer, Zublo, arena
    boss battles, Beyd's training, and exiting the fishing shop.
  - Fixed garbled Abilities menu help text (Sort, Note, Gene) and out-of-bounds table reads in
    fishing (`area030`), Fairy Village (`commu01`), and scenario (`scena03`, `scena04`) overlays.
  - Fixed area setup in areas whose setup data continues past its first array (areas 003, 015, 026,
    037, 045, 050, and 094).
  - Fixed music looping (sequence controllers 64, 98, and 99) and SPU sound bank DMA tail uploads.
  - Fixed memory card writes so an incomplete or failed write fails cleanly without damaging the
    existing card.
  - Controllers connected during play now open one per frame without stalling, even if an open
    fails.

## [0.1.1] - 2026-12-13

### Changed

- **For Players**
  - Re-released with the *Breath of Fire III* decompilation pinned to `2d653ef` (writable native
    encounter rates), superseding the `0.1.0` tag's `2e01a27` pin. No other changes.

## [0.1.0] - 2026-12-13

### Changed

- **For Players**
  - First stable release. The binary now reports version `0.1.0` instead of `0.1.0-rc.2`, and
    inherits the RC2 changes below.
- **For Developers**
  - Bumped pinned dependencies: *Breath of Fire III* decompilation to `2d653ef` (14 commits past the
    RC2 pin, including the `platform/` SDK header layout and writable native encounter rates), SDL3
    to 3.4.22, and minicoro to `02dad0f`. PsyZ stays at `00fb42e`.

## [0.1.0-rc.2] - 2026-12-13

### Changed

- **For Players**
  - The loading pause after the logo is shorter. Set `BOF3_RETAIL_TITLE_TIMING=1` to keep the
    original loading pace. The movie and title animation play at normal speed.
  - Classic tries Vulkan first and falls back to CPU rendering through SDL if Vulkan cannot start.
    Set `BOF3_RENDERER=software` to skip the Vulkan check.

### Fixed

- **For Players**
  - Fixed a crash when the save diary fills all 64 bytes of the card title. Checked on Linux by
    creating a second slot, restarting, loading, and overwriting it on both software and Vulkan
    renderers.
  - Fixed a crash when the Windows logger shut down after the renderer.
  - The experimental software renderer draws the game and plays the opening video. Shading and
    timing can differ from a console, and older CPUs may struggle to keep up.
  - Both renderers reached the new-game name screen on Linux x64, and the Windows x64 build reached
    the title screen with software rendering under Wine. A full playthrough and tests on older
    physical hardware remain outstanding.

## [0.1.0-rc.1] - 2026-12-13

### Added

- **For Players**
  - The desktop launcher accepts a US CUE, a raw Mode 2 data track, or an extracted disc folder.
  - Linux and Windows x64 builds use standard controls, a 4:3 view, and native memory cards.
  - The current video backend needs Vulkan. Timing, sound, and video can differ from a console. The
    opening has been tested; full campaign coverage is still in progress.
- **For Developers**
  - Classic builds from a standalone C++23 source tree with pinned public dependencies.

[0.1.0]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.0
[0.1.0-rc.1]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.0-rc.1
[0.1.0-rc.2]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.0-rc.2
[0.1.1]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.1
[0.2.0]: https://github.com/raulcorreia7/bof3-classic/compare/v0.1.1...v0.2.0
[0.2.1]: https://github.com/raulcorreia7/bof3-classic/compare/v0.2.0...v0.2.1
[0.2.2]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.2.2
[0.3.0]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.3.0
[0.3.1]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.3.1
[0.3.2]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.3.2
[0.4.0]: https://github.com/raulcorreia7/bof3-classic/compare/v0.3.2...v0.4.0
[0.4.1]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.0...v0.4.1
[0.4.2]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.1...v0.4.2
[0.4.3]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.2...v0.4.3
[0.4.4]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.3...v0.4.4
[0.4.5]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4...v0.4.5
[0.4.6]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.5...v0.4.6
[0.4.7]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.6...v0.4.7
[0.4.8]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.7...v0.4.8
[0.4.9]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.8...v0.4.9
[0.4.10]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.9...v0.4.10
[0.4.11]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.10...v0.4.11
[0.4.12]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.11...v0.4.12
[0.4.13]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.12...v0.4.13
[0.4.14]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.13...v0.4.14
[0.4.15]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.14...v0.4.15
[0.4.17]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.15...v0.4.17
[0.4.18]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.17...v0.4.18
[0.4.20]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.18...v0.4.20
[0.5.0]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.20...v0.5.0
[0.5.2]: https://github.com/raulcorreia7/bof3-classic/compare/v0.5.0...v0.5.2
[unreleased]: https://github.com/raulcorreia7/bof3-classic/compare/v0.5.2...HEAD
