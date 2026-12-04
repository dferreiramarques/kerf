# Prompt: port Resona to the Kerf handheld

Paste everything below the line into a new Claude Code session opened in `D:\Documents\kerf`.

---

Port **Resona** (my ambient resynthesis web app) to the Kerf handheld program, so it runs on my
Anbernic RG35XX H (muOS, aarch64, 640x480, two analog sticks, D-pad, face and shoulder buttons).

## Sources

- **Resona** (read-only reference): `D:\Documents\GitHub\resona`. Everything is in `resona.html`
  (~99 KB, Web Audio graph + canvas UI) and `capture-worklet.js` (pitch detector). Do not modify that
  repo. Its README explains the behaviour.
- **Kerf handheld** (where the port goes): `handheld/` (SDL2 app, 640x480 software canvas, `App`
  pages, `PadTracker` input, USB mic / audio-interface recording, PortMaster packaging, headless
  script tests) and `core/` (UI-free C++20 engine: voices, sequencer, project). Read
  `handheld/README.md`, `handheld/CHANGELOG.md` and `handheld/PLAN.md` first, then only the files you
  need; do not re-read the whole code base.
- `git status` shows uncommitted work in `handheld/` (changelog, readmes, portmaster scripts,
  `updater.h`). It is not yours: do not revert it, do not mix it into your commits (stage only your
  own files).

## What Resona does (what has to exist on the handheld)

1. **Input**: microphone (or several inputs / audio files in loop), each with gain and pan; a
   McLeod NSDF pitch detector (`capture-worklet.js`) and an envelope follower feed the "life" of the
   piece. On the handheld the input comes from the existing USB audio capture path (the Record page's
   capture ring), not from Web Audio.
2. **Harmony**: scale and root, chord degree chooser (`chooseDegree`, `chordShape`, `voicingOf`,
   `applyChord` with glide), chord period 5-18 s, arpeggiator (`buildArp`, patterns, 1-3 octaves).
3. **Engines A and B**, each one of `pad` (detuned saws + sub + slow LFO filter), `vocoder`,
   `water` (drops: `spawnDrop`) or `noise` (pink noise, bandpassed/resonant notes), with `ENGINE_TRIM`
   levels, per-engine beat/step rhythm (`beatLoop`, `fireBeat`, `scheduler`) and pan.
4. **Vocoder** (12 bands, 8 on mobile, `BAND_LO..BAND_HI`): carrier and modulator band-pass pairs,
   rectifier, low-pass smoothing.
5. **Character / "deriva"**: pcm (bitcrush, the `crush` worklet), fm, grain (`spawnGrain`, grain
   buffer, `grainEnv`), digital noise, mixed by position in the four corners; drift vector.
6. **Space**: chorus-like modulated delays, feedback delay (up to 2 s, tone filter), pre-delay,
   convolution reverb (`makeIR`, 3.2-4.5 s), master compressor + limiter, dry/wet.
7. **Control surface**: the constellation of nodes (sala, vida, A, B, grao, voz, espaco, eco, saida,
   deriva, one per input) where dragging a node is an XY pad over two parameters and node distance
   means time/rhythm. `P`, `P_DEFAULT` and `D` hold all parameters.

Skip: projector window, PWA/Electron, rotation (`R`), the visual constellation's particle effects.
A simplified visual (level meters, node list, a small constellation) is welcome but optional.

## Constraints

- **Core vs UI**: all DSP goes in `core/` as a UI-free, allocation-free-in-the-audio-callback engine
  (no Web Audio concepts, no JUCE), with unit tests in `core/tests`. The page and input mapping go in
  `handheld/src` (a new `Screen`, reachable from the Start menu or as its own page set; propose which
  in the plan).
- **CPU budget is the main risk.** The device is a quad Cortex-A53 at ~1.5 GHz and Kerf already
  mixes samples, effects and USB capture. Budget the whole Resona engine at roughly 30-40% of one core
  at 48 kHz stereo and *measure it* (the headless build can time N seconds of render; also try under
  qemu-aarch64 for a rough ratio). Replace expensive parts: algorithmic reverb (FDN or Dattorro)
  instead of a convolver, fewer vocoder bands if needed, fixed-point-friendly oscillators
  (polyBLEP or wavetables instead of naive saws), no per-sample `std::function` / virtual calls in
  hot loops. Say what you simplified and why.
- **Battery**: no redraw when nothing moves (0.5.2 did this work; keep it), no busy loops.
- **Controls** (design them, then ask me): the sticks are the XY pads. Proposal to evaluate: D-pad
  or L1/R1 selects the node, left stick = X/Y of the selected node, right stick = a second node or
  the drift vector, A toggles the selected input/engine, B back, Start the menu, L2/R2 fine/coarse.
  Everything must also work from a keyboard on PC.
- **Audio in**: follow the Record page's pipeline for USB mics / interfaces (SDL capture or Kerf's
  own USB audio reader). If no input is present, Resona must still run: a file in loop, or an internal
  noise/self-generated seed, so it can be tried without a mic.
- **Do not break Kerf**: sampler/sequencer behaviour, projects and recording stay as they are. Settings
  that Resona adds go in `kerf.cfg`; its own state saved separately from `.kerf` projects (do not bump
  the project format).
- Match the existing code style, the UI theme (`theme.h`), the help system (`help_text.h`) and the
  headless script tests (`tests/scripts`, screenshots).
- No device in the sandbox: be truthful in the README's "What has been tested" about what ran only
  on a PC, under Wine or under qemu.

## How to work

1. Read the sources above. Then **ask me the open questions with AskUserQuestion** (4 per call at
   most): where Resona lives in the UI (new page set vs. its own mode), which controls mapping, which
   parts may be simplified (reverb, vocoder band count, number of inputs), whether to keep the
   arpeggiator and multiple inputs in v1.
2. Write a short plan into `handheld/PLAN-RESONA.md` (phases, each ending in a green build and a
   local commit): (0) DSP primitives + tests and a CPU benchmark; (1) engines, vocoder, character;
   (2) harmony, pitch detector, arpeggiator, scheduler; (3) space (delay, reverb, comp, limiter);
   (4) page, controls, help, scripts; (5) packaging, README, changelog, version bump; (6) device
   checklist for me to run on the RG35XX H.
3. Build and test as the README says (`cmake`, `ctest`, sanitizers where the project uses them). After
   each phase: build, tests, local commit (end messages with the usual Co-Authored-By line), a
   three-line report. Do not push; do not publish a release.
4. For porting fidelity: where Resona's behaviour is subjective (levels, trims, glide times), keep the
   web values (`VOC_MAKEUP`, `WET_MAKEUP`, `ENGINE_TRIM`, `P_DEFAULT`, `D`) as the starting point and
   give me a headless render (WAV) of the same input through both versions' equivalent settings if you
   can, so I can compare by ear.
5. If usage gets tight, finish the phase in progress and stop with the plan file up to date.
