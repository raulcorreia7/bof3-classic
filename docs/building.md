# Building Classic

Build Classic from source to change the port or run its tests. Players can use the
[releases](https://github.com/raulcorreia7/bof3-downloads/releases) instead.

## Requirements

- A C and C++23 toolchain with `std::format` (64-bit, or 32-bit x86 MSVC on Windows); tested with
  GCC 16.2.1 / Clang 23.1.7 locally, GCC 15.3 / Clang 22.1 on Ubuntu 26.10
- Git, CMake 3.28 or newer, and Ninja (tested with CMake 4.5)
- Python 3.12 or newer with PyYAML
- `glslangValidator` to rebuild the GLSL shaders (optional; the checked-in precompiled shaders are
  used when it is missing)

Linux release archives keep the Ubuntu 24.04 glibc 2.39 baseline so they run on SteamOS/Steam Deck
(Ubuntu 26.10 requires glibc 2.44 and does not start on SteamOS 3.8); newer compilers are supported
when their runtime and sysroot remain on that baseline.

On Linux, install the development packages for your window system and audio devices so SDL can build
its drivers. On Windows, use either a Visual Studio x64 or x86 Developer shell with the MSVC presets
(`cmake --preset windows-x64-msvc`, `windows-x64-msvc-release`, `windows-x86-msvc`, or
`windows-x86-msvc-release`) or an MSYS2 MinGW-w64 shell (`cmake --preset windows-x64-mingw`) with
the compiler, Python, CMake, Ninja, Git and glslang on `PATH`. For Linux cross-builds through
`msvc-wine`, use `windows-x64-msvc-wine` or `windows-x86-msvc-wine`.

## Build, test and install

From the source root, fetch submodules with `make setup`, check prerequisites with `make doctor`,
and build with the presets or Make targets. `PRESET` defaults to the host OS and architecture
(`linux-x64`, `macos-arm64`, `macos-x64`, or `windows-x64-mingw`). `make debug` builds
`build/<preset>/bin/bof3-classic`; `make release` builds `build/<release-preset>/bin/bof3-classic`.
The game module (`game.so`, `game.dylib` or `game.dll`) is written beside the executable, static
archives go to `lib/`, and test binaries and modules are written under `tests/`.

```sh
make setup
make doctor
make debug
make test
make check
cmake --install build/linux-x64 --prefix install
```

On Windows with MSVC (without `make`), run `cmake -P tools/doctor.cmake` and invoke the MSVC presets
directly:

```powershell
cmake -P tools/doctor.cmake
cmake --preset windows-x64-msvc
cmake --build --preset windows-x64-msvc --target bof3-classic bof3_game_module --parallel
ctest --preset windows-x64-msvc --output-on-failure
cmake --install build/windows-x64-msvc --prefix install
```

To use CMake directly on Linux, list available presets with `cmake --list-presets`:

```sh
cmake --preset linux-x64
cmake --build --preset linux-x64 --target bof3-classic bof3_game_module --parallel
ctest --preset linux-x64 --output-on-failure
cmake --install build/linux-x64 --prefix install
```

The install copies the executable, the game module (`game.so`, `game.dylib` or `game.dll`),
`README.md`, `CHANGELOG.md`, `LICENSE`, `NOTICE` and `NOTICE-game`.

`bof3-classic --version` prints the version, short Git commit and build type. `--build-info` adds
the full commit hash, compiler and build target. The commit is read from Git at build time and
refreshed after new commits without reconfiguring. When building outside a Git checkout, pass
`-DBOF3_BUILD_COMMIT=<full commit SHA>` to stamp the release commit; otherwise the commit is shown
as `unknown`.

## CMake presets

Pass `PRESET=<name>` to `make` or invoke `cmake --preset <name>` directly. Run `make presets` (or
inspect `CMakePresets.json`) for the full list of OS/arch and sanitizer presets, including
`linux-x64-release`, `linux-x64-asan`, `linux-x64-clang` and the macOS presets.

`linux-x64-native` is the Release build with `-march=native` on the port's own code, for playing on
the machine that built it. Never use it for a release: the binary may not start on another CPU.

## Sources

The game code, PsyZ and SDL3 are pinned submodules; minicoro is vendored. Fetch them once after
cloning (a source archive of the repository does not contain them):

```sh
git submodule update --init
```

Configuring then downloads nothing and generates native game sources in the build directory. The
build compiles six GLSL shaders at build time when `glslangValidator` is available; otherwise it
uses the checked-in precompiled shader header. Classic uses the shared `formats::memcard` leaf from
an installed `Formats` package, a sibling `formats/` source tree, or the pinned public `bof3-core`,
`bof3-sdk` and `bof3-formats` repositories. Set `BOF3_SHARED_ROOT`, `BOF3_FORMATS_DIR`, or
`CMAKE_PREFIX_PATH` to choose a local package.
`third_party/bof3-decomp` is used when initialized, falling back to a sibling `../decomp` checkout
otherwise. To build from other source trees, pass absolute paths at configure time:

```sh
cmake --preset linux-x64 \
  -DFETCHCONTENT_SOURCE_DIR_DECOMP=/abs/path/bof3-decomp \
  -DFETCHCONTENT_SOURCE_DIR_PSYZ=/abs/path/psyz \
  -DFETCHCONTENT_SOURCE_DIR_SDL=/abs/path/SDL \
  -DFETCHCONTENT_SOURCE_DIR_MINICORO=/abs/path/minicoro
```
