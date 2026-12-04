# Plan: Resona for handhelds

Written on 2026-12-04. Resona (`D:\Documents\GitHub\resona`, read-only reference: `resona.html`,
`capture-worklet.js`) is ported to the Anbernic RG35XX H (muOS, aarch64, 640x480, two sticks) as
**a program of its own**, `resona`, built from this repository next to `kerf`. Kerf's program,
pages, projects and package do not change.

## Decisions (David, 2026-12-04)

- **Its own product.** A second executable `resona` built by `handheld/CMakeLists.txt`; its UI
  sources in `handheld/src/resona/`, its DSP in `core/src/resona/` (library `resona_core`, no UI,
  no SDL, no allocation in the audio callback), tests in `core/tests/test_resona_*.cpp` and
  `handheld/tests/`. It reuses Kerf's canvas, theme, font, pad input (`PadTracker`, `SdlInput`),
  audio capture (`InputHub`: SDL capture, Kerf's own USB audio reader, the pretend inputs), idle
  inhibit and the script runner's ideas. Own settings file `resona.cfg`, own state file
  `resona-state.txt`, own log `resona-log.txt`, own version (`handheld/src/resona/version.h`,
  starting at 0.1.0), own PortMaster package (`Resona.sh` + `resona/`), own README and CHANGELOG
  (`handheld/RESONA.md`, `handheld/RESONA-CHANGELOG.md`).
- **Controls**: D-pad up/down or L1/R1 pick the node; **left stick = the node's XY pad**; **right
  stick = the node's position on the map** (distance = time, as dragging a node's centre in the
  web app); L2 / R2 held = fine / coarse. The deriva node is a node like the others (left stick =
  drift vector). Details in phase 4.
- **Simplified, with David's consent**: 8 vocoder bands (Resona's mobile count); voice caps (at
  most 16 arpeggio / drop / wind notes and 24 grains sounding, the oldest stolen).
- **Not simplified** (David did not tick these): **the reverb stays a convolution** with Resona's
  own impulse (`makeIR`), cut to 3.2 s (Resona's mobile length); 3 pad slots and 3 FM voices (the
  desktop counts).
- **v1 has** the arpeggiator and an **internal seed** (a quiet self-generated source when there is
  no microphone). **v1 does not have** several inputs (one input: a device and one channel or the
  mix of a pair) or a file in loop.
- Skipped (from the brief): projector window, PWA/Electron, rotation (R), the particle visuals.

## Architecture

```
core/src/resona/
  dsp.h            primitives: Web-Audio-exact biquads, setTargetAtTime smoother, exponential
                   ramps, polyBLEP saw/square, triangle, sine table, delay lines, equal-power
                   panner, pink / LFSR noise, xorshift RNG, flush-denormals guard
  fft.h/.cpp       real FFT (radix-2, precomputed twiddles) for the convolver
  convolver.h/.cpp uniformly partitioned overlap-save convolution, Web Audio's IR normalisation
  pitch.h/.cpp     McLeod NSDF detector (capture-worklet.js) and the room analysis (onBlock)
  harmony.h/.cpp   scales, chordShape, voicingOf, chooseDegree, buildArp, snapToScale
  engines.h/.cpp   pad / vocoder-carrier / water / noise engines, note voices, grains
  vocoder.h/.cpp   8 bands: carrier and modulator band-pass pairs, rectifier, 22 Hz low-pass
  character.h/.cpp crush, chop (grain envelope), FM voices, LFSR noise
  space.h/.cpp     chorus, feedback delay with tone, pre-delay, convolver, Chromium-style
                   compressor + limiter
  constellation.h  node positions, ndist, computeDerived (D), deriva vector and sweep: pure logic
  params.h         P (normalised params, P_DEFAULT) and D, published to the audio thread
  resona_engine.h/.cpp  the whole graph; render(out, frames); input frames through an SPSC ring
handheld/src/resona/  ResonaApp (pages, drawing, controls), main_resona.cpp, resona_headless.cpp
```

- **Threading.** The UI thread owns P and the constellation, computes D (as the web app does every
  frame and every 250 ms) and publishes both as a plain struct through a lock-free triple buffer;
  the audio thread reads the newest at the start of each block. The timers of the web app
  (`lifeStep` 250 ms, `beatLoop` 25 ms, `scheduler` 40 ms) and the room analysis (`onBlock`, every
  1024 samples) run **inside the audio thread at block rate**, with events placed on their exact
  sample: no timers, deterministic for a given RNG seed, so headless renders are reproducible.
- **Input.** The UI thread reads the open input from `InputHub` once a frame, mixes the chosen
  channels to mono and pushes them into an SPSC float ring that the audio thread reads (latency:
  one UI frame plus one block; the dry signal is silent at the default dry/wet of 1). With no input,
  the internal seed feeds the same path. Sample rate: the output runs at 48000 Hz; an input at
  another rate is resampled linearly.
