# Contributing to Classic

Classic is the native 1:1 PlayStation port of *Breath of Fire III* (US, `SLUS-00422`).

## Workspace and branches

- Work in your own topic branch and Git worktree, not in a shared checkout of `main` or `enhanced`:

  ```sh
  git worktree add ../bof3-classic-<topic> -b <topic>
  ```

- Keep `third_party/bof3-decomp` read-only here. Submit retail game fixes to `bof3-decomp` `main`
  first, then sync them through `bof3-decomp` `enhanced`.
- Mods target Enhanced, not Classic. Pack sources live in `bof3-modpacks` and releases in
  `bof3-mods`.
- Before pushing, run `make check-fast` (formatting, shaders, architecture rules, and Android tests)
  and `make preflight` (adds `linux-dev` build, tests, and changed-file `clang-tidy`). Report the
  commands you ran.

## Release cadence

Batch user-visible changes into substantial releases. Avoid one-change minor or patch releases
unless urgent (security, data loss, or a critical regression).

## Engineering rules

- Keep module boundaries explicit and one-directional; `arch_rules.txt` checks the layer DAG.
- Prefer small, shallow interfaces over deep hierarchies; compose instead of inheriting.
- Keep modules focused; delete dead code and boilerplate instead of adding layers.
- Isolate subsystems behind named seams (see [docs/porting.md](docs/porting.md)) instead of
  special-casing callers.
- Model modes and lifecycles with explicit enums and tables, not scattered booleans.
- Keep names short and domain-facing without unnecessary `Bof3`/`BOF3_` prefixes.
- Write small, deterministic tests for observable behavior.
- Never commit game data, disc images, extracted assets, local paths, or build output.
