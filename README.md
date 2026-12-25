# Breath of Fire III Classic

**BOF3 projects:**
[Decompilation](https://github.com/raulcorreia7/bof3-decomp) ·
[Classic](https://github.com/raulcorreia7/bof3-classic) ·
[Enhanced](https://github.com/raulcorreia7/bof3-enhanced) ·
[Downloads](https://github.com/raulcorreia7/bof3-downloads) ·
[Tools](https://github.com/raulcorreia7/bof3-tools) ·
[Player](https://github.com/raulcorreia7/bof3-player) ·
[Mod packs](https://github.com/raulcorreia7/bof3-modpacks) ·
[Mod releases](https://github.com/raulcorreia7/bof3-mods) ·
[Wiki](https://github.com/raulcorreia7/bof3-wiki) ·
[Status](https://github.com/raulcorreia7/bof3-status)

A native port of the US PlayStation release (`SLUS-00422`) that keeps the original look, sound, and
rules. Built for players who want the classic game without a mod loader, and for developers
maintaining the port.

Fan project, not affiliated with or endorsed by Capcom. *Breath of Fire* is a Capcom trademark. No
game data is included: the source and installation contain no disc image, music, movies or extracted
game files. Bring your own disc.

[Latest release](https://github.com/raulcorreia7/bof3-classic/releases/latest) ·
[Quick Start](#quick-start) · [Renderer](#choose-a-renderer) ·
[Settings and saves](#settings-and-saves) · [Requirements](#requirements) ·
[Developers](#developers)

## Quick Start

1. Download the archive or APK for your platform (`linux-x64`, `windows-x64`, `macos-arm64`, or
   Android `arm64-v8a`) from the
   [latest release](https://github.com/raulcorreia7/bof3-classic/releases/latest) and extract it.
2. Prepare your own US PlayStation disc (`SLUS-00422`): keep the `.cue` file and all `.bin` tracks
   together, or use an extracted disc folder containing `SYSTEM.CNF` and `SLUS_004.22`.
3. Launch Classic with your disc path:

```sh
./bof3-classic "/path/to/Breath of Fire III (USA).cue"
```

On Windows run `bof3-classic.exe`. No mod loader or scripting is included; mods run in
[Enhanced](https://github.com/raulcorreia7/bof3-enhanced/releases/latest).

## Video

[![Breath of Fire 3 - Classic video thumbnail](docs/assets/youtube-classic.jpg)](https://www.youtube.com/watch?v=rrq7uiPPyJs)

Watch [Breath of Fire 3 - Classic](https://www.youtube.com/watch?v=rrq7uiPPyJs) on YouTube: a native
PC port of *Breath of Fire III* built from the matching PlayStation decompilation, keeping the
console look and rules. (Thumbnail from the YouTube video, retrieved 2026-12-19.)

## Gamers

### Controls and input

Classic also accepts a raw MODE2/2352 data track (`Track 1.bin`). A folder that only has `BIN`
files won't work.

Use a gamepad or the keyboard. Arrow keys move. Z, X, A and S correspond to Cross, Circle, Square
and Triangle. Q and W are L1 and R1. The 1 and 2 keys are L2 and R2. Enter starts, Backspace
selects, F11 or Alt+Enter toggles fullscreen, and Escape quits.

Classic uses the console display aspect, nearest sampling, and the standard digital pad. Timing,
video, and sound can still differ from a PlayStation console. Back up any existing memory cards
before using them. A full playthrough hasn't been verified yet.

### Choose a renderer

Classic tries Vulkan first. If Vulkan cannot start, Classic falls back to OpenGL ES on Android and
web builds, then to CPU software rendering through SDL. The experimental software renderer can
differ in shading and timing and may run slowly on older CPUs.

Set `BOF3_RENDERER` before launch to choose a renderer. Use `software` to skip Vulkan, `opengles`
on Android or web builds, `vulkan` to require Vulkan, or `auto` for the default behavior.

On Linux or macOS, set the variable for one launch.

```sh
BOF3_RENDERER=software ./bof3-classic "/path/to/Breath of Fire III (USA).cue"
```

On Windows, set it for the current PowerShell session.

```powershell
$env:BOF3_RENDERER = "software"
.\bof3-classic.exe "D:\Games\Breath of Fire III (USA).cue"
```

### Settings and saves

Classic shortens the disc-loading waits before the opening sequence. Set
`BOF3_RETAIL_TITLE_TIMING=1` before launch to keep the original loading pace.

With no disc argument, Classic checks `BOF3_DISC`, the configured disc, the executable directory and
the current directory in order. A directory can contain a single CUE. An explicit path takes
precedence and must be valid.

Put an optional `classic.cfg` beside the executable for a portable setup. Otherwise Classic reads
from the SDL user preferences folder (`bof3-port`), and falls back to an older `chocolate.cfg` there
if `classic.cfg` isn't present.

```ini
disc = "/path/to/Breath of Fire III (USA).cue"
fullscreen = false
card1 = card1.mcr
card2 = card2.mcr
fast_forward_audio = time_stretch  # time_stretch, pitch_shift or mute
```

The two 128 KiB cards live in `saves/` under the configuration directory by default. Set
`BOF3_SAVE_DIR` to choose another folder. Relative card paths use that folder. Run
`bof3-classic --help` to see the available command-line options. `bof3-classic --version` prints the
version, short Git commit and build type; `bof3-classic --build-info` adds the full commit hash,
compiler and build target.

## Requirements

To play, you need a US disc (`SLUS-00422`) and a release for `linux-x64`, `windows-x64`, `macos-arm64`, or
Android `arm64-v8a`. Linux ARM64 and macOS x64 are not published. Vulkan is optional: Classic falls
back to OpenGL ES on Android and web builds, or to software rendering. The portable `linux-x64`
archive targets x86-64 baseline with glibc 2.39 and runs on Steam Deck (SteamOS 3.8+, desktop or
Game Mode via Add a Non-Steam Game).

To build, you need a C++23 toolchain, CMake 3.28+, Ninja and Python 3.12+ with PyYAML;
`glslangValidator` is optional and rebuilds the GLSL shaders. CI checks run on Ubuntu 26.04 with
GCC 15 and Android SDK 36 (`build-tools;36.0.0`, `ndk;30.0.16248370`), while the portable
`linux-x64` release archive builds on Ubuntu 24.04 with GCC 14 for glibc 2.39 compatibility.
[Building Classic](https://github.com/raulcorreia7/bof3-classic/blob/main/docs/building.md#requirements)
lists the full set per platform.

## Developers

Set `BOF3_TRACE=/path/to/trace.tsv` to write an opt-in main-thread timing/audio TSV trace when
diagnosing pacing or sound issues.

Classic builds with CMake and Ninja presets. `PRESET` defaults to your host (`linux-x64`,
`macos-arm64`, or `windows-x64-mingw` on Windows shells). Generated decomp C files are cached
directly through `BOF3_DECOMP_NATIVE_CACHE` (defaulting to `build/.cache/native-emit`).

```sh
make setup
make doctor
make debug
make release
make test
make check
```

To target a specific CPU architecture on GCC or Clang, pass `CPU_ARCH` (`portable`, `x86-64-v2`,
`x86-64-v3`, `steamdeck`, or `native`). Release presets are provided for Steam Deck and native
builds:

```sh
cmake --preset linux-x64-steamdeck
cmake --build --preset linux-x64-steamdeck --target bof3-classic bof3_game_module --parallel
```

Substitute `linux-x64-native` for `-march=native -mtune=native`, or `linux-x64-release` for the
portable baseline build. On Windows with MSVC (without `make`), use the MSVC preset directly:

```sh
cmake --preset windows-x64-msvc
cmake --build --preset windows-x64-msvc --target bof3-classic bof3_game_module --parallel
ctest --preset windows-x64-msvc --output-on-failure
```

To use CMake directly on Linux, substitute `linux-x64` (or `macos-arm64` on Apple Silicon).

[CI runners](docs/ci.md) describes the self-hosted runner policy, gated profiles and macOS
cross-compile limit.

[Building Classic](https://github.com/raulcorreia7/bof3-classic/blob/main/docs/building.md) covers
installing, offline builds and pinned dependency checkouts. The [changelog](CHANGELOG.md) lists each
release.

## Source, credits and license

Classic is based on the native port by the bof3-decomp-port contributors (revision `0e4e2c7`). This
edition has its own build, launcher, configuration reader and disc selection. It builds the standard
game code and the desktop runtime.

Classic's original code uses the [MITNC-1.0 license](LICENSE). Breath of Fire III belongs to Capcom.
See [NOTICE](NOTICE) for engine credits and dependency licenses and [NOTICE-game](NOTICE-game) for
the separately loaded game module.

[Contributor workflow and engineering rules](CONTRIBUTING.md) · [Agent guide](AGENTS.md)

## Provenance

This project and the underlying [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp)
decompilation started over from a clean slate and contain no code from `loopyd`. Earlier work by
`loopyd` prior to that restart was limited in scope, consisting mainly of an EMI extractor
(`emi-ex`) alongside early code that required continuous cleanup and removal rather than being
carried forward.

Separately, [loopyd/bof3-decompilation](https://github.com/loopyd/bof3-decompilation) is an
unauthorized external project published from a snapshot of private `rebof3-simple` work (its
earliest 324 commits from April to July 2026 are authored by `raulcorreia7`) without permission. A
pull request to remove that private infrastructure
([loopyd/bof3-decompilation#2](https://github.com/loopyd/bof3-decompilation/pull/2)) was closed
without being merged. That repository is unaffiliated with this project.
