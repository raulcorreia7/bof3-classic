# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/), and this project
adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.4.4-rc.9] - 2026-12-23

### Added

- Added native standalone `.iso`, `.img`, and `.bfs` disc image support alongside `.cue`, `.bin`,
  and extracted folders (`#59`).
- Added the `linux-dev` CMake preset (`-Og -g1 -fno-omit-frame-pointer`), optional
  `BOF3_SPLIT_DWARF` (`-gsplit-dwarf`, `-gz=zstd`, `-Wl,--gdb-index`), `sccache` fallback when
  `ccache` is unavailable, `CCACHE_SLOPPINESS` propagation with PCH, and default Ninja `link` job
  pooling (`#56`).

### Changed

- Replaced the Android Java disc manager and programmatic theme builders with a library-backed C++23
  disc core (`ZLIB::ZLIB` streaming ZIP extraction with zip-slip, symlink, entry, and size guards),
  C11 ABI, thin JNI bridge, and declarative Material XML layouts compiled via `aapt2 link --java`
  (`#59`).
- Upgraded the Android launcher to be Vulkan-first with the HD splash emblem header, edition and
  status pills, native ripple and gold focus-ring buttons, accessible touch targets and typography,
  and universal SAF disc import (`#57`).
- Migrated PSYQ function-like and integer constant macros to portable `PSYQ_INLINE` functions and
  grouped `enum` constants, and ported `src/console/spu/libsnd.c` to C++23
  `src/console/spu/libsnd.cpp` with unchanged `extern "C"` ABI exports (`#55`).

### Removed

- Opted out of optional Vulkan 1.0 features (clip distance, depth clamping, indirect draw first
  instance, and anisotropy) for mobile GPU compatibility, enabled depth clipping on graphics
  pipelines, and removed the OpenGL ES fallback path and `glEsVersion` manifest requirement (`#57`,
  `#58`).

## [0.4.4-rc.8] - 2026-12-22

### Added

- Added the HD Steam artwork parity suite under `steam/`, including `library-logo-1280x720.png`,
  `icon-{16..1024}.png`, `app-icon-184x184.jpg`, multi-size `bof3.ico`, 11-chunk PNG `bof3.icns`,
  text-free `library-hero-3840x1240.png` and `capsule-keyart-*` PNGs, and logo-composited capsules
  and library capsule (`#53`).
- Added the HD Android artwork parity suite under `android/res/`, including raster mipmaps
  (`ic_launcher` and `ic_launcher_round` across `mdpi` to `xxxhdpi`), safe-zone-padded adaptive
  `ic_launcher_fg_art.png` with radial fade, Android 13+ monochrome vector layer,
  `drawable-xhdpi/tv_banner.png` (320x180), and `drawable-xxxhdpi/splash_emblem.png` (512x512),
  wired into `AndroidManifest.xml`, `splash_screen.xml`, and the adaptive icon (`#53`).

## [0.4.4-rc.7] - 2026-12-22

### Added

- Added an Android 12+ splash screen (`android/res/values-v31/styles.xml`), pre-API-31 launch
  drawable (`android/res/drawable/splash_screen.xml`), and adaptive launcher icon (`#51`).
- Overhauled the Android launcher with a dark theme (`LauncherTheme.java`), SAF disc source
  (`SafDiscSource.java`) with 1-level folder scanning and multi-file CUE/BIN picking, GPU capability
  badge, and persistent renderer picker (`#51`).
- Added multi-renderer support on Android with Vulkan marked optional, OpenGL ES 3.0 feature
  declaration, and the `--renderer=auto|vulkan|opengles|software` fallback chain (`#51`).

### Fixed

- Matched unversioned Android APK filenames in the release publish workflow job (`#50`).

## [0.4.4-rc.6] - 2026-12-22

### Fixed

- Suppressed Windows modal error dialogs via `SetThreadErrorMode` around `SDL_LoadObject` in
  `src/platform/window/shared_library.cpp`, preventing `classic_game_module_test` from hanging on
  corrupt module fixtures under native Windows MSVC.
- Added `--timeout 120` to CI `ctest` invocations in `.github/workflows/classic.yml`.

## [0.4.4-rc.5] - 2026-12-22

### Fixed

- Updated `third_party/bof3-decomp` to `17fcfbf3` (`#4057`) so `source_stem` and `native.py`
  normalize paths with POSIX separators on Windows, keeping generated wrapper units beside
  `prefix.h` under MSVC builds.
- Built all test targets before running `ctest` in the Windows MSVC workflow jobs
  (`windows-x64-msvc-wine` and `windows-x64-msvc`).

## [0.4.4-rc.4] - 2026-12-22

### Fixed

- Removed four unused `constexpr` constants in `src/console/memcard.cpp` to clear Clang
  `-Werror,-Wunused-const-variable` failures on macOS arm64.
