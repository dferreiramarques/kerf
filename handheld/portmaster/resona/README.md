# Resona for PortMaster

Ambient resynthesis for aarch64 handhelds (written for the Anbernic RG35XX H on muOS). Resona
listens to a USB microphone, or to a hum of its own when there is none, and answers with chords,
arpeggios, grains and a long reverb.

**Install.** muOS: copy the `resona` folder to `ports` and `Resona.sh` to `ROMS/PORTS`. Knulli and
most others: copy both together to `roms/ports`.

**Play.** D-pad or L1 / R1 pick a node; the left stick moves its two controls; the right stick
moves the node on the map. L2 / R2 held: fine / coarse. A: input on / off (entrada) or next engine
(A, B). X: put the node back. Y: arpeggio. Select: map / setup. Start: menu (help is there). Hold
SELECT + START for one second to quit.

**HDMI.** Plug in a TV or projector and the constellation fills it; the controls stay on the
handheld's screen, or (if the handheld's screen goes dark) sit in a corner of the TV and fade
when you leave them. `stage = off` in `resona.cfg` turns this off.

**Files** (in this folder): `resona.cfg` (settings), `resona-state.txt` (your sound, saved by
itself), `resona-log.txt` (a line a minute with the audio's share of the CPU), `log.txt`.
`resona_bench.aarch64` prints how much of one core each part of the sound takes.

Version 0.1.0 has not yet been started on a handheld.
