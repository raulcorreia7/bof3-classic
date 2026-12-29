# Agent guide

Classic is the native 1:1 PlayStation port. Always work in a topic branch and worktree, never in a
shared `main` or `enhanced` checkout.

## Rules

- Retail game fixes belong in `bof3-decomp` `main` first, then sync through `bof3-decomp` `enhanced`.
  Do not land retail-only fixes here.
- Keep `third_party/bof3-decomp` read-only; make decomp changes in a separate worktree and PR.
- Mods target Enhanced, not Classic. Pack sources live in `bof3-modpacks` and releases in
  `bof3-mods`.
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) for engineering rules and checks (`make check-fast`,
  `make preflight`).
- Never commit game data, disc images, extracted assets, build output, or local paths.

## Architecture and breadcrumbs

- **Scope:** Classic builds `bof3-classic` and the separate game module (`game.so`, `game.dylib`,
  or `game.dll`) from `third_party/bof3-decomp`, `third_party/psyz`, `third_party/SDL`, and vendored
  `third_party/minicoro`. No mod loader, scripting VM, or enhancement toggles exist here.
- **Renderers:** `auto` tries `vulkan`, then `opengles` (all platforms via SDL `opengles2`), then
  `software`. See [docs/porting.md](docs/porting.md) for layers and host seams.
- **Releases:** `.github/workflows/classic.yml` runs on `v[0-9]*` tags and `workflow_dispatch`.
  `cliff.toml` generates changelog entries from Conventional Commits. Tag builds validate the tag,
  CMake version, and changelog entry, emit `SHA256SUMS.txt`, and stage a draft GitHub Release.
- **Public project links:**
  [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp),
  [bof3-enhanced](https://github.com/raulcorreia7/bof3-enhanced),
  [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks),
  [bof3-mods](https://github.com/raulcorreia7/bof3-mods), and
  [bof3-downloads](https://github.com/raulcorreia7/bof3-downloads).
- **Limits:** Linux ARM64 and macOS x64 are not published. The `software` and `opengles` CPU
  rasterizer modes are slower than Vulkan and may differ in shading or timing.
