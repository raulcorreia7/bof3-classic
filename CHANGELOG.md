# Classic changelog

## Unreleased

- Classic now loads the game as a separate shared library (`game.so`, `game.dylib` or `game.dll`)
  beside the executable.
- Fixed area setup in areas whose setup data continues past its first array
  (areas 003, 015, 026, 037, 045, 050 and 094).
- Fixed music looping (sequence controllers 64, 98 and 99) and SPU sound bank DMA tail uploads.
- Fixed memory card writes so a write that cannot be stored whole fails cleanly and leaves the
  existing card unchanged.
- Controllers plugged in during play open one per frame, even if an open fails.
- Added MIT license, refreshed notices, MSVC build support, and offline builds from pinned
  submodules plus vendored minicoro.

## 0.1.1 · 2026-12-13

- Re-release with the Breath of Fire III decompilation pinned to `2d653ef`,
  superseding the 0.1.0 tag's `2e01a27` pin (writable native encounter rates).
  No other changes.

## 0.1.0 · 2026-12-13

- First stable release. Bumped pinned dependencies: Breath of Fire III decompilation
  to `2d653ef` (14 commits past the RC2 pin, including the `platform/` SDK header
  layout and writable native encounter rates), SDL3 to 3.4.22 and minicoro to
  `02dad0f`. PsyZ stays at `00fb42e`, its newest revision. The binary now reports
  version `0.1.0` instead of `0.1.0-rc.2`.
- Inherits the RC2 changes below.

## 0.1.0-rc.2 · 2026-12-13

- Fixed a crash when the save diary fills all 64 bytes of the card title. The Linux
  check covered creating a second slot, restarting, loading and overwriting it on
  software and Vulkan renderers.
- Fixed a crash when the Windows logger shut down after the renderer.
- The loading pause after the logo is shorter. Set `BOF3_RETAIL_TITLE_TIMING=1`
  to keep the original loading pace. The movie and title animation play at normal speed.
- Classic now tries Vulkan first and falls back to CPU rendering through SDL if Vulkan
  cannot start. Set `BOF3_RENDERER=software` to skip the Vulkan check.
- The experimental software renderer draws the game and plays the opening video.
  Shading and timing can differ from a console. Older CPUs may struggle to keep up.
- Both renderers reached the new-game name screen on Linux x64. The Windows x64 build
  reached the title screen with software rendering under Wine. A full playthrough
  and tests on older physical hardware remain outstanding.

## 0.1.0-rc.1 · 2026-12-13

- Classic builds from a standalone C++23 source tree with pinned public dependencies.
- The desktop launcher accepts a US CUE, a raw Mode 2 data track or an extracted disc folder.
- The Linux and Windows x64 builds use standard controls, a 4:3 view and native memory cards.
- The current video backend needs Vulkan. Timing, sound and video can differ from a console.
  The opening has been tested. Full campaign coverage is still in progress.
