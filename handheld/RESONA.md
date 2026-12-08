# Resona for handhelds

Resona is an ambient resynthesis instrument: it listens to a microphone and answers with chords,
arpeggios, grains, a vocoder and a long reverb. This is its port from the web app to handhelds
such as the Anbernic RG35XX H (muOS, aarch64, 640x480, two sticks), built on Kerf's handheld code.
It is a program of its own, next to Kerf: its own launcher, package, settings and version
(0.1.8). Kerf itself is not changed by it.

**0.1.0 ran on an RG35XX H and stuttered; 0.1.1 played there without stutter. 0.1.2 (snapshots)
has not been run on the device yet.** See "What has been tested".

Without a microphone Resona listens to a hum of its own (the internal seed), so it always sounds.

## Folders

| | |
|--|--|
| `core/src/resona/` | the sound: DSP, engines, harmony, pitch, space, `ResonaEngine` (no UI, no allocation while rendering) |
| `core/tests/test_resona_*.cpp` | its tests |
| `core/tools/resona_bench.cpp`, `resona_render.cpp` | CPU share per part; a WAV render without a window |
| `handheld/src/resona/` | the program: pages, input, settings, scripts, `main_resona.cpp` (SDL) |
| `handheld/tests/test_resona_ui.cpp`, `tests/scripts/resona_*.txt` | interface tests and scripted sessions |
| `handheld/portmaster/Resona.sh`, `portmaster/resona/` | the PortMaster launcher and its metadata |
| `handheld/tools/build-resona-release.sh` | builds both packages with Zig |

## Build and test on a PC

As for Kerf (see README.md). `cmake -S handheld -B build/handheld` builds `resona_headless`, the
tests and, when SDL2 is found, the `resona` program. `ctest` runs the core tests, the UI tests and
the four scripts. `resona_headless --script FILE [--audio-out out.wav] [--fake-input]` runs a
session without a window; `shot NAME.png` in a script saves the screen.

The packages:

    SDL2_WIN=/path/to/SDL2-2.30.11/x86_64-w64-mingw32 bash handheld/tools/build-resona-release.sh

gives `dist/Resona-handheld-0.1.8-windows-x64.zip` and
`dist/Resona-handheld-0.1.8-portmaster-aarch64.zip` (with `resona_bench.aarch64` and `update.sh`),
and `dist/SHA256SUMS-resona-0.1.8.txt`.

## Controls

The keyboard is Kerf's, so both programs feel the same on a PC.

| Pad | Keyboard | |
|--|--|--|
| D-pad up/down, L1 / R1 | arrows, Q / R | previous / next node |
| Left stick | Z X C V | the node's two controls (its XY pad; on drift, the drift) |
| Right stick | N M , . | move the node on the map |
| L2 / R2 held | Ctrl / Shift | fine (x0.2) / coarse (x3) |
| A | Space / Enter | on input: input on / off; on A / B: next engine |
| X | 1 | put the node back in its place |
| Y | 2 | arpeggio on / off |
| Select | 3 | MAP / SETTINGS page |
| B | Esc | back / close |
| Start | Tab | menu: continue, settings, snapshots, help, check for updates, reset the map, quit |
| Select + Start held 1 s | 3 + Tab | quit |
| | F1 / F11 | help / fullscreen |

The nodes are those of the web app, named in English: input, room, life, A, B, voice, grain,
space, echo, out and drift (files and scripts keep the web app's ids: entrada, sala, vida, A, B,
voz, grao, espaco, eco, saida, deriva). As in the web app, how far nodes are from each other sets
how fast things move. The SETTINGS page holds scale, root, voicing, both engines, the arpeggio, the input and its
channels, and resetting the map; it scrolls (an arrow at the right edge says there is more).

Three rows are not in the web app:
- **chords**: "wander" (as in the web app: the chord moves on its own, pulled towards what the
  input plays) or "fixed": the chord stays on the root; the pads and FM voices sound the ticked
  "degrees" of the root's scale (I alone: one note; I, III and V: the triad; up to four notes, the
  pads play the first three), and the arpeggio plays the same degrees. It changes only when you
  change the root, the scale or the degrees.