- Rewrote `if !consteval` branches in `src/base/endian.h` as `if consteval { ... } else { ... }` to
  clear MSVC `C4702` unreachable-code errors under `/W4 /WX`.

## [0.4.4-rc.3] - 2026-12-22

### Fixed

- Fixed Windows `windows-msvc-wine` native MSVC builds by updating `bof3_formats` to `6c4710ae` and
  enforcing MSVC-compatible compile options on `formats_memcard`.

## [0.4.4-rc.2] - 2026-12-22

### Fixed

- Fixed Windows `windows-msvc-wine` native fallback CI by installing `PyYAML` in a virtual
  environment and passing `Python3_EXECUTABLE` to CMake.
- Fixed Windows `windows-x86` CI by installing 64-bit host `glslang`, `python`, and `python-yaml`
  MSYS2 packages while keeping the `mingw-w64-i686` compiler toolchain.

## [0.4.4-rc.1] - 2026-12-22

### Added

- Added Windows x86 and Android release targets with stripped symbols.
- Added cross-OS `Makefile` defaults, `doctor.cmake`, PR template, and aligned `ANDROID_BUILD_DIR`
  with the `android-arm64` CMake preset.

### Changed

- Updated `third_party/bof3-decomp` through `6861fe43` (`#4055`).
- Retired the moving `nightly` tag and scheduled nightly release. Release builds run from version
  tags and keep `SHA256SUMS.txt` as the canonical checksum manifest.
- Release notes now come from the matching Keep a Changelog section, and the release workflow
  validates the tag base version against `CMakeLists.txt` (supporting prerelease suffixes such as
  `-rc.1`) and checks the matching changelog entry before staging a draft release.
- Migrated the first-party license to `MITNC-1.0`.
- Switched CI and release workflows to GARM-native `runs-on` fallbacks.

### Fixed

- Removed the unused `libcard` compatibility header.

## [0.4.3] - 2026-12-20

### Fixed

- Keep GCC array-bounds diagnostics as warnings for decompiled native overlay code in Release
  builds, where the original game copies past a five-byte name row.

## [0.4.2] - 2026-12-20

### Fixed

- Run the macOS host check with Bash on Windows, before MSYS2 is initialized, so hosted Windows
  runners package Classic successfully.

## [0.4.1] - 2026-12-20

### Changed

- Release builds fall back to GitHub-hosted Linux x64/arm64, macOS x64/arm64 and Windows x64 runners
  when the self-hosted runner variables are unset, so version releases package every desktop target.

## [0.4.0] - 2026-12-20

### Added

- Added an Android build and launcher: on first launch, choose the folder containing the US Redump
  CUE and both BIN tracks; the app verifies and copies the disc into its private storage, then
  starts *Breath of Fire III* fullscreen. The launcher passes the imported disc as the game's
  positional argument, so later launches go straight into the game.
- Added Android build support behind `BOF3_ANDROID_APP`, the `android-arm64` CMake preset,
  `make android` / `make android-test`, and `android/build.py` to package a Classic SDL3 Activity
  APK. Host tests cover SDK/NDK discovery, manifest/activity wiring, and disc import. For Android,
  Classic is built as a shared library against shared SDL3, stores its files in app internal
  storage, and carries Bionic/PsyQ compatibility shims; imported disc tracks are verified against
  the pinned disc manifest.
- Added a Breath of Fire III Classic video to the README.

### Changed

- Updated `third_party/bof3-decomp` to `9eb1758e64` (including the area 099 callback-table fix,
  battle panel task-stride fix, and header/alias/bounds refactors).
- Moved the desktop workflow to self-hosted runners selected through `SELF_HOSTED_*_RUNNER`
  repository variables, with a target plan job, a `windows-x64-msvc-wine` verification job, visible
  notices for unconfigured runners, and `publish` gated on every variable and job; documented the
  runner policy and macOS cross-compile limit in `docs/ci.md`. macOS targets still require a Darwin
  host and skip native build/verification when scheduled on the Linux osxcross runner.
- Parallelized `make format` across available cores with `xargs -P` and removed the two-worker cap
  on `make lint`.
- Trimmed redundant tests: removed duplicate `--version`/`--build-info`/`--help` subprocess tests
  and bit-exact static assertions already covered elsewhere.

### Fixed

- Fixed a crash at the Mt. Boumore elevator in area 099 by restoring the area 099 refresh-camera
  callback to its function table, and advanced battle panel views by the panel task stride.

## [0.3.2] - 2026-12-18

### Fixed

- Fixed Linux x64 packaging verification when `readelf --notes` returns non-zero for FDO metadata
  while the GNU ISA property is still readable.

## [0.3.1] - 2026-12-18

### Added

