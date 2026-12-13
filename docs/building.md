# Building Classic

Build Classic from source to change the port or run its tests. Players can use the
[releases](https://github.com/raulcorreia7/bof3-downloads/releases) instead.

## Requirements

- A 64-bit C and C++23 toolchain with `std::format`
- Git, CMake 3.28 or newer, and Ninja
- Python 3.12 or newer with PyYAML
- `glslangValidator`

On Linux, install the development packages for your window system and audio devices so SDL can
build its drivers. On Windows, use a MinGW-w64 shell with the compiler, Python, CMake, Ninja, Git,
glslang and standard Unix utilities on `PATH`.

## Build, test and install

From the source root, configure, build and run the media-free tests.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix install
```

The install copies the executable with `README.md`, `CHANGELOG.md` and `NOTICE`.

## Build offline

The first configure fetches pinned public sources for the game code, PsyZ, SDL3 and minicoro. It
compiles six GLSL shaders and generates native game sources in the build directory. To use existing
checkouts offline, pass absolute paths at configure time:

```sh
cmake -S . -B build -G Ninja \
  -DFETCHCONTENT_SOURCE_DIR_DECOMP=/abs/path/bof3-decomp \
  -DFETCHCONTENT_SOURCE_DIR_PSYZ=/abs/path/psyz \
  -DFETCHCONTENT_SOURCE_DIR_SDL=/abs/path/SDL \
  -DFETCHCONTENT_SOURCE_DIR_MINICORO=/abs/path/minicoro
```

Check out the revisions listed in [NOTICE](../NOTICE).
