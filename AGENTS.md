# Agent guide

Classic is the native 1:1 PlayStation port. Work in a topic branch and Git worktree under
`../bof3-classic-<topic>` with `git config --local core.fsmonitor false`; never edit a shared
`main` or `enhanced` checkout and never create worktrees or build directories under `/tmp`.

## Rules

- Retail game fixes belong in [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp) `main`
  first, then sync through `bof3-decomp` `enhanced`. Do not land retail-only fixes here, and keep
  `third_party/bof3-decomp` read-only.
- Mods target [bof3-enhanced](https://github.com/raulcorreia7/bof3-enhanced), not Classic. Pack
  sources live in [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks), built packs in
  [bof3-mods](https://github.com/raulcorreia7/bof3-mods), and release archives in
  [bof3-downloads](https://github.com/raulcorreia7/bof3-downloads).
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) for engineering rules and checks. Never commit game
  data, disc images, extracted assets, build output, or local paths.
- Author commits and PRs as the repository owner only; omit AI co-author trailers, em/en dashes,
  spaced double-hyphens, and private runner names.

## Architecture and releases

- **Scope:** Builds `bof3-classic` and the separate game module (`game.so`, `game.dylib`, or
  `game.dll`) from `third_party/bof3-decomp`, `third_party/psyz`, `third_party/SDL`, and vendored
  `third_party/minicoro`. No mod loader, scripting VM, or enhancement toggles exist here.
- **Renderers:** `auto` tries `vulkan`, then `opengles` (via SDL `opengles2`), then `software`
  ([docs/porting.md](docs/porting.md)). CPU rasterizer modes are slower than Vulkan and may differ
  in shading or timing.
- **CI and releases:** Prefer Linux MinGW-w64 cross-builds for Windows CI and release artifacts.
  `.github/workflows/classic.yml` runs on `v[0-9]*` tags and `workflow_dispatch`, uses `cliff.toml`
  for Conventional Commits changelogs, emits `SHA256SUMS.txt`, and stages a draft GitHub Release.
  Linux ARM64 and macOS x64 are not published.

## Parity, zero sprawl, and verification

- **Parity:** Preserve 0-LSB retail parity with `bof3-decomp` `main` (428/428 PS1 SHA-1) and clean
  scene transitions with no enhancement toggles or mod loader.
- **Boy Scout zero sprawl:** `bof3-status` owns status only; `bof3-previews` owns visual previews.
  Prefer existing `Makefile`/`CMake`, native tools (`rg`, `fd`, `ast-grep`), and vendored libraries
  over custom wrappers; delete dead wrappers, duplicate tests, and bloat when touching an area.
- **Shift-left verification:** Turn every escaped bug or regression into a permanent automated test
  or check rule. Run `make format CHECK=1`, `make check-fast`, and `make preflight` locally before
  pushing, and report verification caveats honestly.
- **Visual proof (`bof3-previews`):** Every visual, rendering, shader, lighting, shadow, water,
  spell, sprite, UI, or asset change uses `## Summary` / `## Visual Proof` / `## Verification` and
  maintains matched before/after proofs in `bof3-previews` (never `bof3-status`) using compact
  `>= 1280x720` `+faststart` H.264/AAC MP4 clips (`<= 3.5 MB`) with authentic captured game audio
  only (never synthetic audio; `-an` only if genuinely silent) plus lossless WebP stills and
  2x crops, HTTP-200 raw URLs, and zero redundant GIFs.

## Previewing changes and PR previews

Run `make run DISC=<cue>` for a local Classic session, or follow the canonical fleet flow with
`make preview` or `bof3 studio`. Visual PR evidence lives in
[bof3-previews](https://raulcorreia7.github.io/bof3-previews/) as pure data (`site.json`,
`public/previews/catalog.json`, and track manifests for share, Open Graph, and reproduction)
with zero code edits. CI publishes a PR preview summary and artifact; run
`make preview-pr PR=<N>` to reproduce that bundle locally. Keep previews free of retail data,
disc images, private repository names, runner names, and local paths.