- `--version` now prints the short Git commit and build type, and `--build-info` prints the full
  commit hash, compiler and build target. Pass `-DBOF3_BUILD_COMMIT=<sha>` when building without Git
  metadata.

### Fixed

- Fixed Clang builds of the audio resampler and kept the shared-module test working with stripped
  Release binaries.

## [0.3.0] - 2026-12-18

### Added

- Added `fast_forward_audio` (`time_stretch`, `pitch_shift`, or `mute`) to choose how accelerated
  title-loading audio is handled.
- Added CMake presets, the unified `build/<preset>/bin` layout, release packaging settings, Steam
  store assets and opt-in `BOF3_TRACE` timing/audio tracing.

### Fixed

- Fixed audio distortion and timing instability during normal play and speed changes with
  band-limited resampling, slow drift correction, anti-aliased acceleration audio, click-free mode
  changes and steadier frame pacing.

## [0.2.2] - 2026-12-17

### Changed

- Pinned `third_party/bof3-decomp` to `main` `a5fda750da` (v0.2.2); reverted the multi-renderer
  (bgfx/Vulkan) selection and the VEMI EMI sync from `bof3-decomp` (#24).
- Hardened MinGW builds: static whole-archive winpthread via `target_link_options`, exported runtime
  archives excluded from the export surface, libstdc++ linked before winpthread inside `-Bstatic`,
  lld skipped under GCC LTO, pre-installed MSYS2 reused on self-hosted Windows, IPO/LTO disabled on
  MinGW, `_SsFCALL` exported on macOS, and Mach-O leading underscores accepted in the nm symbol
  check.
- Audio DRC/underrun hardening, callback-level DRC step freeze and period reservation, tile-exact
  GPU dirty tracking and endian fast-paths.
- Linked the vendored SDL3 into `classic_test`, whose gamepad teardown test calls the SDL3 API.

### Fixed

- Fixed gamepad teardown: the pad pool initialized by the gamepad subsystem is now quit on shutdown
  instead of leaking (#26).
- Balanced audio initialization, detached the disc on teardown and avoided MinGW type-limit
  regressions (#25).

## [0.2.1] - 2026-12-15

### Changed

- Dogfoods Breath of Fire III Decomp PR #3811 (`2265ed9946`): 60-file native playability, overlay,
  and 64-bit LP64 correctness pass across battle effects (Fire Breath, Bone Dance, Identify,
  Cyclone, Quake, party effects), Fairy Village and Fairy Casino, 15+ area overlays (including Tidal
  Caves, Steel Beach, and Main Hall lifts), `sys_scratchpad`, and new-game character initialization.
- Ships portable hardened Linux x64 (glibc \<= 2.31 baseline, `--exclude-libs,ALL`,
  `-z,noexecstack`), Windows x64, and Windows x86 MSVC static runtime builds.
- Pinned `third_party/bof3-decomp` to `bof3-decomp` `main` `2265ed9946` (v0.2.1).

## [0.2.0] - 2026-12-15

### Added

- Added startup-dispatched SIMD software rendering (AVX-512BW/AVX2/SSE4.1/SSE2/NEON/Scalar) and
  Vulkan renderer optimizations for up to 3.4x faster low-end performance, plus VSync pacing and
  Gamescope/SteamOS fixes.
- Added 32-bit Windows x86 MSVC support alongside Linux x64 and Windows x64.
- Added Windows MSVC and `msvc-wine` CMake presets (`CMakePresets.json`), CMake 3.28 minimum
  support, MIT `LICENSE`, refreshed `NOTICE` / `NOTICE-game`, and offline builds from pinned
  submodules plus vendored minicoro.

### Changed

- Classic stays 1:1 faithful to the original PlayStation release with no mod loader; use Enhanced
  0.2.0 for Luau/native mods and optional QoL features.
- Classic now loads the retail game code as a separate shared module (`game.so`, `game.dylib` or
  `game.dll`) beside the host binary, built from pinned `bof3-decomp` `main` (`e6d16bc5f3`).
- Reorganized the source tree by console device, platform backend, and runtime (`src/base`,
  `src/console`, `src/platform`, `src/runtime`, `src/api`, `src/game`, `src/app/classic`) with
  134/134 path parity with Enhanced and removed `psyq_module_exports.c`.
- Ships verified Linux x64 (glibc 2.31 baseline) and Windows x64 (MSVC static runtime) builds; keep
  `game.so` / `game.dll` beside `bof3-classic`.

### Fixed

- Fixed 11 native battle magic/effect crashes and hangs (`battle/15`, `battle/03`, Remedy,
  Combustion, War Shout, Bone Dart, Kaiser Breath, Shadow Breath, Aura Breath, Angel Tower) and the
  64-bit Cyclone/Flying Kick homing softlock (`BattleRange::range_x`).
- Fixed SPU memory read/write multi-wrap handling for long transfers.
- Fixed crashes when casting Death and Sudden Death by declaring their full retail orbit buffers.
- Fixed a 13-byte global buffer overflow during Dragon Gene transformations (`battle/15`).
- Fixed six 64-bit native crash and state-corruption bugs in Super Combo, Pilfer, Zublo, arena boss
  battles, Beyd's training, and exiting the fishing shop.
- Fixed garbled Abilities menu help text (Sort, Note, Gene) and out-of-bounds table reads in fishing
  (`area030`), fairy village (`commu01`), and scenario (`scena03`, `scena04`) overlays.
- Fixed area setup in areas whose setup data continues past its first array (areas 003, 015, 026,
  037, 045, 050 and 094).
- Fixed music looping (sequence controllers 64, 98 and 99) and SPU sound bank DMA tail uploads.
- Fixed memory card writes so an incomplete or failed write fails cleanly and leaves the existing
  card intact.
- Controllers connected during play now open one per frame without stalling even if an open fails.

## [0.1.1] - 2026-12-13

### Changed

- Re-release with the Breath of Fire III decompilation pinned to `2d653ef`, superseding the 0.1.0
  tag's `2e01a27` pin (writable native encounter rates). No other changes.

## [0.1.0] - 2026-12-13

### Changed

- First stable release. Bumped pinned dependencies: Breath of Fire III decompilation to `2d653ef`
  (14 commits past the RC2 pin, including the `platform/` SDK header layout and writable native
  encounter rates), SDL3 to 3.4.22 and minicoro to `02dad0f`. PsyZ stays at `00fb42e`, its newest
  revision. The binary now reports version `0.1.0` instead of `0.1.0-rc.2`.
- Inherits the RC2 changes below.

## [0.1.0-rc.2] - 2026-12-13

### Changed

- The loading pause after the logo is shorter. Set `BOF3_RETAIL_TITLE_TIMING=1` to keep the original
  loading pace. The movie and title animation play at normal speed.
- Classic now tries Vulkan first and falls back to CPU rendering through SDL if Vulkan cannot start.
  Set `BOF3_RENDERER=software` to skip the Vulkan check.

### Fixed

- Fixed a crash when the save diary fills all 64 bytes of the card title. The Linux check covered
  creating a second slot, restarting, loading and overwriting it on software and Vulkan renderers.
- Fixed a crash when the Windows logger shut down after the renderer.
- The experimental software renderer draws the game and plays the opening video. Shading and timing
  can differ from a console. Older CPUs may struggle to keep up.
- Both renderers reached the new-game name screen on Linux x64. The Windows x64 build reached the
  title screen with software rendering under Wine. A full playthrough and tests on older physical
  hardware remain outstanding.

## [0.1.0-rc.1] - 2026-12-13

### Added

- Classic builds from a standalone C++23 source tree with pinned public dependencies.
- The desktop launcher accepts a US CUE, a raw Mode 2 data track or an extracted disc folder.
- The Linux and Windows x64 builds use standard controls, a 4:3 view and native memory cards.
- The current video backend needs Vulkan. Timing, sound and video can differ from a console. The
  opening has been tested. Full campaign coverage is still in progress.

[0.1.0]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.0
[0.1.0-rc.1]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.0-rc.1
[0.1.0-rc.2]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.0-rc.2
[0.1.1]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.1.1
[0.2.0]: https://github.com/raulcorreia7/bof3-classic/compare/v0.1.1...v0.2.0
[0.2.1]: https://github.com/raulcorreia7/bof3-classic/compare/v0.2.0...v0.2.1
[0.2.2]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.2.2
[0.3.0]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.3.0
[0.3.1]: https://github.com/raulcorreia7/bof3-classic/releases/tag/v0.3.1
[0.3.2]: https://github.com/raulcorreia7/bof3-classic/compare/v0.2.1...v0.3.2
[0.4.0]: https://github.com/raulcorreia7/bof3-classic/compare/v0.3.2...v0.4.0
[0.4.1]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.0...v0.4.1
[0.4.2]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.1...v0.4.2
[0.4.3]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.2...v0.4.3
[0.4.4-rc.1]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.3...v0.4.4-rc.1
[0.4.4-rc.2]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.1...v0.4.4-rc.2
[0.4.4-rc.3]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.2...v0.4.4-rc.3
[0.4.4-rc.4]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.3...v0.4.4-rc.4
[0.4.4-rc.5]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.4...v0.4.4-rc.5
[0.4.4-rc.6]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.5...v0.4.4-rc.6
[0.4.4-rc.7]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.6...v0.4.4-rc.7
[0.4.4-rc.8]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.7...v0.4.4-rc.8
[0.4.4-rc.9]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.8...v0.4.4-rc.9
[unreleased]: https://github.com/raulcorreia7/bof3-classic/compare/v0.4.4-rc.9...HEAD