- **tempo**: "free" (life's X sets the pulse, chords come every 5 to 18 s) or 40 to 240 BPM. With a
  tempo, the pulse's unit is a sixteenth note; engine A and B pulse every so many sixteenths (how
  far each is from life on the map, 1 to 16, as before), on a common grid; the echo's time is in
  sixteenths too.
- **chord every**: with a tempo and "wander", the chord changes every 1, 2, 4, 8 or 16 bars of four
  beats, on the bar line (a note the input insists on brings it to the next bar line).

**input gain** (`input_gain` in `resona.cfg`, -12 to +30 dB) raises or lowers the input before
everything: what is heard dry and what Resona listens to.

## An external screen (HDMI)

Plug a TV or a projector into the handheld and Resona shows its stage there: the web app's
projector view, the constellation without words (an aurora that follows the chord, the nodes as
lights breathing smoke, each node's XY value as a small light beside it, sparks from vida to the
engine that plays a beat, the drift's ghost). The controls never move away from the pad:

- **Two screens** (the handheld's own and the external one): the controls stay on the handheld's
  640x480 screen and the stage fills the other.
- **The big screen alone** (the system turned the handheld's screen off for HDMI): the stage fills
  it and the controls sit in a corner as a sharp, whole-pixel 640x480 panel (2x from 4K). The
  panel fades out after `panel_seconds` (4) of rest and comes back with the first touch; on the
  setup page, in the menu and in the help it stays.
- Unplugged, everything goes back to the handheld's screen by itself. Screens are looked at when
  SDL reports a change and every two seconds.

The SETTINGS page's "aurora hue" and "aurora colour" turn the stage's colours round the colour
wheel and make them stronger or greyer (`stage_hue`, `stage_saturation` in `resona.cfg`).

**On the RG35XX H with muOS** (seen with 0.1.2 to 0.1.4): with HDMI on, muOS gives programs one
1280x720 screen, so Resona shows the stage full screen with the controls in the corner panel. muOS
offers the TV alone or its "mirror" (the handheld's screen shows a copy of the TV's picture: its
`mudisp mirror` puts the framebuffer on the second display); it has no way to give each screen its
own picture. With the mirror off, HDMI sound was heard clean, in Resona and in muOS; with the
mirror on, it was heard distorted. SDL lists two outputs there, `audiocodec` (the handheld's own
sound) and `ahubhdmi` (HDMI): "sound out" on "auto" takes `audiocodec`, choose `ahubhdmi` for the
TV.

SETTINGS > "screens" set to "TV + handheld" (`stage = dual`, from the next start) tries to do what
muOS does not: the controls on the handheld's screen while the TV shows only the stage. It reaches
the handheld's screen the way muOS's mirror does (`src/resona/lcd_out.h`): the display driver's
second screen switched on, a layer there that reads a buffer of its own (from the kernel's ION
allocator), the controls copied into it each frame; the TV's framebuffer is not touched. Seen
working on the RG35XX H (muOS 2606.0, mirror off) with 0.1.6: the synth on the handheld, the stage
on the TV, the sound on the handheld's output. (0.1.5's way, a part of the framebuffer, made the
TV flicker: see the changelog.) The log says how far it got ("two screens: ..."), and anything
that fails leaves the controls on the TV.

`stage = auto` in `resona.cfg` does all this; `stage = off` never shows it; `stage = window` (or
`--stage window`) opens it in a second window on a PC. On a PC, `--fullscreen` on a big monitor is
the "big screen alone" case. The stage is drawn small (320x180 lights over a 160x90 background,
in the screen's shape) and scaled up by the GPU, at 30 frames a second; the log says what it
costs ("stage N % of a core").

## Input

Resona uses Kerf's input code, as the Record page does: the system's audio inputs, and (with
`usb_audio = 1`) USB microphones that the kernel has no driver for. It listens to one channel or
to the mix of a pair, resampled to 48 kHz. An input that is unplugged and comes back is opened
again. Without any input, or with entrada off, the internal seed plays.

## Settings and files

Next to the program: `resona.cfg` (audio buffer and rate, `usb_audio`, the input and its
channels, button swaps, stick speed and deadzone, fullscreen, window scale, `power_save`, `stage`,
`panel_seconds`, `input_gain`, the pad's axes and buttons), `snapshots/` (the eight snapshots), `resona-state.txt` (the sound: every parameter and the place of each
node, saved a second after a change and on quitting) and `resona-log.txt` (start-up, audio, and a line
at 10 s and then every minute with the audio's share of one core, its worst block, the reverb
thread's share, and how often the input ran short or over; the screens found, where the stage went and its share of a core). A scripted run (`--script`) saves nothing. On PortMaster `log.txt` also gets the launcher's output.

## Snapshots

Start menu > snapshots: eight slots, each holding a whole sound (every parameter and the place of
each node, as `resona-state.txt` does). A (Space) loads the slot and closes the list; X (1) saves
the sound as it is now in the slot, over what was there; B (Esc) goes back. A slot reads its root,
scale and engines ("D minor · pad + drops · arp"). They are files, `snapshots/snapshot-1.txt` to
`snapshot-8.txt` next to the program, so they can be copied to and from a PC. A loaded snapshot also
becomes the sound Resona starts with next time. The settings (`resona.cfg`: the input, the pad) are
not part of a snapshot.

## Updates

Start menu > check for updates runs `resona/update.sh` (after Kerf's updater, with Kerf's
`updater.h` in the program). It asks GitHub for the release `resona-muOS` of
dferreiramarques/kerf; when that holds a newer `Resona-handheld-<version>-portmaster-aarch64.zip`,
the item reads "get Resona <version>" and A again downloads it, checks it against
`SHA256SUMS-resona-<version>.txt` from the same release, checks that the new program starts, and
puts the files in place (`Resona.sh` too). `resona.cfg`, `resona-state.txt` and the logs stay; the
old program is kept as `resona.aarch64.prev`. Start Resona again to use the new one. Offline, or
with no such release, it says so and nothing changes. Only the PortMaster package has the script;
elsewhere the item says updates are for the handheld package. **No `resona-muOS` release has been
published yet**: to make one, upload the PortMaster zip and its SHA256SUMS file built by
`build-resona-release.sh` to a release with that tag.

## Battery

As in Kerf: 60 frames a second while something moves, 30 while an input is heard, 15 when nothing
changes; an unchanged frame is not drawn again; the input is read every 10 ms. With an external
screen the stage moves by itself, so it is drawn 30 times a second. The sound is
rendered in the audio callback only.

## What was simplified from the web app

- The vocoder has 8 bands; note voices are capped at 16 and grains at 24 (the oldest is stolen).
- The reverb is the web app's convolution (3.2 s), done as a partitioned convolver in three stages
  (256 / 2048 / 16384 samples); the two long ones run on a thread of their own (see `convolver.h`).
- The compressor follows Chromium's curve and makeup, with a simpler (one-pole) level detector.
- No echo cancellation, so no speakers / headphones output choice: use headphones with a mic.
- The projector view is the stage on an external screen (above), with fewer puffs of smoke than
  the web app's (at most 400, a little stronger each) and drawn at a low resolution. There is no
  slow rotation of the constellation.
- One input at a time; no looping of a sound file as the input.
- The values that shape the sound (`VOC_MAKEUP`, `WET_MAKEUP`, `ENGINE_TRIM`, `P_DEFAULT`, `D`)
  are the web app's.

## What has been tested

**On the RG35XX H (muOS, SDL 2.28.5), 0.1.0** started from the PortMaster package, found the pad,
opened ALSA at 48 kHz in blocks of 512 and played the seed. Its log read "audio 49.0 % of a core
(worst block 192 %)", and the launcher's log was full of ALSA underruns: the stutter that was
heard. `resona_bench` on the device (CPU at 1.8 GHz, governor schedutil): the reverb alone 24.1 %
of a core, the whole engine 33.3 % at the defaults and 46.1 % in the heaviest settings, about 8 to
10 times the PC's figures. The reverb did all of its long work in one block of four, which made
the worst block. Pad, sticks, HDMI and a microphone were not reported on.

**0.1.1** reworks the reverb for this (three stages, the long two on a thread of their own). On the
device it played without stutter (heard by David; its log has not been read yet). **0.1.2**
(snapshots) has not been run on the device.

Everything below ran on a Windows 11 PC (Ryzen 5 4600H) and in WSL (Debian) on it.

- Core: 49 tests / 193248 checks, green with MSVC, GCC 14, GCC with ASan + UBSan and GCC with
  ThreadSanitizer (no reports); 0.1.0's 46 tests also as aarch64 binaries (Zig,
  `-mcpu=cortex_a53`) under qemu-user (not repeated for 0.1.1: no qemu at hand). They cover the Web Audio building blocks,
  the convolver against direct convolution (two and three stages, with and without its thread, the
  thread giving the same output to the bit), the engines, the harmony and pitch detector, that
  rendering never allocates, that the output does not depend on the host's buffer size, and that
  Resona sounds without a microphone.
- Program: 21 interface tests (one walks the update check with a pretend updater, one saves a
  snapshot, changes the sound and loads it back, to the scale and the nodes' places) and 5 scripted
  sessions (the nodes, the setup page and
  menu, the seed without an input, listening to a pretend input, the stage), green with MSVC, GCC 14 and GCC
  ASan + UBSan.
- The Windows package made by `build-resona-release.sh` (Zig) ran on the PC with real audio
  (WASAPI, 48 kHz, 480-frame blocks): two scripted sessions with a pretend input (the checks
  passed, the screen was right, the log read 4.7 % of a core for the audio) and one start without
  a script, closed from the window, which wrote `resona.cfg` and `resona-state.txt`. It has not
  been played by hand with a pad or a real microphone.
- The aarch64 build links against a stand-in libSDL2, as Kerf's does; 0.1.0's ran on the device
  (above), 0.1.1's has not been started.
- `update.sh` ran in WSL against a pretend `curl` (no network): offline, no release, up to date,
  a newer version, and a whole install from a pretend release made with the real `Resona.sh` (the
  settings stayed, the old program was kept, the launcher was replaced). It has not talked to
  GitHub, and no release exists for it to find.
- The English screens were looked at in screenshots (map, settings, menu, help, snapshots): every
  line fits.
- The external screen: the stage's rules (where it goes for one or two screens, the panel's size
  and fading) have unit tests, the stage itself has tests (each node lit where it is, the same
  picture twice from the same seed) and a scripted session that uses the controls while it is
  shown. On the PC (one 1920x1080 monitor) the Windows build ran with the stage in a second window
  and full screen with the controls' panel on it (screenshot looked at); the stage cost 2.5 % of
  a core there. **Two real screens at once have not been tried** (no second display on the test
  PC), and nothing is known yet of what muOS tells SDL when HDMI is plugged into the RG35XX H:
  whether it reports two screens, or one (the TV) at its own size, or keeps saying 640x480 while it
  scales the picture to the TV. In the last case Resona cannot tell and shows only the controls,
  as before. The log's `screens:` line says which.
- CPU on the PC (`resona_bench`, 0.1.1): the audio thread takes 2.4 % of one core at the defaults
  and the reverb's thread 1.2 % more (3.7 % all in one thread; 0.1.0 took 4.1 %); 4.4 % + 1.5 % in
  the heaviest settings. The slowest block fell from 33 % of its time (all in one thread) to 7 %.
  On the A53 that would put the audio thread near 22 % of a core at the defaults, if the device
  keeps the PC's ratio; the budget is 30 to 40 %.
- Renders made with `resona_render` (48 kHz, float WAV, not shipped): the seed at defaults, rms
  -21.4 dBFS, peak -5.5 dBFS; another seed, peak -0.1 dBFS; dense settings, rms -19.9 dBFS; a
  synthetic hummed input, rms -16.0 dBFS, peak -0.9 dBFS. They have been measured, not compared
  by ear with the web app.

## Device checklist

See "Device checklist" in `PLAN-RESONA.md`.
