# bof3-classic agent guide

Native 1:1 PlayStation port of Breath of Fire III (US, `SLUS-00422`). Builds `bof3-classic` and
the game module (`game.so`, `game.dylib`, or `game.dll`) from pinned `third_party/bof3-decomp`,
`third_party/psyz`, `third_party/SDL`, and vendored `third_party/minicoro`. No mod loader or
scripting lives here. Read [README.md](README.md), [CONTRIBUTING.md](CONTRIBUTING.md), and
[docs/porting.md](docs/porting.md).

## Verification

- `make setup` and `make doctor` for submodules and tools; `make dev`, `make test-dev`,
  `make release`, and `make run DISC=<cue>` for local builds.
- `make format CHECK=1`, `make check-fast`, `make preflight`, and `make check`.
- Renderer modes: `auto`, `vulkan`, `opengles`, `software`. CPU modes differ in shading and timing.

## Boundaries

- Keep `third_party/bof3-decomp` read-only. Land retail fixes in `bof3-decomp` `main` first.
- Preserve 0-LSB retail parity with `bof3-decomp` `main` (428/428 PS1 SHA-1) and 1:1 UI, HUD,
  menus, sound, disc textures, and CLUTs.
- Keep the `arch_rules.txt` layer DAG. CCN soft <= 15, hard <= 25. Use a fixed simulation step
  with explicit interpolation.
- Scope: `bof3-status` owns status/charts, `bof3-previews` owns visual previews,
  `bof3-modpacks` owns pack sources, and `bof3-mods` owns releases. Mods target `bof3-enhanced`.
- Visual changes use the `bof3-previews` pure-data workbench. Preview clips are 6-12s,
  `>= 1280x720`, `<= 8 MB`, H.264/AAC with `+faststart`.
- Never commit game data, disc images, extracted assets, build output, or local paths.
- Work in a topic branch and worktree outside `/tmp` with `core.fsmonitor=false`; never edit
  shared `main` or `enhanced`. No AI co-author trailers, em/en dashes, or spaced `--` in prose.

## Style

- Write plain, concise text in docs, comments, and PRs. Skip filler and unnecessary jargon; use exact domain terms when they add precision.
