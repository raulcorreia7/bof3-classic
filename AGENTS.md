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

## Parity, zero sprawl, and verification

- **Parity:** Preserve 0-LSB retail parity with `bof3-decomp` `main` (428/428 PS1 SHA-1) and clean
  scene transitions with no enhancement toggles or mod loader.
- **Separation of concerns and library-first zero sprawl:** `bof3-status` owns status only;
  `bof3-previews` owns visual previews. Prefer existing `Makefile`/`CMake`, native tools (`rg`,
  `fd`, `ast-grep`), and vendored libraries over custom wrappers; delete dead wrappers, duplicate
  tests, and bloat when touching an area.
- **Shift-left verification:** Turn every escaped bug or regression into a permanent automated test
  or check rule. Verify empirically (`make check-fast`, `make preflight`, `-Werror`, CTest,
  real-disc checks) and report caveats honestly. Omit AI co-author trailers, em/en dashes, spaced
  double-hyphen separators, and private runner names.
- **Visual, asset, and UI PR evidence:** Every PR touching visuals, shaders, lighting, shadows,
  water, particles, assets, or native UI must use `## Summary` / `## Visual Proof` /
  `## Verification`, publish allowlisted visual proof to `raulcorreia7/bof3-previews` (never
  `bof3-status`) with HTTP-200 verified raw URLs in the PR body, include before/after lossless WebP
  comparisons (with 2x crops and shareable track links), cover setting/aspect/quality permutations
  (`4:3`, `16:10`, `16:9`, `21:9`/`4:1`, presets, Vanilla 0-LSB control checks), and include
  silent looping MP4/GIF shorts (`<= 1.5 MB`, `-an -movflags +faststart`) for animated, motion,
  water, battle, or UI-feel changes.
