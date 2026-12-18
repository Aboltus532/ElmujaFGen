# ElmujaFGen

**English** · [Русский](README.ru.md)

A frame generation overlay for Windows games, in the spirit of Lossless Scaling: ElmujaFGen captures
the game window and shows it — with generated in-between frames — in its own window on top of the game.

**Nothing is injected into the game process**: no DLLs, no hooks, no memory reading, no file changes.
Capture uses standard Windows APIs (DXGI Desktop Duplication or Windows Graphics Capture).

> **Status: early development (stage 5 of 6).** The generated frame is built by **optical flow**
> (compute shaders, works on any DirectX 11 GPU): every pixel is taken from where it moved in the two
> neighbouring game frames, so moving objects don't ghost; the **HUD** stays in place and **scene cuts** are
> detected. Three generation modes: **x2**, **x3** and **Auto** — a frame on every monitor refresh with an even
> timeline at any game FPS (no 1-1-1-2 judder), plus an experimental **VRR** option.

| Stage | What | Status |
|---|---|---|
| 1 | Capture → 1:1 overlay → added-latency measurement | done |
| 2 | Duplicate-frame filter, **x2** mode (blend), output pacing, GPU timestamps to CSV | done |
| 3 | Optical flow (compute shaders) + interpolation | done (NVIDIA Optical Flow hardware path: planned) |
| 4 | HUD mask, scene-cut detection | done |
| 5 | Pacing, VRR / G-Sync, x2 / x3 / Auto | done (VRR: experimental) |
| 6 | Settings UI, profiles, profiling and optimization | next |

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
| Ctrl+Alt+G | frame generation on ↔ off (1:1 output), on the fly |
| Ctrl+Alt+M | generation mode: x2 → x3 → Auto (if another program uses Ctrl+Alt+M: Ctrl+Alt+N or Ctrl+Alt+Shift+G — the panel and the tray menu show which) |

Tray menu (right click): capture method (DDA / WGC), click-through overlay, per-frame CSV log,
frame generation and its mode, Low latency, GPU priority, VRR, test scene, logs folder, exit. Settings are stored in `settings.json`
next to the exe, logs in the `logs` folder.

### Generation modes

Switch on the fly with **Ctrl+Alt+M** (x2 → x3 → Auto) or in the tray menu; **Ctrl+Alt+G** turns generation
on and off.

- **x2** (default) — one generated frame per game frame. It is shown as soon as a game frame arrives, the game
  frame itself half an interval later: the lowest latency of the generation modes (+½ game frame interval).
  Needs the game to be no faster than ~1/1.8 of the refresh rate (**up to ~41 FPS at 75 Hz**, ~33 at 60 Hz,
  ~80 at 144 Hz). Perfectly even only when twice the game FPS equals the refresh rate (37.5 FPS at 75 Hz);
  otherwise frames stay on screen for one or two refreshes (1-1-1-2 at 30 FPS on 75 Hz).
- **x3** — two generated frames per game frame. Needs the game to be no faster than ~1/2.8 of the refresh
  rate (up to ~26 FPS at 75 Hz, ~51 at 144 Hz); if there is no room, it runs as x2. Latency +⅔ interval.
- **Auto** — a frame on **every refresh** of the monitor. Each one shows the game at "now minus a delay", at a
  fractional position between the two neighbouring game frames, so the picture moves exactly one refresh
  further every refresh — at any game FPS below the refresh rate: no 1-1-1-2 judder, and it also works
  where x2 has no room (45–70 FPS at 75 Hz). The price is latency: about one game frame interval plus a few
  ms (~31–37 ms at 40–60 FPS on 75 Hz, ~45 ms at 30 FPS) instead of half an interval for x2. If the game keeps
  the GPU so busy that our frames miss their refresh even when presented right after the previous one, Auto
  keeps one frame queued (+1 refresh of latency, "GPU busy: 1 frame queued" on the panel) and later tries
  again without it.
