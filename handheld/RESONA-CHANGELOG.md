# Resona changes

## 0.1.8

- **Chords that stay put**: SETTINGS > "chords" > "fixed". The chord no longer moves; the pads
  sound the ticked "degrees" of the root's scale (only I: one note, always the same; more degrees:
  more voices, up to four), and the arpeggio plays the same degrees. "wander" is the old way.
- **A tempo**: SETTINGS > "tempo", "free" (as before) or 40 to 240 BPM. With a tempo, A's and B's
  pulses are whole sixteenths on one grid (how many still comes from how far each is from life on
  the map), the echo follows, and with "wander" the chord changes every 1 to 16 bars
  ("chord every"), on the bar line.
- **Input gain**: SETTINGS > "input gain", -12 to +30 dB before everything (`input_gain` in
  `resona.cfg`).
- The SETTINGS page scrolls; the map's title says "fixed" and the tempo when they are on.
- Tried in the PC build and tests only.

## 0.1.7

- **All in English, also outside the app**: the stage window on a PC is titled "Resona — stage"
  (it said "palco"), and the package's screenshot (`resona/screenshot.png`, shown by the ports menu)
  is the English map page; it still showed the Portuguese pages of 0.1.0.

## 0.1.6

- **Two screens, second try.** On the RG35XX H, 0.1.5 left the handheld's screen dark and made the
  TV flicker between the stage and the controls: the framebuffer driver reports half its real row
  length (2560 bytes for 1280 pixels), so the "free" rows 0.1.5 wrote the controls into were the
  TV's second page, and screen 1's layer pointed past the end of the memory. The controls now go in
  a buffer of their own from the kernel's ION allocator; the TV's framebuffer is not touched. The
  log also lists what the display driver shows on each screen once the layer is on. Seen working
  on the RG35XX H (muOS 2606.0, its HDMI mirror off): the synth on the handheld's screen, only the
  stage on the TV, the sound from the handheld.

## 0.1.5

- **Two screens, a try**: SETTINGS > "screens" (`stage = dual` in `resona.cfg`), read when Resona
  starts. With HDMI on under muOS, "TV + handheld" puts the controls on the handheld's own screen
  and only the stage on the TV, the way muOS's mirror reaches that screen (the display driver's
  second screen, a layer that reads a part of the framebuffer the TV does not show; see
  `lcd_out.h`). Every step goes to the log; when one fails the controls stay on the TV as before.
  Not yet tried on a device. The handheld's screen being on may disturb HDMI sound as muOS's mirror
  does: "sound out" on "auto" plays on the handheld's own output.
- The version number on the SETTINGS page moved up a line (it covered the hints).

## 0.1.4

- **Where the sound goes**: a "sound out" row on the SETTINGS page and `audio_out` in
  `resona.cfg`. "auto" (the default) plays on a USB output if there is one, else on the first
  output whose name does not say HDMI, else on the system's default; "system default" leaves it to
  muOS (HDMI too); the other choices are the outputs SDL lists, by name. Changing it moves the
  sound at once, the engine keeps playing. The log lists the outputs found and the one used.
  Seen on the RG35XX H: SDL lists `audiocodec` and `ahubhdmi`; "auto" took `audiocodec`, and
  switching between outputs while playing worked. HDMI sound is clean with muOS's mirror off and
  distorted with it on.

## 0.1.3

- **The aurora's colours**: two rows on the SETTINGS page, "aurora hue" (turns the stage's colours
  round the colour wheel, 10° a step) and "aurora colour" (their strength, 0 % grey to 200 %). They
  change the external screen's picture as you move them and are kept in `resona.cfg`
  (`stage_hue`, `stage_saturation`).

## 0.1.2

- **Snapshots**: Start menu > snapshots keeps the whole sound (every parameter and where each node
  is) in one of eight slots, and puts it back. A loads a slot, X saves the sound in it (Space and 1
  on a keyboard). Each slot shows its root, scale, engines and whether the arpeggio is on. They are
  kept as `snapshots/snapshot-<n>.txt` next to the program.

## 0.1.1

- **The sound no longer stutters on the RG35XX H** (heard on the device: no stutter). 0.1.0
  took 49 % of an A53 core for the audio there, and one callback in a few took 192 % of its time:
  the sound card ran dry. Most of it was the reverb, which did all of its long work in one go
  every 2048 samples. The reverb is now a convolution in three stages (256 / 2048 / 16384) and the
  two long ones run on a thread of their own, on another core, one block ahead of when they are
  heard. The sound is the same, to the bit.
- **In English**: every word on screen, the help and the messages. The nodes are input, room,
  life, A, B, voice, grain, space, echo, out and drift; files and scripts keep the web app's ids, so
  a saved sound loads as it was.
- **Check for updates** in the Start menu: asks GitHub whether there is a newer Resona for
  handhelds and, with A again, puts it in place (your settings and your sound stay; the old
  program is kept). Start Resona again afterwards. No such release has been published yet.
- `resona_bench` prints each part's slowest block too, and the log's minute line the reverb
  thread's share of a core.

## 0.1.0

- **First version of Resona for handhelds**, a port of the web app on Kerf's handheld code: the
  whole sound (engines, vocoder, harmony and arpeggio, grains, pitch and room analysis, chorus,
  delay, convolution reverb, compressor and limiter) and the constellation of eleven nodes, played
  with the two sticks. A setup page, a menu, two help pages, a settings file and a sound that is
  saved by itself.
- Listens to the input the Record page of Kerf would use (including USB microphones without a
  kernel driver), or to a hum of its own when there is none.
- **An external screen shows the stage** (the web app's projector view): with HDMI plugged in, the
  constellation fills the TV while the controls stay on the handheld's screen, or, when the TV is
  the only screen, sit in a corner panel that fades when the controls rest. Unplugging brings
  everything back. `stage` and `panel_seconds` in `resona.cfg`; `--stage window` on a PC.
- Ran on an RG35XX H (muOS): it sounded, and stuttered (see 0.1.1).
