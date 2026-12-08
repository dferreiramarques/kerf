# Resona for PortMaster

Ambient resynthesis for aarch64 handhelds (written for the Anbernic RG35XX H on muOS). Resona
listens to a USB microphone, or to a hum of its own when there is none, and answers with chords,
arpeggios, grains and a long reverb.

**Install.** muOS: copy the `resona` folder to `ports` and `Resona.sh` to `ROMS/PORTS`. Knulli and
most others: copy both together to `roms/ports`.

**Play.** D-pad or L1 / R1 pick a node; the left stick moves its two controls; the right stick
moves the node on the map. L2 / R2 held: fine / coarse. A: input on / off (input) or next engine
(A, B). X: put the node back. Y: arpeggio. Select: MAP / SETTINGS. Start: menu (snapshots, help
and the update check are there). Hold
SELECT + START for one second to quit.

**HDMI.** Plug in a TV or projector and the constellation fills it; the controls stay on the
handheld's screen, or (if the handheld's screen goes dark) sit in a corner of the TV and fade
when you leave them. `stage = off` in `resona.cfg` turns this off.

**Files** (in this folder): `resona.cfg` (settings), `resona-state.txt` (your sound, saved by
itself), `resona-log.txt` (a line a minute with the audio's share of the CPU), `log.txt`.
`snapshots/` (eight saved sounds: Start > snapshots, A loads, X saves). `resona_bench.aarch64` prints how much of one core each part of the sound takes. `update.sh` is
what "check for updates" in the menu runs.

Version 0.1.8 (SETTINGS: "chords" fixed on chosen degrees, a "tempo" in BPM with chords every so many bars, "input gain"). With HDMI on, SETTINGS > "screens" > "TV + handheld" (muOS's HDMI mirror off) puts the controls on the handheld and only the stage on the TV, seen working on an RG35XX H with muOS 2606.0. 0.1.0 ran on an RG35XX H and its sound stuttered; 0.1.1 played there without
stutter. 0.1.2 adds snapshots and has not yet been run on one.