- **VRR (experimental)** — tray option *VRR / G-Sync / FreeSync*. With x2 and x3, frames are presented at the
  exact moment instead of waiting for the next refresh, so a variable-refresh monitor shows them evenly
  (no 1-1-1-2). Works only if the driver applies VRR to the overlay window (G-Sync / FreeSync enabled for
  windowed mode). The panel says whether it is active (ElmujaFGen measures how long the monitor's refreshes
  last) and, if not, a likely reason. **NVIDIA GPUs don't support FreeSync over HDMI** — only DisplayPort or
  HDMI 2.1 VRR; FreeSync over HDMI works with AMD GPUs. Not verified on a working VRR setup yet.

Game frames come from Windows with timestamps rounded to refreshes (a 28 FPS game on 75 Hz shows intervals of
26.7 and 40 ms instead of an even 35.7). ElmujaFGen estimates the game's own even timeline from them (a
phase-locked loop over the last 24 frames that also accounts for an occasional lost frame) and interpolates
by it — otherwise the generated frames would repeat the unevenness.

Self-test results (RTX 3070 Ti, 1080p, 75 Hz, DDA; *pacing* = average difference between the screen time step
and the game time step of two consecutive frames, 0 = perfectly even):

| Mode | Game | Output | Pacing | Added latency |
|---|---|---|---|---|
| 1:1 | 37.5 FPS | 37.5 FPS | 0.03 ms | 13 ms |
| x2 | 37.5 FPS | 75 FPS | 0.01 ms | 26 ms |
| x2 | 30 FPS | 60 FPS | 5.0 ms (1-1-1-2) | 28 ms |
| x3 | 20 FPS | 60 FPS | 5.0 ms | 43 ms |
| x2 low latency | 30 FPS | 60 FPS | 4.9 ms | 12 ms |
| x3 low latency | 20 FPS | 60 FPS | 4.9 ms | 10 ms |
| Auto low latency | 40 FPS | 75 FPS | 0.4 ms | 27 ms |
| Auto | 30 FPS | 75 FPS | 0.1 ms | 45 ms |
| Auto | 40 FPS | 75 FPS | 0.1 ms | 37 ms |
| Auto | 50 FPS | 75 FPS | 0.1 ms | 40 ms |
| Auto | 60 FPS | 75 FPS | 0.1–0.4 ms | 31 ms |

In a heavy game the picture is different. Cyberpunk 2077 with ray tracing (GPU at 100%, ~30–43 FPS):
x2 — ~60 FPS output, ~40 ms latency; Auto in 0.5.0 — only ~50 of 75 frames made it to their refresh (fixed
in 0.5.1 by the queued frame), latency ~60–70 ms. Frame generation also takes GPU time from the game:
its own FPS went from ~43 (generation off) to ~30–34. **Leave the GPU some headroom** — cap the game's FPS
a bit below what it reaches on its own — and in GPU-heavy games prefer x2: it has the lowest latency.

### Stats panel

- **Game** — new game frames per second received from capture (duplicates are filtered out; how many —
  in parentheses).
- **Output** — frames per second ElmujaFGen shows: x2 ≈ 2 × Game, x3 ≈ 3 × Game, Auto ≈ the refresh rate,
  1:1 ≈ Game.
- **Generation x2 / x3 / Auto** — generated frames per second, or why generation is paused (x2 has no room
  for an extra frame, x3 runs as x2, the game is as fast as the monitor). For Auto, the next line shows how far
  behind the newest game frame the picture is and how often it had to wait for the game.
- **Pacing** — average difference between the screen time step and the game time step of two consecutive
  frames: 0 = perfectly even; ~5 ms at 75 Hz is the 1-1-1-2 judder of x2 at 30 FPS.
- **VRR** — shown when the VRR option is on: active, not active (Windows shows the overlay at a fixed
  refresh) or still checking.
- **Added latency** — how much later a moment of the game reaches the screen than it would without
  ElmujaFGen, averaged over all shown frames (a generated frame shows a moment between two game frames):
  `capture` (how late a game frame reaches us) + `wait` (→ Present, including holding a game frame back for
  the generated ones) + `to screen` (Present → display). In 1:1 mode about one refresh period (~13 ms at
  75 Hz). x2 adds **half the game frame interval** (game at 30 FPS → +16.7 ms), x3 two thirds, Auto about one
  interval — every "between two frames" generator works this way. A `~` means `to screen` is estimated.
