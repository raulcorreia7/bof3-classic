# Agent guide

Classic is the faithful 1:1 PlayStation port. Work in your own branch and worktree; never use a
shared `main` or `enhanced` checkout as a workspace.

## Rules

- Keep retail game behavior in `bof3-decomp`: submit game fixes as a pull request to
  `bof3-decomp` `main` first, then sync through `bof3-decomp` `enhanced` into Classic and
  Enhanced. Do not land a retail-only fix here.
- Keep any `third_party/bof3-decomp` checkout read-only for Classic work; make decomp changes in
  a separate worktree and PR.
- Mods target Enhanced, not Classic. Pack sources live in `bof3-modpacks`, releases in
  `bof3-mods`.
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) for engineering rules and checks.
- Never commit game data, disc images, extracted assets, build output, or local paths.

## Architecture and breadcrumbs

- **Scope:** Classic builds `bof3-classic` and the separate game module (`game.so`, `game.dylib`,
  or `game.dll`) directly from `third_party/bof3-decomp` with no mod loader, scripting VM, or
  enhancement toggles.
- **Release and tag policy:** `.github/workflows/classic.yml` triggers on `v[0-9]*` tags and
  `workflow_dispatch`; moving `nightly` releases are retired. `cliff.toml` matches `v[0-9].*` tags
  and generates Keep a Changelog entries from Conventional Commits. Tag releases validate the tag,
  CMake version, and changelog entry, produce `SHA256SUMS.txt`, and stage a draft GitHub Release.
- **Public cross-project links:** Retail game fixes go to
  [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp), mods and enhancements live in
  [bof3-enhanced](https://github.com/raulcorreia7/bof3-enhanced), pack sources live in
  [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks), published packs live in
  [bof3-mods](https://github.com/raulcorreia7/bof3-mods), and user releases are linked from
  [bof3-downloads](https://github.com/raulcorreia7/bof3-downloads).
- **Limitations:** Linux ARM64 and macOS x64 are not released. `windows-msvc-wine` and Android
  jobs run only when their matching `SELF_HOSTED_*_RUNNER` variables are set. The software
  renderer is experimental and may differ from Vulkan in shading and timing.
