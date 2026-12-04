# Resona changes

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
- Not yet started on a handheld; see "What has been tested" in RESONA.md.