- **Scene cuts** — how many times since the start the frames were too different to interpolate
  (the previous frame was repeated instead).
- **GPU** — GPU time per generated frame (luma pyramid + HUD mask + optical flow in both directions +
  scene-cut check + interpolation), the average over all presented frames, and the stats panel.

- **GPU load** — how busy the GPU the monitor is connected to is (the busiest engine, as in Task Manager),
  the game's and ElmujaFGen's share (each on its own busiest engine — they may use different ones), and our
  GPU priority. From Windows performance counters. At ≥95% the panel suggests capping the game's FPS (see
  below); if the game renders on another GPU (e.g. integrated graphics), the panel says so.

### Latency: where it comes from and what helps

Typical numbers for a game at 30 FPS on a 75 Hz monitor:

| Part | How much | What helps |
|---|---|---|
| The game's own frame queue when the GPU is at ~100% | 30–60 ms | **Not ElmujaFGen's part, but the biggest one.** NVIDIA Reflex in the game if it has it; otherwise *Low Latency Mode = Ultra* in the NVIDIA Control Panel (DX11 games such as GTA V); and a frame rate cap ~10% below what the game reaches (in the game or *Max Frame Rate* in the NVIDIA Control Panel). The panel's **GPU load** line warns when the GPU is maxed out |
| Composition + capture + our output | ~13 ms (one refresh) | Nothing without hooking into the game; the same for Lossless Scaling. A higher refresh rate shortens it |
| Holding the game frame for the generated one ("between two frames") | x2: ½ interval (+17 ms), x3: ⅔, Auto: ~1 | **Low latency** option (below) |

**Why not "our own Reflex"?** Reflex works inside the game: the game waits before reading input, so it never
queues frames ahead. Doing that from outside means hooking into the game process — exactly what ElmujaFGen
never does (anti-cheat). The driver-level settings above give much of the same effect without touching the game.

**Low latency (experimental, tray menu).** Instead of holding the game frame back, ElmujaFGen shows it at once
and extrapolates the next ones forward along the last motion (x2: the game frame, then T = 1.5; x3: T = 1⅓,
1⅔; Auto shows the game half an interval later instead of a whole one). Self-test, 30 FPS on 75 Hz: x2
28 → **12 ms**, x3 (20 FPS) 43 → **10 ms**, Auto (40 FPS) 37 → **27 ms** — x2/x3 become as fast as plain 1:1
output. The price is image quality: extrapolation guesses where things will be, so edges of moving objects
and repeating textures can wobble, and when the camera stops, one frame overshoots a little. On the quality
test, a frame at T = 1.5 scores 17.3 dB against 14.5 dB for simply holding frame B (interpolation: 27.7 dB).

Also turn off in-game VSync: in borderless mode there is no tearing anyway.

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
```powershell
.\ElmujaFGen.exe --selftest 10 --capture dda --mode auto --test-fps 40
```

Each mode has its own criteria: x2/x3 — output ≈ N × game and latency within 1.5 refreshes + the held-back part
of the interval; Auto — output ≈ the refresh rate, pacing under 2 ms. The release zip also contains
`selftest.cmd`, which runs DDA, WGC and Auto checks and opens the log.

### Interpolation quality test

`--flow-test [WxH]` needs no game, no capture and no window. It renders the test scene at times t0 and t0+Δ
(frames A and B) and a **reference** frame at t0+Δ/2, builds the generated frame and compares it with the
reference (PSNR, higher is better) — next to simple blending and to repeating frame A — separately for
moving pixels and for the HUD. Before each case it feeds 10 earlier frames, so the HUD mask has a history,
as in a real session. It also checks scene-cut detection: 4 real cuts (a different "location" of the scene)
must be found, 16 normal frame pairs must not. For x3 and Auto, the 30 FPS cases are also checked at
fractional positions T = 1/3 and 2/3 against references at t0+Δ/3 and t0+2Δ/3. GPU time per stage is
measured too. Results go to `logs\flowtest.log`, the frames of the first case to `logs\flowtest_*.png`.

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
At fractional positions (T = 1/3 and 2/3, 1080p) moving pixels score 25.3 dB with flow vs 16.1 dB with blending.
Extrapolation (Low latency): T = 1.5 — 17.3 dB vs 14.5 dB for holding frame B, T = 2.0 — 15.0 vs 13.0 dB (the test
scene rounds positions to whole pixels, so at T = 1.5 the reference itself is off by a pixel in places).

