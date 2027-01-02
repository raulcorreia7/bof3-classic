# Building Classic

Build Classic from source to change the port, run tests, or package another platform. Players can
download prebuilt releases from
[GitHub Releases](https://github.com/raulcorreia7/bof3-classic/releases/latest).

## Requirements

- A 64-bit C and C++23 compiler with `std::format` (GCC 14+, Clang, or MSVC)
- Git, CMake 3.28+, and Ninja
- Python 3.12+ with PyYAML
- `glslangValidator` (optional; rebuilds the four GLSL shaders `psx.{vert,frag}.glsl` and
  `present.{vert,frag}.glsl`, otherwise Classic uses the checked-in precompiled shader header
  `src/platform/video/psx_spv.h`)

Classic needs only its three pinned submodules (`third_party/psyz`, `third_party/SDL`, and
`third_party/bof3-decomp`) plus the vendored `third_party/minicoro` header. After fetching the
submodules once, CMake downloads nothing during configure.

```sh
make setup
make doctor
```

If you do not have `make`, run:

```sh
git submodule update --init third_party/psyz third_party/SDL third_party/bof3-decomp
cmake -P tools/doctor.cmake
```

## Fresh clone check

From a fresh clone, with only the tools above:

```sh
git clone https://github.com/raulcorreia7/bof3-classic.git
cd bof3-classic
make setup
make check-fast
```

`make setup` checks out the three submodules at their recorded commits and CMake downloads nothing
else. `make check-fast` checks formatting, the precompiled shader header, Android tests, and
Ripwire architecture and quality changes without a disc. `make preflight` adds the Linux build, unit tests, and
changed-file clang-tidy; tests that need a retail disc skip without one. Formatting uses the
installed `clang-format` 23, Ruff and dprint. If missing, `uvx` supplies clang-format and Ruff,
and `npx` supplies dprint. Install Ripwire to include both architecture and quality checks.

## Linux

Install your distribution's window-system and audio development headers so SDL can build its
drivers (X11, Wayland, and ALSA on typical desktops).

```sh
make dev          # Fast incremental build (linux-dev preset)
make test-dev     # Run unit and smoke tests (offscreen/dummy drivers)
make release      # Optimized release build (linux-x64-release preset)
make check-fast   # Format, shader header, arch rules, and Android checks
make preflight    # check-fast + dev build/test + changed-file clang-tidy
make check        # Format, debug build, header checks, clang-tidy, and tests
```

Outputs land in `build/<preset>/bin/` (`bof3-classic` and `game.so`). Test binaries live in
`build/<preset>/tests/`.

To target a specific CPU with GCC or Clang, pass `CPU_ARCH` (`portable`, `x86-64-v2`, `x86-64-v3`,
`steamdeck`, or `native`) or use a release preset:

```sh
cmake --preset linux-x64-steamdeck
cmake --build --preset linux-x64-steamdeck --target bof3-classic bof3_game_module --parallel
```

Linux release archives are built on Ubuntu 24.04 (glibc 2.39) so they run on SteamOS and Steam Deck
without requiring a newer system glibc.

## Windows

### MSYS2 (MinGW-w64)

Open an MSYS2 MinGW-w64 shell with Git, CMake, Ninja, GCC, Python, and PyYAML on `PATH`:

```sh
cmake --preset windows-x64-mingw
cmake --build --preset windows-x64-mingw --parallel
ctest --preset windows-x64-mingw --output-on-failure
```

Use `windows-x64-mingw-release` for an optimized build. If `make` is installed, `make debug`,
`make release`, and `make test` default to the MinGW presets on Windows.

### Cross-compiling on Linux

Put MinGW-w64 GCC or LLVM-MinGW on `PATH` with its `x86_64-w64-mingw32-` tools. Install
the target's static zlib to include the Android disc import test. Configure with Wine on
`PATH` to run the Windows tests on Linux. The Python module loader check runs natively.

```sh
cmake --preset windows-x64-mingw-linux
cmake --build --preset windows-x64-mingw-linux --parallel
ctest --preset windows-x64-mingw-linux --output-on-failure
```

### Visual Studio (MSVC)

Open a **x64 Native Tools Command Prompt for VS** (no `make` needed). MSVC presets link the static
CRT (`/MT`):

```cmd
cmake -P tools/doctor.cmake
cmake --preset windows-x64-msvc
cmake --build --preset windows-x64-msvc --parallel
ctest --preset windows-x64-msvc --output-on-failure
```

Use `windows-x64-msvc-release` for an optimized build. Outputs (`bof3-classic.exe` and `game.dll`)
land in `build/<preset>/bin/`.

## macOS

On Apple Silicon (`macos-arm64`), install Xcode Command Line Tools, CMake, Ninja, and Python 3.12+
with PyYAML:

```sh
make build
make test
```

Or invoke CMake directly:

```sh
cmake --preset macos-arm64
cmake --build --preset macos-arm64 --parallel
ctest --preset macos-arm64 --output-on-failure
```

## Android

Install Android SDK 36 (`platforms;android-36`, `build-tools;36.0.0`) and NDK `30.0.16248370`. Set
`ANDROID_HOME` (defaults to `~/Android/sdk`) and `ANDROID_NDK_HOME` if they are in non-default
paths.

```sh
make android                     # Builds a test-signed arm64-v8a APK
make android ANDROID_ABI=x86_64  # Builds a test-signed x86_64 APK
make android-test                # Runs Android Python tests and Java/DEX check
```

Android compiles the game module into the app shared library and disables `BUILD_TESTING`.

Android orders upgrades by the CMake project version. The version code reserves three
digits each for the minor and patch numbers and two for the build stage. Local builds and
manual builds identified by commit use stage `01`, candidates `rc.0` through `rc.96` use
`02` through `98`, and stable releases use `99`. For example, `0.5.1` becomes `500199`.
The packager rejects mismatched release versions and numbers outside these fields or
the [Android version code range](https://developer.android.com/studio/publish/versioning).

## Install and build info

Copy the executable, game module (`game.so`, `game.dylib`, or `game.dll`), and docs into a folder:

```sh
cmake --install build/linux-x64-release --prefix install
```

`bof3-classic --version` prints the version, short Git commit, and build type. `--build-info` adds
the full commit hash, compiler, and build target. When building outside a Git checkout, pass
`-DBOF3_BUILD_COMMIT=<full commit SHA>`.

## Presets and custom source paths

Run `make presets` or `cmake --list-presets` to see presets for your host (`linux-x64`, `linux-dev`,
`linux-x64-release`, `linux-x64-steamdeck`, `linux-x64-native`, `linux-x64-asan`, `linux-x64-tsan`,
`linux-x64-clang`, `windows-x64-mingw`, `windows-x64-mingw-linux`, `windows-x64-mingw-release`,
`windows-x64-msvc`, `windows-x64-msvc-release`, `macos-arm64`, `macos-arm64-release`, and
`android-arm64`).

Use `linux-x64-asan` for AddressSanitizer and UndefinedBehaviorSanitizer. ThreadSanitizer
requires a separate build.

```sh
cmake --preset linux-x64-tsan
cmake --build --preset linux-x64-tsan --parallel
ctest --preset linux-x64-tsan --output-on-failure
```

To override any of the four bundled dependency folders at configure time, pass absolute paths:

```sh
cmake --preset linux-x64 \
  -DFETCHCONTENT_SOURCE_DIR_DECOMP=/abs/path/bof3-decomp \
  -DFETCHCONTENT_SOURCE_DIR_PSYZ=/abs/path/psyz \
  -DFETCHCONTENT_SOURCE_DIR_SDL=/abs/path/SDL \
  -DFETCHCONTENT_SOURCE_DIR_MINICORO=/abs/path/minicoro
```
