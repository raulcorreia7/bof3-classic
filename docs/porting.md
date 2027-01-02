# Porting Classic

Classic separates game logic from OS code with a small two-method porting interface inspired by
`doomgeneric`. You can bring Classic up on a new OS, handheld, web target, or test harness without
SDL3 or a GPU driver, then upgrade to hardware rendering when needed.

## Layers

Dependencies flow downward. The `base`, `console`, `runtime`, `bof3_raster`, and `platform.h`
layers never include SDL3, and `arch_rules.txt` enforces these boundaries
(`ripwire . --arch=arch_rules.txt`).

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
  as `game.so`, `game.dylib`, or `game.dll`; with `-DBOF3_STATIC_GAME_MODULE=ON` (and on Android)
  it links directly into the executable or app library.
- `platform` (`src/platform/`): zero-SDL `IGenericPort` and `IPlatform` interfaces
  (`platform.h`), `bof3_raster` CPU rasterizer, optional SDL3 backend (`sdl_platform.h`), input,
  audio, video renderers, and Android disc bridge.
- `app` (`src/app/classic/`): CLI flags, `classic.cfg`, disc selection, `PacedLoop`, and
  `classic::Session`.

## Tier 1: minimal `IGenericPort` seam

`host::IGenericPort` (`src/platform/platform.h`) needs only two methods:

- `DrawFrame(const host::FrameView& frame)`: receives each completed frame as 32-bit `XRGB8888`
  pixels (`width`, `height`, `display_on`, `display_aspect`, and `xrgb8888`, which is `nullptr`
  when `display_on` is `false`).
- `PollInput()`: returns the 16-bit digital PlayStation button mask from `src/console/pad_bits.h`.

Optional overrides on `IGenericPort` let you hook up events, audio, pacing, and status without
switching interfaces: `PumpEvents()`, `PushAudio()`, `SleepNs()`, `IsVsyncActive()`, `IsPaused()`,
`ConsumeClockReset()`, and `Name()`.

Pass your port to `host::CreateGenericPlatform(port)` to get a `host::IPlatform` backed by the
zero-SDL CPU rasterizer (`bof3_raster`). Drive the loop with `classic::Session`
(`src/app/classic/pacer.h`): `StepVBlank()` runs one PlayStation frame, `Tick()` runs a paced step,
`Run()` runs until exit, and `ResetClock()` resets timing after a pause.

```cpp
#include "app/classic/pacer.h"
#include "platform/platform.h"

class MyPort final : public host::IGenericPort
{
public:
    void DrawFrame(const host::FrameView& frame) override
    {
        if (frame.display_on && frame.xrgb8888 != nullptr)
        {
            BlitXrgb8888(frame.xrgb8888, frame.width, frame.height, frame.display_aspect);
        }
    }

    std::uint16_t PollInput() override { return ReadButtonsAsPsxMask(); }
};

void RunClassic(machine::Machine& machine)
{
    MyPort port;
    auto platform = host::CreateGenericPlatform(port);
    classic::Session session(machine, *platform);
    session.Run();
}
```

### Zero-SDL and static builds

Two CMake options control platform and module linking:

| Option                         | Default | Effect                                                                |
| ------------------------------ | ------- | --------------------------------------------------------------------- |
| `-DBOF3_PLATFORM_SDL=OFF`      | `ON`    | Builds without SDL3 using `bof3_raster` and `CreateGenericPlatform`.  |
| `-DBOF3_STATIC_GAME_MODULE=ON` | `OFF`   | Links `src/game` statically into the host binary (no dynamic loader). |

When `BOF3_PLATFORM_SDL=OFF`, the build skips SDL3 completely and links against the standalone
`bof3_raster` static target. The `classic_test` suite supports both `BOF3_PLATFORM_SDL=ON` and
`BOF3_PLATFORM_SDL=OFF`.

## Tier 2: full `host::IPlatform` seam

For hardware-accelerated video, custom audio buffering, or native windowing, implement
`host::IPlatform` (`src/platform/platform.h`). On desktop and Android,
`host::CreateSdlPlatform(const PlatformConfig&, std::string&)` (declared in
`src/platform/sdl_platform.h`) provides the built-in SDL3 implementation.

