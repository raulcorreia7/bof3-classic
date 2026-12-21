# Contributing to Classic

Classic is the faithful 1:1 PlayStation port of *Breath of Fire III* (US, `SLUS-00422`).

## Workspace and branches

- Work in your own topic branch and Git worktree, not in a shared checkout of `main` or
  `enhanced`:

  ```sh
  git worktree add ../bof3-classic-<topic> -b <topic>
  ```

- Keep `third_party/bof3-decomp` read-only for Classic work. Retail game fixes belong in
  `bof3-decomp` `main` via pull request first, then sync through `bof3-decomp` `enhanced` into
  Classic and Enhanced.
- Mods target Enhanced, not Classic. Pack sources live in `bof3-modpacks` and public releases in
  `bof3-mods`.
- Before pushing, run `make format CHECK=1`, `make build`, `make lint`, and `make test` (or the
  narrower check for your platform/docs change), and report the commands you ran.

## Release cadence

Accumulate user-visible changes and cut substantial releases when a meaningful batch is ready.
Avoid one-change minor or patch releases unless urgent (security, data loss, or a critical
regression). Keep versions and changelogs coherent per repository.

## Engineering rules

- Keep module boundaries explicit and one-directional; no hidden cross-layer calls or shared
  mutable globals.
- Prefer shallow interfaces over deep implementations: small stable contracts, data-first
  inputs, private details, and composition over inheritance.
- Keep modules small and cohesive; remove dead code and boilerplate instead of adding layers.
- Make subsystems composable and replaceable at named seams (hooks, adapters, registries, data
  surfaces), not by special-casing callers.
- Model lifecycle and mode changes with explicit state machines and data tables, not scattered
  boolean flags.
- Design extension points with validation, compatibility rules, and plain errors; use simple
  domain-facing names without unnecessary `Bof3`/`BOF3_` prefixes; test observable behavior with
  small deterministic tests.
- Never commit game data, disc images, extracted assets, local paths, or build output.
