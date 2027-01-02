# CI runners

Classic runs pull-request checks in `.github/workflows/check.yml` and desktop/Android release builds
in `.github/workflows/classic.yml` (on `v[0-9]*` tags and manual dispatch). Each job uses its
self-hosted runner variable when set and falls back to a GitHub-hosted runner when empty.

## Variables and runners

| Variable                     | Targets                     | Hosted fallback | Workflow job             |
| ---------------------------- | --------------------------- | --------------- | ------------------------ |
| `SELF_HOSTED_LINUX_RUNNER`   | `linux-x64` release build   | `ubuntu-24.04`  | `build` (`classic.yml`)  |
| `SELF_HOSTED_LINUX_RUNNER`   | PR checks, `plan`, `publish`| `ubuntu-26.04`  | `check.yml`, `plan`, `publish` |
| `SELF_HOSTED_LINUX_RUNNER`   | `windows-x64` (MinGW cross) | `ubuntu-26.04`  | `build` (`classic.yml`)  |
| `SELF_HOSTED_MACOS_RUNNER`   | `macos-arm64`               | `macos-latest`  | `build` (`classic.yml`)  |
| `SELF_HOSTED_ANDROID_RUNNER` | Android `arm64-v8a` APK     | `ubuntu-26.04`  | `android` (`classic.yml`)|

- Only the portable `linux-x64` release build stays on Ubuntu 24.04 (glibc 2.39) for SteamOS and
  Steam Deck compatibility.
- The `windows-x64` release build cross-compiles with MinGW-w64 on Linux (`x86_64-w64-mingw32-g++`,
  preset `windows-x64-mingw-linux`). Native Windows presets (`windows-x64-mingw`,
  `windows-x64-msvc`, and `windows-x64-msvc-release`) remain available for local MSVC/MinGW builds.
- Pull-request checks run `make format-check`, shader header verification
  (`tools/build_shaders.py --output src/platform/video/psx_spv.h --check`), `make android-test`,
  `ripwire . --arch=arch_rules.txt` (when installed), `make build`, `make headers`, and
  `make test`. Run `make check-fast` locally for the fast subset before pushing.
- Android builds use SDK 36 (`platforms;android-36`, `build-tools;36.0.0`) and NDK `30.0.16248370`.
- Third-party GitHub Actions stay pinned to full commit SHAs.
- Self-hosted runner overrides apply only when the actor is the repository owner, the head repo is
  this repository, and `USE_GITHUB_HOSTED_RUNNERS` is not `true`.

## Release gating

`publish` runs on `v*` tags after the desktop `build` matrix passes and `android` passes or is
skipped. It checks that the tag, CMake version, and `CHANGELOG.md` entry match, generates
`SHA256SUMS.txt` for archives and APKs, and stages a draft GitHub Release. Linux ARM64 and macOS x64
are not published.

Each desktop archive contains the executable, its matching game module, `README.md`,
`CHANGELOG.md`, `LICENSE`, `NOTICE`, and `NOTICE-game`. The packaging job extracts the
archive, compares those documents with the source tree, and checks startup diagnostics
for a missing disc and missing module where the executable can run. Both Linux binaries
must support baseline x86-64 and require no glibc symbol newer than 2.41.

## Known limits

The `windows-x64` Linux cross-build builds the Windows tests but only runs them when Wine is
available; otherwise static PE architecture, DLL-import, and archive checks still gate the package.

The `macos-arm64` preset requires a macOS host. If `SELF_HOSTED_MACOS_RUNNER` points at a Linux host
(for example with `osxcross`), the job prints a warning and skips native build and test steps.
