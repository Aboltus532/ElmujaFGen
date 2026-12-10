# ElmujaFGen

**English** · [Русский](README.ru.md)

A frame generation overlay for Windows games, in the spirit of Lossless Scaling: ElmujaFGen captures
the game window and shows it — with generated in-between frames — in its own window on top of the game.

**Nothing is injected into the game process**: no DLLs, no hooks, no memory reading, no file changes.
Capture uses standard Windows APIs (DXGI Desktop Duplication or Windows Graphics Capture).

> **Status: early development (stage 4 of 6).** The generated frame is built by **optical flow**
> (compute shaders, works on any DirectX 11 GPU): every pixel is taken from where it moved in the two
> neighbouring game frames, so moving objects no longer ghost. The **HUD** (crosshair, minimap, text) stays
> in place instead of floating with the background, and **scene cuts** (camera cuts, loading screens,
> menus) are detected — the previous frame is repeated instead of a garbled in-between frame.

| Stage | What | Status |
|---|---|---|
| 1 | Capture → 1:1 overlay → added-latency measurement | done |
| 2 | Duplicate-frame filter, **x2** mode (blend), output pacing, GPU timestamps to CSV | done |
| 3 | Optical flow (compute shaders) + interpolation | done (NVIDIA Optical Flow hardware path: planned) |
| 4 | HUD mask, scene-cut detection | done |
| 5 | Pacing, VRR / G-Sync, x2 / x3 | next |
| 6 | Settings UI, profiles, profiling and optimization | planned |

> **Disclaimer.** ElmujaFGen does not touch the game process, but it is unsigned test software:
> use it at your own risk. No guarantee is given about how any anti-cheat treats it.

## Requirements

- Windows 10 version 2004 or newer, or Windows 11 (x64).
- A DirectX 11 GPU (NVIDIA, AMD, Intel). Developed and tested on an RTX 3070 Ti, 1080p 75 Hz.
- The game in **borderless windowed** mode. Exclusive fullscreen is not supported.

## Usage

1. Download `ElmujaFGen-<version>.zip` from [Releases](../../releases), unpack it to a normal folder
   (e.g. `C:\ElmujaFGen`) and run `ElmujaFGen.exe`. The exe is not signed, so Windows SmartScreen may warn
   you: *More info → Run anyway*.
2. A tray icon appears. Switch to the game and press **Ctrl+Alt+F** — the overlay covers the game window.

| Hotkey | Action |
|---|---|
| Ctrl+Alt+F | start on the active window / stop |
| Ctrl+Alt+O | show / hide the stats panel |
| Ctrl+Alt+G | frame generation x2 ↔ 1:1 output (on the fly) |

Tray menu (right click): capture method (DDA / WGC), click-through overlay, per-frame CSV log,
frame generation, test scene, logs folder, exit. Settings are stored in `settings.json` next to the exe,
logs in the `logs` folder.

### Stats panel

- **Game** — new game frames per second received from capture (duplicates are filtered out; how many —
  in parentheses).
- **Output** — frames per second ElmujaFGen shows. With x2 ≈ 2 × Game; in 1:1 mode ≈ Game.
- **Generation x2** — generated frames per second, or why generation is paused. x2 needs room for an extra
  frame between two game frames: the game must not be faster than ~1/1.8 of the refresh rate
  (**up to ~41 FPS at 75 Hz**, ~33 at 60 Hz, ~80 at 144 Hz). Faster games are shown 1:1 for now.
- **Added latency** — how much later a real game frame reaches the screen than it would without ElmujaFGen:
  `capture` (DWM → our thread) + `wait` (our thread → Present) + `to screen` (Present → display).
  In 1:1 mode about one refresh period (~13 ms at 75 Hz). With x2, **half the game frame interval** is added
  on top: the generated frame is shown first, so the real one is held back (game at 30 FPS → +16.7 ms).
  Every "between two frames" generator works this way. A `~` means the `to screen` part is estimated.
- **Scene cuts** — how many times since the start the frames were too different to interpolate
  (the previous frame was repeated instead).
- **GPU** — GPU time per generated frame (luma pyramid + HUD mask + optical flow in both directions +
  scene-cut check + interpolation), the average over all presented frames, and the stats panel.

Tips to reduce the game's own latency: enable NVIDIA Reflex in the game if available (or set Low Latency
Mode = Ultra in the NVIDIA Control Panel), turn off in-game VSync (in borderless mode there is no tearing
anyway), and cap the game's FPS a bit below what your GPU sustains.

## Self-test (no game needed)

