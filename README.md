# Breath of Fire III Classic

A native desktop port of the US PlayStation release (`SLUS-00422`). Bring your own disc.
The source and installation contain no disc image, music, movies or extracted game files.

## Play

Keep the CUE file and its BIN tracks together. Pass the CUE path to the executable.

```sh
./bof3-classic "/path/to/Breath of Fire III (USA).cue"
```

On Windows use `bof3-classic.exe`. Classic also accepts the raw MODE2/2352 data track
(`Track 1.bin`) or a complete extracted disc directory containing `SYSTEM.CNF` and
`SLUS_004.22`. A partial directory containing only `BIN` is insufficient.

Use a gamepad or the keyboard. Arrow keys move. Z, X, A and S correspond to Cross,
Circle, Square and Triangle. Q and W are L1 and R1. The 1 and 2 keys are L2 and R2.
Enter starts, Backspace selects, F11 or Alt+Enter toggles fullscreen, and Escape quits.

Classic uses the console display aspect, nearest sampling and the standard digital pad.
This preview can differ from a console in timing, video and sound. Keep backups of
existing memory cards. A full playthrough has yet to be verified.

## Choose a renderer

Classic tries Vulkan first. If Vulkan cannot start, Classic draws the game on the CPU
and displays it through SDL. This experimental software renderer can differ in shading
and timing and may run slowly on older CPUs.

Set `BOF3_RENDERER` before launch to choose a renderer. Use `software` to skip Vulkan,
`vulkan` to require it or `auto` for the default behavior.

On Linux or macOS, set the variable for one launch.

```sh
BOF3_RENDERER=software ./bof3-classic "/path/to/Breath of Fire III (USA).cue"
```

On Windows, set it for the current PowerShell session.

```powershell
$env:BOF3_RENDERER = "software"
.\bof3-classic.exe "D:\Games\Breath of Fire III (USA).cue"
```

## Settings and saves

Classic shortens the disc-loading waits before the opening sequence. Set
`BOF3_RETAIL_TITLE_TIMING=1` before launch to keep the original loading pace.

With no disc argument, Classic checks `BOF3_DISC`, the configured disc, the executable
directory and the current directory in order. A directory can contain a single CUE.
An explicit path takes precedence and must be valid.

Put an optional `classic.cfg` beside the executable for portable storage. Otherwise
Classic looks in the SDL user preferences directory for `bof3-port`. It also accepts
the older `chocolate.cfg` if `classic.cfg` is absent in that directory.

```ini
disc = "/path/to/Breath of Fire III (USA).cue"
fullscreen = false
card1 = card1.mcr
card2 = card2.mcr
```

The two 128 KiB cards live in `saves/` under the configuration directory by default.
Set `BOF3_SAVE_DIR` to choose another folder. Relative card paths use that folder.
Run `bof3-classic --help` to see the available command-line options.

## Build from source

Use a 64-bit C and C++23 toolchain with `std::format`, Git, CMake 3.28 or newer, Ninja,
Python 3.12 or newer with PyYAML, and `glslangValidator`. On Linux, install the development
packages for your window system and audio devices so SDL can build its drivers.
On Windows, use a MinGW-w64 shell with the compiler, Python, CMake, Ninja, Git,
glslang and standard Unix utilities on PATH.

From the source root, configure, build and run the media-free tests.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix install
```

The first configure fetches pinned public sources for the game code, PsyZ, SDL3 and
minicoro. It compiles six GLSL shaders and generates native game sources in the build
directory. To use existing checkouts offline, pass absolute paths at configure time
with `-DFETCHCONTENT_SOURCE_DIR_DECOMP=...`, `-DFETCHCONTENT_SOURCE_DIR_PSYZ=...`,
`-DFETCHCONTENT_SOURCE_DIR_SDL=...` and `-DFETCHCONTENT_SOURCE_DIR_MINICORO=...`.
Use the revisions listed in [NOTICE](NOTICE).

## Source and credits

Classic is based on the native port by the bof3-decomp-port contributors (revision `0e4e2c7`).
This edition has its own build, launcher, configuration reader and disc selection.
It builds the standard game code and the desktop runtime. It includes no mod loader,
scripting interface or game assets.

Breath of Fire III belongs to Capcom. See [NOTICE](NOTICE) for contributor credits,
dependency source links and upstream license texts.
