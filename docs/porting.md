# Porting Classic

This guide maps Classic's layers and platform seams so you can port it to a new OS or handheld, or
swap a single subsystem without touching game code.

## Layers

Dependencies flow strictly downward. The console and core layers never include SDL3, and
`arch_rules.txt` enforces these boundaries (`ripwire . --arch=arch_rules.txt`).

```mermaid
flowchart LR
    app["app (src/app/classic)"] --> runtime["runtime (src/runtime)"]
    app --> platform["platform (src/platform)"]
    runtime --> console["console (src/console)"]
    platform --> console
    console --> base["base (src/base)"]
    game["game (src/game, loaded module)"] --> runtime
    game --> console
    game --> base
```

- `base` (`src/base/`): OS wrappers, files, logging, endianness, bit helpers, and strings.
- `console` (`src/console/`): PlayStation bus, CD-ROM, GPU interface, kernel, PsyQ ABI headers,
  memory cards, and SPU audio.
- `runtime` (`src/runtime/`): game-module loader and `Machine` loop.
- `game` (`src/game/`): native game module built from `third_party/bof3-decomp`. On desktop it loads
  as `game.so`, `game.dylib`, or `game.dll`; on Android it links directly into the app library.
- `platform` (`src/platform/`): `IPlatform` entry point, SDL3 backend, input, audio, video
  renderers, and Android disc bridge.
- `app` (`src/app/classic/`): CLI flags, `classic.cfg`, disc selection, and the main paced loop.

## Platform seam

Classic uses a small DOOM-style platform interface, `host::IPlatform`, defined in
`src/platform/platform.h`. On desktop and Android, `host::CreateSdlPlatform(const PlatformConfig&,
std::string&)` constructs the SDL3 implementation.

The five core loop methods mirror a classic console port loop:

| Method        | Role                                                                |
| ------------- | ------------------------------------------------------------------- |
| `Video()`     | Returns the `host::IHostVideo` (`psx::IVideo`) implementation       |
| `PumpFrame()` | Polls window, OS, and hotplug input events for the current frame    |
| `PollPad1()`  | Returns the 16-bit digital PlayStation button mask for port 1       |
| `PushAudio()` | Submits per-VBlank 44.1 kHz stereo S16 PCM samples to audio output  |
| `Present()`   | Presents the completed frame to the display                         |

Five lightweight helper methods support pacing and lifecycle: `RendererName()`,
`IsDriverVsyncActive()`, `IsPaused()`, `ConsumeClockReset()`, and `SleepNs()`.

For storage outside standard POSIX/Win32 file paths, implement `psx::IDiscSource`
(`src/console/cdrom/disc.h`) and `psx::ICardStore` (`src/console/memcard.h`).

All game state and authentic 1x PlayStation timing live inside `console` and `runtime`. Replacing
the platform seam keeps the game module untouched.

## Pure C++23 software rasterizer

`src/platform/video/psx_raster.h` (`host::PsxRasterizer`) implements `psx::IVideo` in pure standard
C++23 with zero SDL3 dependencies (enforced by `arch_rules.txt`). It owns a 1024x512 16-bit VRAM
buffer and draws PlayStation primitives on the CPU.

To bring Classic up on a new display API or handheld screen:

1. Forward `psx::IVideo` calls to `PsxRasterizer`.
2. Call `ScanoutXrgb8888(dst, pitch_bytes)` once per frame to fill your framebuffer with 32-bit
   `XRGB8888` pixels (320x240 by default; check `GetFrameInfo()` for 256/512/640x480 modes).
3. Copy or scale that buffer to the screen using `DisplayAspect()` for console aspect ratio.

## Built-in renderers

`CreateVideoBackend` in `src/platform/video/sdl_presenter.cpp` chooses a renderer using
`ResolveRendererFallbackPlan` (`src/platform/video/video.h`):

- `vulkan` (`src/platform/video/gpu_sdl3_video.cpp`, `gpu_sdl3_draw.cpp`): GPU-accelerated
  PlayStation renderer built on SDL3's GPU API with SPIR-V shaders from
  `src/platform/video/shaders/`. Tries Vulkan 1.1 then 1.0, with and without anisotropy.
- `opengles` (`src/platform/video/sdl_presenter.cpp`): runs `PsxRasterizer` on the CPU and uploads
  the output to an SDL `opengles2` renderer texture on any platform with OpenGL ES support. Rejects
  silent fallback to SDL's software driver.
- `software` (`src/platform/video/sdl_presenter.cpp`): runs `PsxRasterizer` on the CPU and presents
  through SDL's `software` renderer. Needs no GPU driver.

In `auto` mode, Classic tries `vulkan`, then `opengles`, then `software`.

## Concrete SDL3 subsystems

The SDL3 implementation of `IPlatform` composes two small concrete helpers:

- `host::AudioOut` (`src/platform/audio/audio_out.h`): opens the 44.1 kHz stereo S16 stream,
  primes startup buffering, pushes samples with `PushSamples()`, exposes `QueuedMs()` and
  `DrcRatio()`, and uses `ComputeAudioRateRatio()` with a 4 ms deadband around the target fill.
- `host::PadInput` (`src/platform/input/pad_input.h`): processes SDL events via `OnEvent()`,
  reports port 1 via `PollPort1()`, and provides `TouchPointToPadBit()` and
  `MapAnalogStickToDpad()`.

## Porting checklist

1. Confirm `src/base`, `src/console`, and `src/runtime` compile with your target's C++23 toolchain.
2. Provide `IDiscSource` and `ICardStore` if your platform lacks standard POSIX/Win32 file paths.
3. Implement `host::IPlatform` in a new file alongside `src/platform/platform.h`.
4. Start video bring-up with `PsxRasterizer` and `ScanoutXrgb8888`.
5. Wire 44.1 kHz stereo S16 audio and the 16-bit pad mask from `src/console/pad_bits.h`.