Opens a test scene, captures it and writes the result to `logs\elmujafgen.log` (`SELF-TEST RESULT` lines).
**The monitor must be on**; don't touch the mouse or windows during the test — it captures the whole screen.
The scene runs as a separate process (`--scene-only`, log in `logs\testscene.log`), just like a real game.

```powershell
.\ElmujaFGen.exe --selftest 8 --capture dda
```
```powershell
.\ElmujaFGen.exe --selftest 8 --capture wgc --mode x2 --test-fps 30
```

The release zip also contains `selftest.cmd`, which runs both checks and opens the log.

### Interpolation quality test

`--flow-test [WxH]` needs no game, no capture and no window. It renders the test scene at times t0 and t0+Δ
(frames A and B) and a **reference** frame at t0+Δ/2, builds the generated frame and compares it with the
reference (PSNR, higher is better) — next to simple blending and to repeating frame A — separately for
moving pixels and for the HUD. Before each case it feeds 10 earlier frames, so the HUD mask has a history,
as in a real session. It also checks scene-cut detection: 4 real cuts (a different "location" of the scene)
must be found, 16 normal frame pairs must not. GPU time per stage is measured too. Results go to
`logs\flowtest.log`, the frames of the first case to `logs\flowtest_*.png`.

```powershell
.\ElmujaFGen.exe --flow-test 2560x1440
```

On an RTX 3070 Ti (16 cases at 30 and 20 game FPS; the test scene pans its background at ~8 px per frame
and has a static HUD — minimap, text lines, crosshair):

| Resolution | Moving pixels: flow / blend / repeat | HUD areas | Scene cuts found | False cuts | GPU per generated frame |
|---|---|---|---|---|---|
| 1920×1080 | 27.7 / 15.2 / 12.9 dB | 36.3 dB | 4 of 4 | 0 of 16 | 1.3 ms |
| 2560×1440 | 27.9 / 15.3 / 13.1 dB | 35.4 dB | 4 of 4 | 0 of 16 | 2.3 ms |

Without the HUD mask the HUD areas score 33.3 dB (the crosshair falls apart over the panning background).

| Option | Meaning |
|---|---|
| `--selftest N` | run the self-test for N seconds and exit (exit code 0 = OK) |
| `--capture dda\|wgc`, `--mode x1\|x2`, `--click-through on\|off` | override settings |
| `--test-scene`, `--test-fps F` | open the test scene / set its frame rate |
| `--test-gpu-load N` | synthetic GPU load in the test scene (N × 64 MB copies per frame) |
| `--interp blend` | build the generated frame by blending instead of optical flow (for comparison) |
| `--flow-test [WxH]` | interpolation quality test (see above) |
| `--diag-dump` | save one generated frame and both neighbours to `logs\dump_*.png` |
| `--diag-gpu` | measure when the GPU actually finished our work (`gpu_done_ms` in the CSV) |
| `--gpu-priority off` | don't raise ElmujaFGen's GPU scheduling priority (for comparison) |
| `--diag-no-exclude` | don't hide the overlay from DDA capture (diagnostics: shows the "mirror") |

## Building from source

> Only needed to build the program yourself. To **use** it, just download the zip from
> [Releases](../../releases) — everything is inside the exe.

