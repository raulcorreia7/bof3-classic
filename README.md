# Breath of Fire III Classic

**BOF3 projects:** [Workspace](https://github.com/raulcorreia7/bof3) ·
[Decompilation](https://github.com/raulcorreia7/bof3-decomp) ·
[Classic](https://github.com/raulcorreia7/bof3-classic) ·
[Enhanced](https://github.com/raulcorreia7/bof3-enhanced) ·
[Downloads](https://github.com/raulcorreia7/bof3-downloads)
[Tools](https://github.com/raulcorreia7/bof3-tools) ·
[Player](https://github.com/raulcorreia7/bof3-player) ·
[Studio](https://github.com/raulcorreia7/bof3-studio) ·
[Mod packs](https://github.com/raulcorreia7/bof3-modpacks) ·
[Mod releases](https://github.com/raulcorreia7/bof3-mods) ·
[OpenBOF](https://github.com/raulcorreia7/openbof3) ·
[Wiki](https://github.com/raulcorreia7/bof3-wiki) ·
[Status](https://github.com/raulcorreia7/bof3-status) ·
[Remaster toolkit](https://github.com/raulcorreia7/bof3/tree/main/remaster-assets)

A native desktop port of the US PlayStation release (`SLUS-00422`) that keeps the console look and
rules. It is for players who want the original game on a PC and for developers who work on the port.

Fan project, not affiliated with or endorsed by Capcom. *Breath of Fire* is a Capcom trademark. No
game data is included: the source and installation contain no disc image, music, movies or extracted
game files. Bring your own disc.

[Downloads](https://github.com/raulcorreia7/bof3-downloads/releases) · [Play](#play) ·
[Renderer](#choose-a-renderer) · [Settings and saves](#settings-and-saves) ·
[Requirements](#requirements) · [Developers](#developers)

## Video

[![Breath of Fire 3 - Classic video thumbnail](docs/assets/youtube-classic.jpg)](https://www.youtube.com/watch?v=rrq7uiPPyJs)

Watch [Breath of Fire 3 - Classic](https://www.youtube.com/watch?v=rrq7uiPPyJs) on YouTube: a native
PC port of *Breath of Fire III* built from the matching PlayStation decompilation, keeping the
console look and rules. (Thumbnail from the YouTube video, retrieved 2026-12-19.)

## Gamers

Classic has no mod loader or scripting. Mods run in
[Enhanced](https://github.com/raulcorreia7/bof3-downloads/releases).

### Play

Download the Classic archive for your system from the
[releases](https://github.com/raulcorreia7/bof3-downloads/releases) and extract it. Keep the CUE
file and its BIN tracks together. Pass the CUE path to the executable.

```sh
./bof3-classic "/path/to/Breath of Fire III (USA).cue"
```

On Windows use `bof3-classic.exe`. Classic also accepts the raw MODE2/2352 data track
(`Track 1.bin`) or a complete extracted disc directory containing `SYSTEM.CNF` and `SLUS_004.22`. A
partial directory containing only `BIN` is insufficient.

Use a gamepad or the keyboard. Arrow keys move. Z, X, A and S correspond to Cross, Circle, Square
and Triangle. Q and W are L1 and R1. The 1 and 2 keys are L2 and R2. Enter starts, Backspace
selects, F11 or Alt+Enter toggles fullscreen, and Escape quits.

Classic uses the console display aspect, nearest sampling and the standard digital pad. This preview
can differ from a console in timing, video and sound. Keep backups of existing memory cards. A full
playthrough has yet to be verified.

### Choose a renderer

Classic tries Vulkan first. If Vulkan cannot start, Classic draws the game on the CPU and displays
it through SDL. This experimental software renderer can differ in shading and timing and may run
slowly on older CPUs.

Set `BOF3_RENDERER` before launch to choose a renderer. Use `software` to skip Vulkan, `vulkan` to
require it or `auto` for the default behavior.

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

Put an optional `classic.cfg` beside the executable for portable storage. Otherwise Classic looks in
the SDL user preferences directory for `bof3-port`. It also accepts the older `chocolate.cfg` if
`classic.cfg` is absent in that directory.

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

To play, you need your US disc and a release for Linux (x64 or arm64), macOS (x64 or arm64) or
Windows x64. Vulkan is optional: Classic falls back to software rendering. The Linux x64 archive
runs on Steam Deck (SteamOS 3.8+, desktop or Game Mode via Add a Non-Steam Game).

To build, you need a C++23 toolchain, CMake 3.28+, Ninja and Python 3.12+ with PyYAML;
`glslangValidator` is optional and rebuilds the GLSL shaders. The tree is tested with GCC
16.2.1/Clang 23.1.7 locally, GCC 15.3/Clang 22.1 on Ubuntu 26.10, and GCC 14 on the Ubuntu 24.04
release baseline; Linux release archives keep glibc 2.39 for SteamOS.
[Building Classic](https://github.com/raulcorreia7/bof3-classic/blob/main/docs/building.md#requirements)
lists the full set per platform.

## Developers

Set `BOF3_TRACE=/path/to/trace.tsv` to write an opt-in main-thread timing/audio TSV trace when
diagnosing pacing or sound issues.

Classic builds with CMake and Ninja presets. Fetch the pinned submodules once, then build
`build/<preset>/bin/bof3-classic` with `make debug` (or `make release`) and run the media-free tests
with `make test`. `make check` runs the full format, build, header, lint and test gate:

```sh
git submodule update --init
make debug      # Debug preset into build/linux-x64/bin/bof3-classic
make release    # Release preset into build/linux-x64-release/bin/bof3-classic
make test
make check
```

Or configure and build with a CMake preset directly:

```sh
cmake --preset linux-x64
cmake --build --preset linux-x64 --target bof3-classic bof3_game_module --parallel
ctest --preset linux-x64 --output-on-failure
```

[CI runners](docs/ci.md) describes the self-hosted runner policy, gated profiles and macOS
cross-compile limit.

[Building Classic](https://github.com/raulcorreia7/bof3-classic/blob/main/docs/building.md) covers
installing, offline builds and pinned dependency checkouts. The [changelog](CHANGELOG.md) lists each
release.

## Source, credits and license

Classic is based on the native port by the bof3-decomp-port contributors (revision `0e4e2c7`). This
edition has its own build, launcher, configuration reader and disc selection. It builds the standard
game code and the desktop runtime.

Classic’s original code uses the [MITNC-1.0 license](LICENSE). Breath of Fire III belongs to Capcom.
See [NOTICE](NOTICE) for engine credits and dependency licenses and [NOTICE-game](NOTICE-game) for
the separately loaded game module.

[Contributor workflow and engineering rules](CONTRIBUTING.md) · [Agent guide](AGENTS.md)
