# Changelog

## 0.2.4 (Beta)

Kerf (browser and desktop app):

- The pedalboard's Add tile is always there: with every pedal on the board its + is dimmed and the tile says so.
- The pedalboard's sideways scrollbar follows the theme: a light bar on a dark track in the dark theme.

Kerf Lite (VST3): rebuilt by CI, no functional changes.

## 0.2.3 (Beta)

Kerf Lite (VST3):

- Kerf Lite tells you when a newer version is out: when its window opens it checks kerf.monco.io and, if there is a newer version, shows a notice in the header with a Download button (opens the download page) and Later (hides it until the next version). Without a network connection nothing is shown. Kerf Lite 0.2.2 and earlier never check, so update to 0.2.3 by hand once.

Kerf (browser and desktop app): no functional changes.

## 0.2.2 (Beta)

Kerf (browser and desktop app):

- A new project's pedalboard starts with Comp and Reverb only. The other pedals come in through a "+" footswitch next to Bypass, which opens an "Add a pedal" dialog; a pedal you add is switched on. Older projects keep their pedals and order.
- Comp, Drive, Bits and Reverb have the "⋯" button with all their controls, like the monco pedals, and new parameters: Comp gets Target and Output, Drive gets Tone, Shape (soft/hard) and Output, Bits gets Downsample and Output, and Reverb gets Size, Decay and Tone. At their defaults the sound is unchanged.
- The Reverb respects its place on the pedalboard: its long tail now comes from the monco-fx engine (0.2.0) instead of a fixed reverb on the output, so pedals after it process the tail too. Exported slices include the tail, and an exported sequencer loop wraps it to the start. The tail is now mono before the pan.
- The desktop app tells you when a newer version is out, with a link to the download page.

Kerf Lite (VST3): rebuilt by CI, no functional changes.

## 0.2.1 (Beta)

Kerf (browser and desktop app):

- The monco pedals run in the background (a Web Worker): with Green Ringer, Valve Channel or Kappa 60 on, playing a slice no longer waits for the engine. Kerf plays the last result for that slice (or the dry sound) while it is processed, then precomputes every slice. Chains with only Comp, Bits, Drive and Reverb, bypass and WAV export work as before.

Kerf Lite (VST3): rebuilt by CI, no functional changes.

## 0.2.0 (Beta)

Kerf (browser and desktop app):

- A pedalboard: drag a pedal by its name to change the order the sound goes through, × takes a pedal off the board and Add puts it back. The order is saved in the project; older projects keep the usual order.
- Three new pedals from monco-fx: Green Ringer (octave-up fuzz), Valve Channel (valve mic preamp with console EQ) and Kappa Hybrid 60 (valve guitar preamp with a 12" cab). Each shows two controls; ⋯ opens all of them. They start off, so older projects sound the same.
- The effects run on the monco-fx engine, compiled to WebAssembly. Comp, Bits, Drive and Reverb sound exactly as before.
- Kerf opens with a sample already loaded: a voice saying "Hello World" (`samples/hello-world.wav`), in the desktop app too
- Turning Reverb off or bypassing the rack brings the dry sound back to full level
- The effects rack scrolls sideways when the pedals don't fit, so Bypass is always reachable
- The tour describes the pedalboard and the real order of the chain

Kerf Lite (VST3): rebuilt by CI, no functional changes.

## 0.1.1 (Beta)

Kerf (browser and desktop app):

- Fixed a reverb crash on long slices
- MIDI notes are accepted on all channels
- Projects save and restore all 8 scenes, with stereo audio
- Exporting a sequencer loop keeps the scene's step count, swing, 3-hit flams and stereo pan
- Deleting a slice reindexes scene patterns, mute, solo and multi-tempo
- Keyboard shortcuts no longer fire while typing in text fields
- A first-run product tour, and a mobile layout for the Editor
- The desktop app now includes all of the above (0.1.0 was built in August)

Kerf Lite (VST3): rebuilt by CI, no functional changes.

## 0.1.0 (Beta) - August 2026

First release: the browser app, the Windows desktop app and Kerf Lite.