| Component | Why |
|---|---|
| Visual Studio 2022 or Build Tools 2022 with "Desktop development with C++" | MSVC, CMake |
| Windows SDK 10.0.22621 or newer | D3D11, DXGI, Windows Graphics Capture, `fxc` shader compiler |
| Git and [vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT` set | Dear ImGui, nlohmann-json |

CUDA and the NVIDIA Optical Flow SDK are not required.

```powershell
git clone https://github.com/microsoft/vcpkg C:\vcpkg
```
```powershell
C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
```
```powershell
[Environment]::SetEnvironmentVariable('VCPKG_ROOT','C:\vcpkg','User')
```

Then, in **Developer PowerShell for VS 2022**, from the project folder:

```powershell
cmake --preset vs2022
```
```powershell
cmake --build --preset release
```

The result is a single `build\Release\ElmujaFGen.exe` (static CRT, no DLLs next to it). Shaders
(`shaders\*.hlsl`) are compiled by `fxc` at build time into headers. Keep the project on a short path
(e.g. `C:\dev\ElmujaFGen`): MSBuild fails with `FTK1011` on paths longer than 260 characters.

## Logs and benchmark

- `logs\elmujafgen.log` — events, errors, and a `summary` line every 10 s (FPS, latency, GPU time).
- `logs\capture_*.csv` — one row per presented frame: `present_id`, `present_ms`, `kind`
  (`real` / `gen` / `repeat`), `t`, `frame_id`, `new_frame`, `capture_ms`, `arrival_ms`, `display_ms`,
  `added_latency_ms`, `gpu_done_ms`. Times are in ms from the session start.
- `logs\gpu_*.csv` — GPU timestamps (D3D11 timestamp queries) per presented frame: `pyramid_ms`
  (luma pyramid of a new game frame), `flow_ms` (optical flow A→B and B→A), `frame_ms` (interpolation,
  blend or copy), `ui_ms` (stats panel), `total_ms`.

## Known limitations

- **Edges of fast objects.** Flow is estimated for 8×8 blocks, so a narrow band next to a fast-moving
  object (where the background is visible in only one of the two frames) can look jagged.
- **Large motion.** Motion up to ~128 px between game frames is found reliably; faster pans fall back
  to the best block match and may smear.
- **HUD detection needs a moment.** A pixel counts as HUD after it has not changed for 6 game frames in a row
  (~0.2 s at 30 FPS), so a HUD element that just appeared floats briefly. Semi-transparent HUD over a moving
  background changes every frame and is interpolated like the background.
- **Scene cuts repeat a frame.** At a cut the generated frame is the previous game frame — one short hold
  instead of a garbled image.
- **Optical flow runs on the same GPU queue as the game** (~1.3 ms per generated frame at 1080p).
  The NVIDIA Optical Flow hardware engine (separate from the 3D queue) is planned as an alternative path.
- **x2 only for games up to ~1/1.8 of the refresh rate**; faster games are shown 1:1 (fractional
  generation is stage 5).
- **Fixed refresh pacing.** Frames are shown for whole refresh periods: at 30 FPS on 75 Hz generated and
  real frames alternate as 1-1-1-2 refreshes. VRR / G-Sync is stage 5.
- **Busy GPU.** When the game keeps the GPU at 100%, our tiny GPU work has to wait for the game's work
  (~2.6 ms in Cyberpunk 2077 with ray tracing instead of ~0.1 ms), and some frames reach the screen one
  refresh later. ElmujaFGen raises its own GPU scheduling priority to reduce this.
- **The overlay disables the game's independent flip**, so Windows composes the game's image — up to one
  extra refresh of latency that ElmujaFGen cannot measure.
- **DDA sees everything on top of the game** (notifications, other windows) — consider Focus Assist.

## Project layout

```
src/
  main.cpp                  entry point, single instance
  app/App.*                 tray, hotkeys, tracking the game window, self-test
  app/Settings.*            settings.json
  app/TargetWindow.*        game window geometry, exe name
  capture/DdaCapture.*      DXGI Desktop Duplication (primary on Windows 10)
  capture/WgcCapture.*      Windows Graphics Capture
  capture/FrameRing.*       ring of shared GPU textures with keyed mutexes
  capture/DuplicateFilter.* drops repeated frames (compute shader on the capture device)
  render/GpuDevice.*        D3D11 devices on the monitor's GPU, GPU priority
  render/Overlay.*          topmost overlay window + flip-model swap chain
  render/StatsOverlay.*     stats panel (Dear ImGui)
  render/OpticalFlow.*      optical flow: luma pyramid + coarse-to-fine 8×8 block search (compute)
  render/Interpolator.*     generated frame: interpolation by flow (or blend)
  render/GpuProfiler.*      per-stage GPU timestamps
  render/FrameDump.*        diagnostics: frame to PNG
  pipeline/Session.*        render thread: capture → generation and pacing → output → latency → CSV
  tools/TestScene.*         test "game" for checks without a game
  tools/FlowTest.*          interpolation quality test with a reference frame (--flow-test)
shaders/
  Blend.hlsl                blend of two frames (+ fullscreen triangle)
  DuplicateCheck.hlsl       "same frame or new?"
  Pyramid.hlsl              frame → luma pyramid
  FlowSearch.hlsl           block search on one pyramid level
  HudMask.hlsl              HUD mask: how many frames in a row each pixel has not changed
  SceneCut.hlsl             scene-cut detection from the flow errors (decided on the GPU)
  Interpolate.hlsl          generated frame: HUD in place, per-pixel choice of the motion vector, sampling A and B
```

Threads: main (tray, hotkeys) · render (overlay, all GPU work) · capture (DDA thread or WGC thread pool).
Capture has **its own D3D11 device** because `AcquireNextFrame` holds the device lock while waiting;
frames move between the devices through shared textures, entirely on the GPU.

Code comments are in Russian; the UI and logs are in English.

## License

[MIT](LICENSE)
