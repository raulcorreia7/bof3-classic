# Building Classic

Build Classic from source to change the port or run its tests. Players can use the
[releases](https://github.com/raulcorreia7/bof3-downloads/releases) instead.

## Requirements

- A C and C++23 toolchain with `std::format` (64-bit, or 32-bit x86 MSVC on Windows)
- Git, CMake 3.28 or newer, and Ninja
- Python 3.12 or newer with PyYAML
- `glslangValidator`

On Linux, install the development packages for your window system and audio devices so SDL can
build its drivers. On Windows, use either a Visual Studio x64 or x86 Developer shell with the MSVC
presets (`cmake --preset windows-x64-msvc`, `windows-x64-msvc-release`, `windows-x86-msvc`, or
`windows-x86-msvc-release`) or an MSYS2 MinGW-w64 shell (`cmake --preset windows-x64-mingw`) with
the compiler, Python, CMake, Ninja, Git and glslang on `PATH`. For Linux cross-builds through
`msvc-wine`, use `windows-x64-msvc-wine` or `windows-x86-msvc-wine`.

## Build, test and install

From the source root, configure, build and run the media-free tests.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix install
```

The install copies the executable, the game module (`game.so`, `game.dylib` or `game.dll`),
`README.md`, `CHANGELOG.md`, `LICENSE`, `NOTICE` and `NOTICE-game`.

## Sources

The game code, PsyZ and SDL3 are pinned submodules; minicoro is vendored. Fetch them once after
cloning (a source archive of the repository does not contain them):

```sh
git submodule update --init
```

Configuring then downloads nothing. It compiles six GLSL shaders and generates native game sources
in the build directory. `third_party/bof3-decomp` is used when initialized, falling back to a
sibling `../decomp` checkout otherwise. To build from other source trees, pass absolute paths at
configure time:

```sh
cmake -S . -B build -G Ninja \
  -DFETCHCONTENT_SOURCE_DIR_DECOMP=/abs/path/bof3-decomp \
  -DFETCHCONTENT_SOURCE_DIR_PSYZ=/abs/path/psyz \
  -DFETCHCONTENT_SOURCE_DIR_SDL=/abs/path/SDL \
  -DFETCHCONTENT_SOURCE_DIR_MINICORO=/abs/path/minicoro
```
