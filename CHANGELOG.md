# Classic changelog

## 0.1.0-rc.2 · 2026-12-13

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
