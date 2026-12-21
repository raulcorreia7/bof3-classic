# CI runners

Classic's desktop workflow runs on version tags and manual dispatch. Each target
uses its self-hosted repository variable when set and otherwise falls back to the corresponding
GitHub-hosted runner with a notice from the `plan` job.

## Runner policy

- Trusted runs (tag pushes, `workflow_dispatch`) use the matching
  `SELF_HOSTED_*_RUNNER` repository variable when set. Empty variables fall back to the GitHub-hosted
  runner instead of skipping the target.
- The `plan` job builds the target matrix for all desktop targets and prints a notice for each
  target using its GitHub-hosted fallback.
- `windows-msvc-wine` runs only when `SELF_HOSTED_MSVC_RUNNER` is set; it has no hosted fallback.
- Third-party actions stay pinned to a full commit SHA.

## Variables and jobs

| Variable                         | Targets                                   | Hosted fallback    | Job                 |
| -------------------------------- | ----------------------------------------- | ------------------ | ------------------- |
| `SELF_HOSTED_LINUX_RUNNER`       | `linux-x64`, plan, publish                | `ubuntu-24.04`     | `build`, `publish`  |
| `SELF_HOSTED_LINUX_ARM64_RUNNER` | `linux-arm64`                             | `ubuntu-24.04-arm` | `build`             |
| `SELF_HOSTED_WINDOWS_RUNNER`     | `windows-x64` (MSYS2 MinGW64)             | `windows-2025`     | `build`             |
| `SELF_HOSTED_MACOS_RUNNER`       | `macos-arm64`                             | `macos-15`         | `build`             |
| `SELF_HOSTED_MACOS_X64_RUNNER`   | `macos-x64`                               | `macos-15-intel`   | `build`             |
| `SELF_HOSTED_MSVC_RUNNER`        | `windows-x64-msvc-wine`                   | none; job skips    | `windows-msvc-wine` |

The Linux self-hosted image provides CMake, Ninja, Clang/GCC, Python with PyYAML and
`glslangValidator`; install steps are skipped when `runner.environment == 'self-hosted'`. The MSVC
profile mounts a licensed tree at `/opt/msvc` (`/opt/msvc/bin/x64` on `PATH`).

## Release gating

`publish` runs on `v*` tags when the matrix `build` succeeds and `windows-msvc-wine` succeeds or
is skipped. It is not gated on the runner variables being configured; empty variables select the
hosted fallbacks. It validates the tag, CMake version and changelog section, publishes
`SHA256SUMS.txt` with the archives, and stages a draft release whose notes include the
changelog section.

## Known limits

- The macOS presets require a Darwin host, while a self-hosted macOS profile built with `osxcross`
  runs on Linux. The `macos-x64` and `macos-arm64` jobs therefore emit a visible warning and skip
  native build/verification on such a profile. When `SELF_HOSTED_MACOS_RUNNER` or
  `SELF_HOSTED_MACOS_X64_RUNNER` is unset, the plan selects the hosted macOS fallbacks.
