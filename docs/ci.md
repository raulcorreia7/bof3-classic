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
| `SELF_HOSTED_LINUX_RUNNER`   | `linux-x64`, plan, publish    | `ubuntu-24.04`  | `build`, `publish`  |
| `SELF_HOSTED_WINDOWS_RUNNER` | `windows-x64` (MSYS2 MinGW64) | `windows-2025`  | `build`             |
| `SELF_HOSTED_MACOS_RUNNER`   | `macos-arm64`                 | `macos-15`      | `build`             |
| `SELF_HOSTED_ANDROID_RUNNER` | Android `arm64-v8a` APK       | none; job skips | `android`           |

The Linux self-hosted image provides CMake 4.5.2, Ninja 1.13.2, Clang 22.1, GCC 14.2, Python with
PyYAML and `glslangValidator`; install steps are skipped when `runner.environment == 'self-hosted'`.
GitHub-hosted fallbacks install GCC 14 on Ubuntu 24.04 for release builds so the Linux x64 archive
keeps SteamOS/Steam Deck's glibc 2.39 baseline; Ubuntu 26.04 (glibc 2.43), 26.10 (glibc 2.44) and
rolling hosts are used only for development/checks.

## Release gating

`publish` runs on `v*` tags when the matrix `build` succeeds and `android` succeeds or is
skipped. It is not gated on the Linux/Windows/macOS runner variables being configured; empty
variables select the hosted fallbacks. The Android `arm64-v8a` APK is attached when
`SELF_HOSTED_ANDROID_RUNNER` is configured. It validates the tag, CMake version and changelog
section, publishes `SHA256SUMS.txt` covering archives and APKs, and stages a draft release whose
notes include the changelog section. Linux ARM64 and macOS x64 are not released.

## Known limits

- The macOS preset requires a Darwin host, while a self-hosted macOS profile built with `osxcross`
  runs on Linux. The `macos-arm64` job therefore emits a visible warning and skips native
  build/verification on such a profile. When `SELF_HOSTED_MACOS_RUNNER` is unset, the plan selects
  the hosted macOS fallback.
