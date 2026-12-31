<!-- Title: a conventional subject, such as `fix: ...` or `docs: ...`. -->

## What

<!-- One or two sentences in the present tense: what changes. -->

## Why

<!-- One sentence: why the change is needed. -->

## Links

<!-- Related issues, discussions, or bof3-previews track URLs. -->

## How to reproduce

<!-- Concrete commands, inputs/outputs, or config snippets to reproduce or exercise the change. Write N/A if internal-only. -->

## How to contribute

<!-- Relevant docs, test targets, or review guidance for contributors touching this area. -->

## Visual Proof

<!-- Matched before/after lossless WebP stills, 2x crops, and compact >=1280x720 +faststart H.264/AAC MP4 clips (<=3.5 MB, real --audio-out engine audio or -an when silent, zero GIFs) published to bof3-previews. Write N/A (non-visual: <reason>) otherwise. -->

## Verification and numbers

<!-- Exact commands run and empirical metrics (test counts, build/bench timings, ripwire quality-delta, memory, or size deltas). -->

## Checks

- [ ] `make doctor` and `make format-check` pass.
- [ ] `make build`, `make headers`, and `make test` pass (or `make check`).
- [ ] No private paths, game data, or disc assets are committed.
- [ ] `CHANGELOG.md` and docs are updated when behavior changes.