| Option | Meaning |
|---|---|
| `--selftest N` | run the self-test for N seconds and exit (exit code 0 = OK) |
| `--capture dda\|wgc`, `--mode x1\|x2\|x3\|auto`, `--vrr on\|off`, `--click-through on\|off` | override settings |
| `--test-scene`, `--test-fps F` | open the test scene / set its frame rate |
| `--test-gpu-load N` | synthetic GPU load in the test scene (N × 64 MB copies per frame) |
| `--low-latency on\|off` | low latency (extrapolation), see above |
| `--auto-depth 1\|2` | diagnostics: Auto without / with a queued frame instead of choosing by itself |
| `--interp blend` | build the generated frame by blending instead of optical flow (for comparison) |
| `--flow-test [WxH]` | interpolation quality test (see above) |
| `--diag-dump` | save one generated frame and both neighbours to `logs\dump_*.png` |
| `--diag-gpu` | measure when the GPU actually finished our work (`gpu_done_ms` in the CSV) |
| `--gpu-priority realtime\|high\|normal` | ElmujaFGen's GPU scheduling priority (also in the tray menu; `off` = normal) |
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

- `logs\elmujafgen.log` — events, errors, and a `summary` line every 10 s (FPS, mode, latency, pacing,
  GPU time).
- `logs\capture_*.csv` — one row per presented frame: `present_id`, `present_ms`, `kind`
  (`real` / `gen` / `repeat`), `t`, `frame_id`, `new_frame`, `capture_ms`, `arrival_ms`, `display_ms`,
  `added_latency_ms` (display − game moment), `gpu_done_ms`, `content_ms` (the game moment the frame shows,
  on the even timeline). Times are in ms from the session start.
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
- **x2 / x3 at a fixed refresh rate are even only when N × game FPS equals the refresh rate**; otherwise
  frames alternate between one and two refreshes (1-1-1-2). Auto is even at any FPS but costs about half a
  game frame interval more latency than x2.
- **Low latency is extrapolation**: edges of moving objects and repeating textures can wobble, and when the
  camera stops, one frame overshoots a little. Turn it off if that bothers you more than the latency.
- **Auto right after start** presents a frame slightly earlier than needed and adapts: if a frame misses its
  refresh, one refresh is skipped (a short hitch) and the margin grows.
- **VRR is experimental** and has not been tested on a working VRR setup yet; it most likely needs G-Sync /
  FreeSync enabled for windowed applications (and, with an NVIDIA GPU, DisplayPort). Auto doesn't use it.
- **Busy GPU.** When the game keeps the GPU at 100%, our GPU work has to wait for the game's work, frames
  reach the screen later (Cyberpunk 2077 with ray tracing: ~16 ms from Present to screen instead of ~9),
  and the game itself loses FPS (~43 → ~30–34 there). Cap the game's FPS to leave headroom; making our work
  cheaper is stage 6. **GPU priority** (tray menu, on the fly): *Realtime* (default) — ElmujaFGen preempts the
  game, lowest latency of our part (test scene under load: 28 ms, 60 FPS output); *High* / *Normal* — the game
  is interrupted less, which may give it back some FPS, but our frames wait longer (35–38 ms, 53–55 FPS output).
  Which is better depends on the game: compare the game's FPS and the latency on the panel in the same spot.
- **The overlay disables the game's independent flip**, so Windows composes the game's image — up to one
  extra refresh of latency that ElmujaFGen cannot measure.
- **DDA sees everything on top of the game** (notifications, other windows) — consider Focus Assist.

## Project layout

```
src/
  main.cpp                  entry point, single instance
  app/App.*                 tray, hotkeys, tracking the game window, self-test
  app/Settings.*            settings.json
  app/GpuLoad.*             GPU load from Windows performance counters (for the panel)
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
  pipeline/Session.*        render thread: capture → even game timeline → x2/x3/Auto pacing → output →
                            latency and pacing → CSV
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
