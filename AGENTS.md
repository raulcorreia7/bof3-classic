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
- Keep boundaries explicit, interfaces shallow, modules small and cohesive, and subsystems
  composable and replaceable at named seams. Use explicit state machines/data tables, validate
  extension points, use simple domain names without unnecessary `Bof3`/`BOF3_` prefixes, and
  test observable behavior deterministically.
- Never commit game data, disc images, extracted assets, build output, or local paths.
