# Porting Classic

This guide maps Classic's layers and host seams so you can port it to a new OS or handheld, or swap a
single subsystem without touching game code.

## Layers

Dependencies flow strictly downward. The console and core layers never include SDL3, and
`arch_rules.txt` enforces these boundaries (`ripwire . --arch=arch_rules.txt`).

```mermaid
flowchart LR
    app["app (src/app/classic)"] --> runtime["runtime (src/runtime, src/api/runtime)"]
    app --> platform["platform (src/platform)"]
    runtime --> console["console (src/console)"]
    platform --> console
    console --> base["base (src/base)"]
    game["game (src/game, loaded module)"] --> runtime
    game --> console
    game --> base
```

- `base` (`src/base/`): OS wrappers, files, logging, math, RAII helpers, strings, and tracing.
- `console` (`src/console/`): PlayStation bus, CD-ROM, GPU interface, kernel, PsyQ ABI headers,
  memory cards, and SPU audio.
- `runtime` (`src/runtime/`, `src/api/runtime/`): game-module loader and `Machine` loop.
- `game` (`src/game/`): native game module built from `third_party/bof3-decomp`. On desktop it loads
  as `game.so`, `game.dylib`, or `game.dll`; on Android it links directly into the app library.
- `platform` (`src/platform/`): SDL3 window, input, audio, video renderers, and Android disc bridge.
- `app` (`src/app/classic/`): CLI flags, `classic.cfg`, disc selection, and the main paced loop.

## Host seams

To bring Classic up on a new platform, implement or adapt these five small interfaces:

| Seam                       | File path                       | Responsibility                                                 |
| -------------------------- | ------------------------------- | -------------------------------------------------------------- |
| `IHostVideo`               | `src/platform/video/video.h`    | Extends `psx::IVideo` with `Present`, resize, and lifecycle    |
| `IAudioOut`                | `src/platform/audio/audio_out.h`| Opens device, pushes per-VBlank stereo PCM, handles pause      |
| `IPadInput`                | `src/platform/input/pad_input.h`| Returns the digital PlayStation button bitmask for port 1      |
| `Host` functions           | `src/platform/window/host.h`    | Window lifecycle, event pump, dialogs, config dir, frame pacer |
| `IDiscSource`/`ICardStore` | `src/console/cdrom/disc.h`, `src/console/memcard.h` | Disc sector reads and 128 KiB memory card storage |

All game state and timing live inside `console` and `runtime`. Replacing any seam keeps the game
module untouched.

## Pure C++23 software rasterizer

`src/platform/video/psx_raster.h` (`host::PsxRasterizer`) implements `psx::IVideo` in pure standard
C++23 with zero SDL dependencies (enforced by `arch_rules.txt`). It owns a 1024x512 16-bit VRAM
buffer and draws PlayStation primitives on the CPU.

To put Classic on a new display API or handheld screen:

1. Forward `psx::IVideo` calls to `PsxRasterizer`.
2. Call `ScanoutXrgb8888(dst, pitch_bytes)` once per frame to fill your framebuffer with 32-bit
   `XRGB8888` pixels (320x240 by default; check `GetFrameInfo()` for 256/512/640x480 modes).
3. Copy or scale that buffer to the screen using `DisplayAspect()` for console aspect ratio.

## Built-in renderers

`CreateVideoBackend` in `src/platform/video/sdl_presenter.cpp` chooses a renderer using
`ResolveRendererFallbackPlan`:

- `vulkan` (`src/platform/video/gpu_sdl3_device.cpp`, `gpu_sdl3_draw.cpp`, `gpu_sdl3_present.cpp`,
  `gpu_sdl3_vram.cpp`): GPU-accelerated PlayStation renderer built on SDL3's GPU API with SPIR-V
  shaders from `src/platform/video/shaders/`. Tries Vulkan 1.1 then 1.0, with and without
  anisotropy.
- `opengles` (`src/platform/video/sdl_presenter.cpp`): runs `PsxRasterizer` on the CPU and uploads
  the output to an SDL `opengles2` renderer texture on any platform with OpenGL ES support. Rejects
  silent fallback to SDL's software driver.
- `software` (`src/platform/video/sdl_presenter.cpp`): runs `PsxRasterizer` on the CPU and presents
  through SDL's `software` renderer. Needs no GPU driver.

In `auto` mode, Classic tries `vulkan`, then `opengles`, then `software`.

## Porting checklist

1. Confirm `src/base`, `src/console`, and `src/runtime` compile with your target's C++23 toolchain.
2. Provide `IDiscSource` and `ICardStore` if your platform lacks standard POSIX/Win32 file paths.
3. Implement `IHostVideo` (start with `PsxRasterizer` + `ScanoutXrgb8888` for fast bring-up).
4. Implement `IAudioOut` (44.1 kHz stereo S16 PCM) and `IPadInput` (16-bit mask from
   `src/console/pad_bits.h`).
5. Adapt `src/platform/window/host.h` for window events, quit handling, and frame pacing.