| Method        | Role                                                               |
| ------------- | ------------------------------------------------------------------ |
| `Video()`     | Returns the `psx::IVideo` implementation                           |
| `PumpFrame()` | Polls window, OS, and hotplug input events for the current frame   |
| `PollPad1()`  | Returns the 16-bit digital PlayStation button mask for port 1      |
| `PushAudio()` | Submits per-VBlank 44.1 kHz stereo S16 PCM samples to audio output |
| `Present()`   | Presents the completed frame to the display                        |

Helper methods support pacing and lifecycle: `RendererName()`, `IsDriverVsyncActive()`,
`IsPaused()`, `ConsumeClockReset()`, and `SleepNs()`.

For storage outside standard POSIX/Win32 file paths, implement `psx::IDiscSource`
(`src/console/cdrom/disc.h`) and `psx::ICardStore` (`src/console/memcard.h`).

All game state and authentic 1x PlayStation timing live inside `console` and `runtime`. Replacing
the platform seam leaves the game module untouched.

## Session and module lifetime

Keep the disc, video backend, and loaded game module alive until the machine shuts down.
The host can exit while the game waits for a VBlank. Destroying a suspended guest fiber does
not unwind its C++ stack, so the console owns the logo movie buffers across those waits.
The native module retains slot overrides and initial state across resets and frees both on
unload. On Linux the module uses the executable's exported C++ runtime.

## Pure C++23 software rasterizer

The `bof3_raster` target (`src/platform/video/psx_raster.h`, `host::PsxRasterizer`) implements
`psx::IVideo` in standard C++23 with zero SDL3 dependencies. It owns a 1024x512 16-bit VRAM buffer
and renders PlayStation primitives on the CPU.

To drive it directly:

1. Forward `psx::IVideo` calls to `PsxRasterizer`.
2. Call `ScanoutXrgb8888(dst, pitch_bytes)` once per frame to fill a 32-bit `XRGB8888` buffer
   (320x240 by default; check `GetFrameInfo()` for 256, 512, or 640x480 modes).
3. Scale to your display using `DisplayAspect()` for the original console aspect ratio.

## Built-in SDL3 renderers

`CreateSdlHostVideo` in `src/platform/video/sdl_presenter.cpp` picks a renderer using
`ResolveRendererFallbackPlan` (`src/platform/video/video.h`):

- `vulkan` (`src/platform/video/gpu_sdl3.cpp`): GPU-accelerated
  PlayStation renderer on SDL3's GPU API with SPIR-V shaders from `src/platform/video/shaders/`.
  Tries Vulkan 1.1 then 1.0, with and without anisotropy.
- `opengles` (`src/platform/video/sdl_presenter.cpp`): runs `PsxRasterizer` on the CPU and uploads
  the framebuffer to an SDL `opengles2` texture. Rejects silent fallback to SDL's software driver.
- `software` (`src/platform/video/sdl_presenter.cpp`): runs `PsxRasterizer` on the CPU and presents
  through SDL's `software` renderer without a GPU driver.

In `auto` mode, Classic tries `vulkan`, then `opengles`, then `software`.

## Concrete SDL3 subsystems

The SDL3 implementation of `IPlatform` composes two helpers:

- `host::AudioOut` (`src/platform/audio/audio_out.h`): opens the 44.1 kHz stereo S16 stream,
  primes startup buffering, pushes samples with `PushSamples()`, reports `QueuedMs()` and
  `DrcRatio()`, and uses `ComputeAudioRateRatio()` with a 4 ms deadband around the target fill.
- `host::PadInput` (`src/platform/input/pad_input.h`): processes SDL events via `OnEvent()`,
  reports port 1 via `PollPort1()`, and provides `TouchPointToPadBit()` and
  `MapAnalogStickToDpad()`.

## Porting checklist

1. Confirm `src/base`, `src/console`, `src/runtime`, and `bof3_raster` build with your C++23
   toolchain (test with `-DBOF3_PLATFORM_SDL=OFF`).
2. Implement `IDiscSource` and `ICardStore` if your target lacks standard POSIX/Win32 file paths.
3. Implement `host::IGenericPort` (`DrawFrame` and `PollInput`), wrap it with
   `host::CreateGenericPlatform`, and drive it with `classic::Session`.
4. Override `PushAudio()` for 44.1 kHz stereo S16 sound and `PumpEvents()` if your platform needs
   an explicit event pump.
5. Move to a full `host::IPlatform` implementation only when you need custom GPU rendering or
   native windowing.
