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
rules. No mod loader or scripting is included; mods run in
[Enhanced](https://github.com/raulcorreia7/bof3-enhanced/releases/latest).

Fan project, not affiliated with or endorsed by Capcom. *Breath of Fire* is a Capcom trademark. No
game data is included: the source and downloads contain no disc image, music, movies, or extracted
game files. Bring your own disc.

[Latest release](https://github.com/raulcorreia7/bof3-classic/releases/latest) ·
[Quick start](#quick-start) · [Controls](#controls) · [Graphics](#graphics) ·
[Options](#options-and-classiccfg) · [Saves](#saves) · [Developers](#developers) ·
[Previews](https://raulcorreia7.github.io/bof3-previews/)

[![Breath of Fire III Classic gameplay preview](docs/assets/youtube-classic.webp)](https://www.youtube.com/watch?v=rrq7uiPPyJs)

## Quick start

1. Download and extract the release archive for Windows, Linux, or macOS, or install the APK on
   Android, from the
   [latest release](https://github.com/raulcorreia7/bof3-classic/releases/latest).
2. Prepare your own US PlayStation disc (`SLUS-00422`): keep the `.cue` file and all `.bin` tracks
   together, or use an extracted disc folder containing `SYSTEM.CNF` and `SLUS_004.22`. A single raw
   `MODE2/2352` data track (`.bin`) also works, but a folder with only loose `.bin` files does not.
3. **On Windows:** Double-click `bof3-classic.exe` and pick your `.cue` file when asked. You can
   also drag and drop your `.cue` file onto `bof3-classic.exe`, or put your disc files in the same
   folder as the executable (or inside a `disc` subfolder).
4. **On Linux or macOS:** Run:

```sh
./bof3-classic "/path/to/Breath of Fire III (USA).cue"
```

You can also double-click the executable or place your disc files in the same folder (or a `disc`
subfolder) so Classic finds them automatically.

## Video and previews

Watch [Breath of Fire 3 - Classic](https://www.youtube.com/watch?v=rrq7uiPPyJs) on YouTube. Browse
more captures in [bof3-previews](https://raulcorreia7.github.io/bof3-previews/).

## Controls

Plug in any standard gamepad and play right away, or use the keyboard. On phones and tablets, touch
zones map to the PlayStation pad when no gamepad is connected.

| PlayStation                 | Modern keyboard            | Classic keyboard | Gamepad             |
| --------------------------- | -------------------------- | ---------------- | ------------------- |
| D-pad                       | WASD or arrows             | Arrows           | D-pad or left stick |
| Cross (confirm)             | Enter, Space, Z            | Z                | South               |
| Circle (run)                | Either Shift, X            | X                | East                |
| Square (camp)               | I, C                       | A                | West                |
| Triangle (action or cancel) | F, Backspace, V            | S                | North               |
| L1 / R1                     | Q / E or PageUp / PageDown | Q / W            | Bumpers             |
| L2 / R2                     | 1 / 2 or [ / ]             | 1 / 2            | Triggers            |
| L3 / R3                     | 3 / 4                      | 3 / 4            | Stick clicks        |
| Start                       | T, P, keypad Enter         | Enter            | Start               |
| Select                      | M, backslash               | Backspace        | Back                |

Use `--classic-keys` for one session or set `keymap = classic` in `classic.cfg`.
The default is `keymap = modern`. Set `confirm_cancel_swap = true` to exchange Cross
and Triangle on keyboard, gamepad and touch. The default is `false`.

Press `F11` or `Alt+Enter` to toggle fullscreen. Quit with `Ctrl+Q` or `Alt+F4`.
Escape leaves the game running.

Classic uses the original console aspect ratio, nearest-neighbor scaling, and a standard digital
pad. Timing, video, and sound can still differ from a PlayStation console. Back up existing memory
cards before using them. A full playthrough is not verified yet.

## Graphics

Classic supports four graphics modes on all platforms: `auto`, `vulkan`, `opengles`, and `software`.

- `auto` (default): tries Vulkan first, then OpenGL ES, then CPU software rendering.
- `vulkan`: requires Vulkan and exits if it cannot start.
- `opengles`: uses OpenGL ES through SDL (`opengles2`). Also accepts `gles` or `opengl`.
- `software`: draws on the CPU through SDL. It works without a GPU driver, though shading and timing
  can differ from Vulkan and older CPUs may run slowly.

Pick a mode with `--renderer` (or set `renderer = ...` in `classic.cfg`):

**Windows:**

```cmd
bof3-classic.exe "D:\Games\Breath of Fire III (USA).cue" --renderer software
```

**Linux or macOS:**

```sh
./bof3-classic "/path/to/Breath of Fire III (USA).cue" --renderer opengles
```

## Options and `classic.cfg`

Pass flags on the command line, or set matching keys in `classic.cfg`. Command-line flags override
`classic.cfg`.

| Switch               | `classic.cfg` key | Description                                                |
| -------------------- | ----------------- | ---------------------------------------------------------- |
| `--disc PATH`        | `disc`            | Path to `.cue`, `.bin`, or extracted disc folder           |
| `--renderer MODE`    | `renderer`        | Graphics mode: `auto`, `vulkan`, `opengles`, or `software` |
| `-f`, `--fullscreen` | `fullscreen`      | Start in fullscreen (`true` or `false`)                    |
| `--config PATH`      | (none)            | Load settings from a specific `classic.cfg` file           |
| `--save-dir PATH`    | `save_dir`        | Folder where memory card files are stored                  |
| `--card1 PATH`       | `card1`           | Path to memory card 1 (`.mcr`)                             |
| `--card2 PATH`       | `card2`           | Path to memory card 2 (`.mcr`)                             |
| `--game-module PATH` | (none)            | Path to the compiled game module library                   |
| `--gpu-debug`        | (none)            | Turn on extra graphics diagnostics for troubleshooting     |
| `-v`, `--version`    | (none)            | Show version, short commit, and build type                 |
| `--build-info`       | (none)            | Show full commit hash, compiler, and build target          |
| `-h`, `--help`       | (none)            | Show command-line help                                     |

A positional disc path works the same as `--disc PATH`. If no disc is passed, Classic checks
`classic.cfg`, `BOF3_DISC`, the `disc` folder next to the executable, the executable folder, and
the current folder, then opens a file picker on desktop.

Classic always runs at authentic 1x PlayStation timing.

Example `classic.cfg`:

```ini
disc = "/path/to/Breath of Fire III (USA).cue"
renderer = auto
fullscreen = false
save_dir = saves
card1 = card1.mcr
card2 = card2.mcr
```

Environment variables (`BOF3_DISC`, `BOF3_RENDERER`, `BOF3_SAVE_DIR`, `BOF3_GAME_MODULE`,
`BOF3_GPU_DEBUG`) also work as fallbacks.

## Saves

Classic stores two 128 KiB PlayStation memory cards as `card1.mcr` and `card2.mcr` inside a `saves/`
folder under your configuration directory. Relative card paths resolve inside that folder. Pass
`--save-dir` (or set `save_dir` in `classic.cfg`) to pick a different folder.

To use portable mode, put `classic.cfg` or an empty `portable.txt` file next to the executable.
Classic then keeps its settings and `saves/` folder beside the executable instead of in your OS
user preferences folder.

## Requirements

- **To play:** a US disc (`SLUS-00422`) and a release for `linux-x64`, `windows-x64`, `macos-arm64`,
  or Android `arm64-v8a`. Linux ARM64 and macOS x64 are not published. Vulkan is optional. The
  `linux-x64` archive targets x86-64 with glibc 2.39 and runs on Steam Deck (SteamOS 3.8+).
- **To build:** a C++23 compiler, CMake 3.28+, Ninja, and Python 3.12+ with PyYAML.
  `glslangValidator` is optional. See [docs/building.md](docs/building.md) for platform setup.

## Developers

A fresh clone builds and checks with the Make targets below; it needs no files outside the
repository. Build and test from the repository root with Make and CMake presets:

```sh
make setup
make doctor
make dev
make test-dev
make release
make check-fast
```

- [Building Classic](docs/building.md): Linux, Windows (MSYS2 and Visual Studio), macOS, and
  Android build steps.
- [Porting guide](docs/porting.md): two-method `IGenericPort` seam, `classic::Session`, zero-SDL3
  `bof3_raster` builds, `IPlatform`, and built-in renderers.
- [CI runners](docs/ci.md): GitHub Actions workflows, self-hosted runners, and release checks.
- [Contributing](CONTRIBUTING.md): branches, worktrees, and engineering rules.
- [Agent guide](AGENTS.md): repository boundaries and workflow notes.
- [Changelog](CHANGELOG.md): release history.

## License

Classic is based on the native port by the bof3-decomp-port contributors (revision `0e4e2c7`). It
uses its own build, launcher, configuration reader, and disc loader.

Classic's original code uses the [MITNC-1.0 license](LICENSE). *Breath of Fire III* belongs to
Capcom. See [NOTICE](NOTICE) for engine credits and dependency licenses, and
[NOTICE-game](NOTICE-game) for the separately loaded game module.

## Provenance

This project and the underlying [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp)
decompilation started over from a clean slate and contain no code from `loopyd`. Earlier work by
`loopyd` before that restart was limited in scope, consisting mainly of an EMI extractor (`emi-ex`)
and early code that was removed instead of carried forward.

Separately, [loopyd/bof3-decompilation](https://github.com/loopyd/bof3-decompilation) is an
unauthorized external project published from a snapshot of private `rebof3-simple` work (its
earliest 324 commits from April to July 2026 are authored by `raulcorreia7`) without permission. A
pull request to remove that private infrastructure
([loopyd/bof3-decompilation#2](https://github.com/loopyd/bof3-decompilation/pull/2)) was closed
without being merged. That repository is unaffiliated with this project.
