# CI runners

Classic's desktop workflow runs on version tags and manual dispatch. Each target uses its
self-hosted repository variable when set and otherwise falls back to the corresponding GitHub-hosted
runner with a notice from the `plan` job.

## Runner policy

- Trusted runs (tag pushes, `workflow_dispatch`) use the matching `SELF_HOSTED_*_RUNNER` repository
  variable when set. Empty variables fall back to the GitHub-hosted runner instead of skipping the
  target.
- The `plan` job builds the target matrix for all desktop targets and prints a notice for each
  target using its GitHub-hosted fallback.
- Third-party actions stay pinned to a full commit SHA.

## Variables and jobs

| Variable                     | Targets                       | Hosted fallback | Job                 |
| ---------------------------- | ----------------------------- | --------------- | ------------------- |
| `SELF_HOSTED_LINUX_RUNNER`   | `linux-x64`                   | `ubuntu-24.04`  | `build`             |
| `SELF_HOSTED_LINUX_RUNNER`   | `plan`, `publish`, PR checks  | `ubuntu-26.04`  | `plan`, `publish`, `check` |
| `SELF_HOSTED_WINDOWS_RUNNER` | `windows-x64` (MSYS2 MinGW64) | `windows-2025`  | `build`             |
| `SELF_HOSTED_MACOS_RUNNER`   | `macos-arm64`                 | `macos-15`      | `build`             |
| `SELF_HOSTED_ANDROID_RUNNER` | Android `arm64-v8a` APK       | `ubuntu-26.04`  | `android`           |

The Linux self-hosted image provides CMake 4.5.2, Ninja 1.13.2, Clang 22.1, GCC 14.2, Python with
PyYAML and `glslangValidator`; install steps are skipped when `runner.environment == 'self-hosted'`.
GitHub-hosted fallbacks use Ubuntu 26.04 (GCC 15) for PR checks, `plan`, `publish`, and Android
builds (`platforms;android-36`, `build-tools;36.0.0`, `ndk;30.0.16248370`). Only the portable
`linux-x64` release archive stays on Ubuntu 24.04 with GCC 14 so it keeps SteamOS/Steam Deck's
glibc 2.39 baseline.

## Release gating

`publish` runs on `v*` tags when the matrix `build` succeeds and `android` succeeds or is
skipped. It is not gated on the Linux/Windows/macOS runner variables being configured; empty
variables select the hosted fallbacks. The Android `arm64-v8a` APK is built on
`SELF_HOSTED_ANDROID_RUNNER` (or `SELF_HOSTED_LINUX_RUNNER`) when configured and otherwise falls
back to GitHub-hosted `ubuntu-26.04`. It validates the tag, CMake version and changelog
section, publishes `SHA256SUMS.txt` covering archives and APKs, and stages a draft release whose
notes include the changelog section. Linux ARM64 and macOS x64 are not released.

## Known limits

- The macOS preset requires a Darwin host, while a self-hosted macOS profile built with `osxcross`
  runs on Linux. The `macos-arm64` job therefore emits a visible warning and skips native
  build/verification on such a profile. When `SELF_HOSTED_MACOS_RUNNER` is unset, the plan selects
  the hosted macOS fallback.
