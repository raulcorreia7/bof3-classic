# Agent guide

## Repo scope, ownership, and entry points

- `bof3-classic` is the minimal Doom Generic style 1:1 native PlayStation port. It builds
  `bof3-classic` and the separate game module (`game.so`, `game.dylib`, or `game.dll`)
  from pinned `third_party/bof3-decomp`, `third_party/psyz`, `third_party/SDL`, and
  vendored `third_party/minicoro`; no mod loader, scripting VM, or enhancement toggles
  live here.
- Read [README.md](README.md), [CONTRIBUTING.md](CONTRIBUTING.md), and
  [docs/porting.md](docs/porting.md). Keep `third_party/bof3-decomp` read-only and keep
  retail fixes in [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp) `main` first.
- Entry points: `make setup`, `make doctor`, `make build`, `make dev`, `make test`,
  `make format CHECK=1`, `make lint`, `make check-fast`, `make preflight`, and
  `make check`. Run a local session with `make run DISC=<cue>`.
- Renderer modes are `auto`, `vulkan`, `opengles` (SDL `opengles2`), and `software`;
  CPU rasterizer modes are slower and may differ in shading or timing. Release CI uses
  Linux MinGW-w64 cross-builds for Windows and publishes `SHA256SUMS.txt` from
  `.github/workflows/classic.yml` on `v[0-9]*` tags.
- Keep scopes explicit: `bof3-status` owns status and charts, [bof3-previews](https://github.com/raulcorreia7/bof3-previews)
  owns visual previews, [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks) owns
  pack sources, and [bof3-mods](https://github.com/raulcorreia7/bof3-mods) owns released
  packs. Mods target [bof3-enhanced](https://github.com/raulcorreia7/bof3-enhanced).

## Engineering and craft rules

- Fix root causes instead of adding workarounds, shims, or compatibility layers; leave
  zero debt, slop, or duplication in touched areas.
- Follow Doom Generic portability: isolate platform and OS calls behind shallow
  interfaces with deep implementations, keep engine code portable, and target CCN
  `<= 15` with a hard maximum of 25.
- Follow Fix Your Timestep discipline: use a fixed simulation step with explicit
  interpolation, and verify determinism under UBSan and ASan builds where available.
- Ablate aggressively: delete dead code, redundant scripts or wrappers, duplicate checks,
  and low-value or tautological tests. Keep tests lean, deterministic, behavioral, and
  tied to real gates.
- Preserve 0-LSB retail parity with `bof3-decomp` `main` (428/428 PS1 SHA-1) and clean
  scene transitions. Keep UI/HUD/menus entirely 1:1 to retail BOF3 behavior, look, sound,
  and feel, including navigation, cursor cadence, authentic SPU SFX, real disc textures,
  and CLUTs; layer modern capabilities cleanly on top only where the port exposes them.
- Prefer C/C++ standard facilities, vendored libraries, CMake, Ninja, `mold`/`lld`,
  `ccache`, `rg`, `fd`, and `ast-grep` over custom wrappers. Prefer CLI flags and Make
  variables over new environment variables when adding configuration.
- Never commit game data, disc images, extracted assets, build output, or local paths.
  Keep prose present tense with sentence-case headings, one fact per home, and no
  changelog or last-updated sections.

## Previewing changes and PR previews

- Visual, rendering, shader, lighting, shadow, water, spell, sprite, UI, or asset changes
  use the shared [bof3-previews](https://github.com/raulcorreia7/bof3-previews)
  workbench, never `bof3-status`.
- Add media under `public/previews/` and declare tracks in `public/previews/site.json`
  and `public/previews/catalog.json` (`schema: 1`, `share.summary`, `share.og`, and
  declarative `repro` steps). Preview changes are pure data with zero code edits to the
  workbench.
- In `bof3-previews`, run `make preview` for the local gallery and
  `make preview-pr PR=<N>` to inspect a pull request bundle. Link the live track and
  reproduction steps in the pull request.
- Preview MP4s are 6-12 second full-arc clips at `>= 1280x720`: Before lead-in, During
  effect and impact, then After with reaction and settle, `<= 8 MB`, `+faststart`
  H.264/AAC with authentic captured game audio only, plus lossless WebP stills and 2x
  crops and zero redundant GIFs.

## Worktrees, gates, privacy, and commits

- Work in a topic branch and worktree outside `/tmp` (`git worktree add
  ../bof3-classic-<topic> -b <topic>`), set `core.fsmonitor=false`, and never edit shared
  `main` or `enhanced` checkouts as a workspace.
- Shift left with the narrowest local gates: run `make format CHECK=1`, `make check-fast`,
  and `make preflight` before pushing; run `make check` for parity, header, lint, and test
  coverage. Report verification caveats honestly and keep CI aligned with these commands.
- Group related edits into one consolidated pull request. Route visual, UI, and
  adversarial QA through Astra.
- Public privacy boundary: never commit or name game data, disc images, extracted assets,
  local filesystem paths, home directories, retail disc paths, or private repositories and
  runner names. Author commits naturally as the repository owner with no AI co-author
  trailers, no em or en dashes, and no spaced double-hyphen separators. Never amend,
  force-push, or rewrite history.
