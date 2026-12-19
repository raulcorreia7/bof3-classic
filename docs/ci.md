# CI runners

Classic's desktop workflow runs on self-hosted runners selected through repository variables.
GitHub-hosted runners are not used as a trusted fallback.

## Runner policy

- Trusted runs (tag pushes, nightly schedule, `workflow_dispatch`) select the matching
  `SELF_HOSTED_*_RUNNER` repository variable. An unset variable leaves the job skipped; it never
  falls back silently to GitHub-hosted.
- The `plan` job builds the target matrix from the configured variables and prints a notice for each
  profile runner that is not configured yet.
- Third-party actions stay pinned to a full commit SHA.

## Variables and jobs

| Variable                         | Target(s)                        | Job                 |
| -------------------------------- | -------------------------------- | ------------------- |
| `SELF_HOSTED_LINUX_RUNNER`       | `linux-x64`, plan, nightly check | `build`, `publish`  |
| `SELF_HOSTED_LINUX_ARM64_RUNNER` | `linux-arm64`                    | `build`             |
| `SELF_HOSTED_WINDOWS_RUNNER`     | `windows-x64` (MSYS2 MinGW64)    | `build`             |
| `SELF_HOSTED_MACOS_RUNNER`       | `macos-x64`, `macos-arm64`       | `build`             |
| `SELF_HOSTED_MSVC_RUNNER`        | `windows-x64-msvc-wine`          | `windows-msvc-wine` |

The Linux self-hosted image provides CMake, Ninja, Clang/GCC, Python with PyYAML and
`glslangValidator`; install steps are skipped when `runner.environment == 'self-hosted'`. The MSVC
profile mounts a licensed tree at `/opt/msvc` (`/opt/msvc/bin/x64` on `PATH`).

## Release gating

`publish` requires every self-hosted variable to be configured and both the matrix build and the
MSVC-wine job to succeed, so a draft release is not published with missing targets.

## Known limits

- The macOS presets require a Darwin host, while the self-hosted macOS profile is Linux with
  `osxcross`. The `macos-x64` and `macos-arm64` jobs therefore emit a visible warning and skip
  native build/verification on the Linux profile until a cross-compile preset and compile-only
  verification path are added.