- **CPU budget**: 30-40 % of one Cortex-A53 core at 48 kHz stereo for the whole engine. Measured
  with `resona_bench` (renders N seconds of the full graph with a test input, prints the real-time
  ratio and the share per section) on the PC, and under qemu-aarch64 for a rough ARM ratio. The
  convolution is the largest unknown (estimate 25-35 % alone): if it does not fit, the plan is to
  keep it a convolution but cheaper (a full-rate head of ~0.4 s and the darker tail at a quarter of
  the rate, which the impulse's closing low-pass allows), then tell David the numbers before
  anything else is given up.

## Phases

Each phase ends with: build (MSVC on Windows; GCC in WSL Debian where available), `ctest`, a
local commit of only these files (the uncommitted Kerf work in `handheld/` is left alone), a
three-line report here under "Progress". No push, no release.

| Phase | Work | Done when |
|--|--|--|
| 0 | DSP primitives, FFT, partitioned convolver with Resona's IR, unit tests, `resona_bench` | Tests green; bench numbers for convolver + an oscillator/biquad load recorded below |
| 1 | Engines (pad, vocoder carrier, water, noise), note voices with caps, vocoder (8 bands), character (pcm, fm, grain, noise), `ENGINE_TRIM`, `VOC_MAKEUP` | Each part rendered in tests: finite, level within a range of the web formulas, no allocation in render |
| 2 | Harmony (scales, chords, voicing, chooseDegree, applyChord with glide), pitch detector + room analysis, arpeggiator, beat scheduler, grains, internal seed | Detector finds f0 of test tones within 1 %; chords and arps follow the formulas; deterministic render |
| 3 | Space (chorus, delay, pre-delay, convolver, compressor, limiter, dry/wet with `WET_MAKEUP`) and the whole `ResonaEngine`; full-graph benchmark | Whole engine in budget on the PC ratio and qemu estimate, or numbers reported to David |
| 4 | `resona` program: constellation page, setup page, input choice, help, Start menu, settings, `resona.cfg` / state file, power save; `resona_headless` + scripts with screenshots | Works with pad and keyboard; scripts green |
| 5 | Packaging (`build-release.sh`, `portmaster/Resona.sh`, `port.json`), RESONA.md (incl. "What has been tested"), changelog, version 0.1.0; WAV renders for comparison with the web app | Zips build; docs truthful |
| 6 | Device checklist for David on the RG35XX H | Checklist written (below) |

## Controls (phase 4 detail)

The keyboard is Kerf's own mapping (`sdl_input`), so both programs feel the same on a PC.

| Pad | Keyboard | |
|--|--|--|
| D-pad up/down, L1 / R1 | arrows, Q / R | previous / next node (sala, vida, A, B, voz, grão, espaço, eco, saída, deriva, entrada) |
| Left stick | Z X C V | the node's XY pad (deriva: drift vector) |
| Right stick | N M , . | move the node on the map (distance = time) |
| L2 / R2 held | Ctrl / Shift | fine (x0.2) / coarse (x3) |
| A | Space / Enter | on entrada: input on / off; on A / B: next engine type |
| X | 1 | reset the selected node's position |
| Y | 2 | arpeggio on / off (web key A) |
| Select | 3 | NODES / SETUP page |
| B | Esc | back / close |
| Start | Tab | menu: continue, settings, help, reset the constellation, quit |
| Select + Start held 1 s | 3 + Tab | quit |
| | F1 / F11 | help / fullscreen |

## Device checklist (phase 6, for David)

On the RG35XX H with muOS, from `dist/Resona-handheld-0.1.1-portmaster-aarch64.zip`. Note what
happens at each step; `resona/resona-log.txt` and `resona/log.txt` hold the details.

1. **Install.** Copy `resona/` to `ports` and `Resona.sh` to `ROMS/PORTS`. Resona appears in
   Ports with its screenshot.
2. **CPU first.** Over SSH or a terminal, in the `resona` folder: `./resona_bench.aarch64`. Note
   the "whole engine" lines (% of one core). Budget: 30 to 40 % at the defaults. Over 40 %: send
   the output, the parts to cut are named there.
3. **Start without a microphone.** The map appears within a few seconds and the seed is heard
   (the "out" meter moves). The header shows a chord and "segue a sala".
4. **Sticks.** On each node, the left stick moves the XY dot and the sound changes; the right
   stick moves the node on the map. L2 slows, R2 speeds up. Do the sticks drift at rest? (If so,
   raise `deadzone` in `resona.cfg`.) Are any axes reversed or swapped? (`joy_axis_*`.)
5. **Buttons.** D-pad and L1 / R1 go round the nodes; A on A / B changes the engine; Y turns the
   arpeggio on and off; X puts a node back; Select flips to the setup page and back; Start opens
   the menu; B closes it; help opens from the menu. Are A / B or X / Y the wrong way round?
   (`swap_ab`, `swap_xy`.)
6. **Every node audible.** Turn each node's controls to both ends: sala, vida, A, B, voz, grão,
   espaço, eco, saída, deriva each change the sound.
7. **USB microphone.** Plug it in (as for Kerf's Record page). entrada shows its name and "A
   ouvir ...", the "in" meter follows your voice, and the chords follow what you sing. Try the
   channels on the setup page. Unplug it: the seed takes over; plug it back: it is heard again.
   If the system has no driver for it, set `usb_audio = 1` in `resona.cfg`.
8. **Ten minutes playing.** Clicks or drop-outs? After the run, `resona-log.txt` has a line per
   minute: note "audio N % of a core", "worst block" (over 100 % means a drop-out) and "starved".
   If there are clicks, try `audio_buffer = 1024` in `resona.cfg`.
9. **Battery.** Full charge, Resona left playing with the screen on for 15 minutes: note the
   battery before and after, and the same for Kerf's sequencer if you have a figure for it.
10. **Quit and come back.** Hold Select + Start for one second: back in Ports. Start again: the
    nodes are where you left them and the sound is the same.
11. **HDMI.** With Resona running, plug in a TV. Note the `screens:` and `stage:` lines that
    appear in `resona-log.txt`. Expected: the constellation on the TV and the controls on the
    handheld (two screens), or the constellation on the TV with the controls in a corner that
    fades after 4 s and comes back at a touch (TV alone). Check that every button and both sticks
    still work, that the sound has no new clicks, and the "stage N % of a core" line after a
    minute. Unplug: everything back on the handheld. Also start Resona with the TV already
    plugged in. If the TV only mirrors the 640x480 controls, send the log: muOS then hides the
    second screen from SDL.
12. **Kerf still fine.** Start Kerf and open a project: nothing changed there.

## Progress

(Three lines per finished phase.)

**Phase 0 (2026-12-04).** `core/src/resona/`: `dsp.h` (Web Audio biquads with the Q-in-dB quirk,
setTargetAtTime, exponential ramps, panner, polyBLEP oscillators, delay, pink noise, RNG, FTZ), a
real FFT and a two-stage partitioned convolver (256 / 2048, latency 256) with makeIR and Chromium's
normalisation; 15 tests (59 checks, convolver against direct convolution) green with MSVC.
Bench, MSVC x64 Release on a Ryzen 5 4600H, 48 kHz, % of one core: convolver 3.2 s stereo 2.31,
two pad engines 0.43, 8-band vocoder 0.32, 16 note voices 1.28, chorus + delay 0.28; sum 4.62.
aarch64 (Zig, static musl, `-mcpu=cortex_a53`): the 15 tests pass under qemu-aarch64. The bench
under qemu reads 268 % against 5.06 % for the same code built with GCC on the same host (x53):
that is qemu's emulation cost, not the A53's speed, so the real figure needs the device
(`resona_bench` is in the device checklist).

**Phase 1 (2026-12-04).** `synth` (engines pad / vocoder / water / noise with ENGINE_TRIM, a
16-voice note pool: plucks, drops, wind pings, oldest stolen), `vocoder` (8 bands, VOC_MAKEUP),
`character` (pcm crush, chop grains, 3 FM voices, LFSR noise; skipped when its gain is 0); `params.h`
holds P_DEFAULT and D. 25 tests / 109 checks green on MSVC, GCC 14, GCC ASan+UBSan and aarch64
under qemu; rendering allocates nothing (counted). Bench (MSVC, PC): engines 0.66 %, 16 plucks
1.14 %, vocoder 0.31 %, character all on 0.29 %. Oscillators start in phase, as in Web Audio.

**Phase 2 (2026-12-04).** `harmony` (scales, chordShape, voicing, chooseDegree, chordPeriod,
buildArp, snapToScale, labels), `pitch` (the NSDF detector of capture-worklet.js and onBlock's room
analysis, with a 6 s history ring), `grains` (24-grain pool), `seed` (the internal hum: scale notes
in phrases with rests, deterministic) and `constellation` (positions, ndist, computeDerived,
deriva sweep). 36 tests / 1211 checks green on MSVC, GCC, ASan+UBSan and aarch64 under qemu. The
timers (lifeStep, beatLoop, scheduler) moved to phase 3, where the engine runs them per block.

**Phase 3 (2026-12-04).** `space` (chorus, feedback delay with its tone filter, pre-delay minus the
convolver's latency, the convolution, Chromium's compressor curve and makeup with a simplified
one-pole detector) and `ResonaEngine` (the whole graph, the timers on exact samples, a triple-buffer
mailbox from the UI, status atomics; always kSub blocks, so the output is the same for any host
buffer and late by 32 samples; clamped to +-1 after the limiter, as the browser's output is).
46 tests / 193241 checks green on MSVC, GCC 14, GCC ASan+UBSan and aarch64 under qemu. Whole engine, MSVC on the PC, % of one
core: defaults 4.1 (seed) / 4.2 (mic), worst case (every colour, dense notes, grains) 6.1. Tools:
`resona_render` (WAV, headless, deterministic, optional input WAV, `--set name=value`).

**Phase 4 (2026-12-04).** `handheld/src/resona/`: `ResonaApp` (nodes and setup pages, menu, help,
toasts, state published by diff, sound saved 1 s after a change), `Listener` (Kerf's InputHub as the
Record page uses it, one channel or a pair's mix, linear resampling, drift guard), settings and
state files, `resona_headless` + `ResonaScript`, the SDL program `main_resona.cpp` and
`tools/build-resona-release.sh` (Zig: `resona.exe` and `resona.aarch64` link). 14 UI tests /
200 checks and 4 scripts; ctest 30/30 on MSVC, 33/33 on GCC 14 and GCC ASan+UBSan (WSL). The
Windows exe ran a script with WASAPI at 48 kHz and the fake input: heard, drawn, exit 0.

**Phase 5 (2026-12-04).** `portmaster/Resona.sh` + `portmaster/resona/` (port.json, gameinfo.xml,
README, screenshot), `RESONA.md` (with "What has been tested": nothing on a device yet),
`RESONA-CHANGELOG.md`, version 0.1.0; both zips build with `tools/build-resona-release.sh` (the
PortMaster one carries `resona_bench.aarch64`). The log now gives the audio's CPU share (4.7 % on
the PC). Renders in `dist/resona-renders/` (not committed): seed rms -21.4 dBFS, hummed input -16.0.

**External screen (2026-12-04, after phase 6, David's request).** `stage.h/.cpp`: the web
app's projector view as a stage for HDMI, drawn as a 160x90 background plus 320x180 lights that
the GPU stretches and adds (0.48 ms a frame on the PC; it was 3.5 ms with one full-size float
layer); `planStage` puts it on the other screen, in a second window (`stage = window`), or full
screen with the controls as a fading whole-pixel panel when the TV is the only screen; screens
are re-read on SDL display events and every 2 s. 19 UI tests / 243 checks and a stage script;
ctest 31/31 MSVC, 34/34 GCC and ASan. Not seen on two real screens nor on the device.

**Phase 6 (2026-12-04).** The device checklist above (install, the bench first, sticks, buttons,
every node, USB microphone, ten minutes with the log's CPU line, battery, saving, Kerf unchanged).
Nothing in it has been done yet: it needs the RG35XX H. Nothing was pushed and no release made.

**On the device, then 0.1.1 (2026-12-04).** 0.1.0 ran on the RG35XX H (muOS, copied over SFTP
by David) and stuttered: the log read audio 49 % of a core, worst block 192 %, with ALSA underruns;
`resona_bench` there (run from a Ports launcher, as the device has no SSH) put the reverb at 24 %
and the engine at 33 % (defaults) to 46 % (heaviest), CPU at 1.8 GHz. David asked for the stutter
to go, the interface in English and an update check in the menu. 0.1.1: the convolver in three
stages (256 / 2048 / 16384) with the long two as jobs on a worker thread, collected one block later
(same output to the bit; tests with and without the thread, TSan clean); every word in English
(node ids unchanged in files and scripts); "check for updates" in the Start menu with Kerf's
`updater.h` and `portmaster/resona/update.sh` (release tag `resona-muOS`, not published). ctest
31/31 MSVC, 34/34 GCC and ASan. Not yet run on the device.

**0.1.1 on the device, then 0.1.2 (2026-12-04).** David heard 0.1.1 on the RG35XX H: no stutter.
Then: save and load customisations; 0.1.2 adds snapshots (Start menu, eight slots, A loads,
X saves; `snapshots/snapshot-<n>.txt` in resona-state.txt's form). 21 UI tests; ctest 31/31 MSVC,
34/34 GCC and ASan. Not yet run on the device.

## Tools

- Windows: Visual Studio 18 (MSVC) + CMake 4 build everything headless. SDL2 2.30.11 MinGW devel
  (with David's leave) unpacked in the session scratchpad; pass it as `SDL2_WIN` to the build script.
- WSL Debian: GCC 14, no sudo. With David's leave (2026-12-04): `pip install --user cmake ziglang`
  and qemu-user unpacked into `~/.local/qemu` (apt lists kept in `~/.local/apt`). The script that
  builds and runs the core natively and under qemu is reproduced in phase reports when used.
