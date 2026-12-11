# Kerf — Sample Slicer & Sequencer

A browser-based sample slicer and 16-step sequencer with effects chain, built with ethical AI as a core philosophy.

## Features

- 🎙️ **Audio Import & Recording** - Load samples or record directly from microphone
- 🔪 **Smart Transient Detection** - Auto-detect transients with adjustable sensitivity
- 🎛️ **Live Parameter Control** - Adjust in/out, pitch, volume, pan in real-time with instant retrigger
- 🎹 **Dual MIDI Modes**
  - **Trigger Mode**: Each MIDI note triggers a different slice
  - **Sampler Mode**: Play a selected slice at different pitches (piano layout)
- 🎵 **16-Step Sequencer** - Pattern-based playback with scene management
- 📊 **Multi-Effects Chain** (Compressor → Decimator → Overdrive → Reverb)
  - Compressor (ratio, mix)
  - Decimator (bit depth, mix)
  - Overdrive (drive, mix)
  - Reverb (mode, mix)
- 💾 **Project Save/Load** - Export and import projects as ZIP files
- 📁 **WAV Export** - Export individual slices or full audio
- 🎨 **Vibe-Coded** - Built from scratch with Claude.ai
- 📱 **PWA Ready** - Install as desktop app, works offline

## Installation

### Desktop (PWA)

1. Open **kerf.html** in a modern browser (Chrome, Edge, Firefox, Safari) — or visit [kerf.monco.io/kerf.html](https://kerf.monco.io/kerf.html)
2. Click the **Install** button (usually in the address bar) or use the browser menu
3. Kerf will install as a native desktop app

### Desktop (Windows installer)

Download the native Windows build from [kerf.monco.io](https://kerf.monco.io) — no browser required.

### Kerf Lite (VST3, beta)

A free VST3 instrument for Windows 10/11 (x64) with just the Slicer from the web app — no sequencer and no effects chain. Get the installer at [kerf.monco.io](https://kerf.monco.io); source and build notes are in [`plugin/`](plugin/README.md).

### Handheld (Anbernic RG35XX H, test build)

A native port of the slicer and the 16-step sequencer for the Anbernic RG35XX H (muOS, installed through
PortMaster): the left stick sets where a slice starts and the right stick where it ends. It is an early
test build. Screenshots and the install steps are on [kerf.monco.io](https://kerf.monco.io/#handheld); the
source is in [`handheld/`](handheld/README.md), with the shared engine in [`core/`](core/) and a few small
libraries in [`third_party/`](third_party/README.md). It is a separate C++ program built with CMake.

### Local Development

```bash
# Clone or download this repository
cd kerf

# Serve locally (required for service worker)
# Python 3
python -m http.server 8000

# Node.js
npx http-server

# Then open: http://localhost:8000
```

## Quick Start

1. **Load Audio**: Click the "+" button to import an audio file or "REC" to record
2. **Detect Slices**: Use "Auto Detect" to identify transients automatically
3. **Adjust Slices**: Double-click the waveform to create manual slices, or edit existing ones
4. **Play**: Click the PLAY button on any slice, or use QWERTY keyboard (A-L + W-P)
5. **MIDI**: Connect a MIDI controller (Trigger or Sampler mode)
6. **Sequencer**: Create patterns in the Sequencer tab, manage scenes

## Controls

### Keyboard Shortcuts

- **A-L (white keys)**: Trigger slices 0-14 (Trigger mode) / Piano C-D (Sampler mode)
- **W-P (black keys)**: Trigger slices 1-15 (Trigger mode) / Piano C#-D# (Sampler mode)
- **1-8**: Switch between 8 scenes
- **Spacebar**: Stop sequencer

### Mouse

- **Left Click**: Trigger slice / Click keyboard key
- **Double Click Waveform**: Create new slice at that position
- **Drag In/Out Sliders**: Adjust slice boundaries with live retrigger
- **MIDI Controller**: Play slices with variable pitch in Sampler mode

## Modes

### Trigger Mode
- Each MIDI note or key corresponds to a different slice
- Native keyboard shows only configured slices
- Best for playing multi-sample kits

### Sampler Mode
- Single slice played at different pitches based on MIDI note
- Piano layout: A=C4 (middle C), higher notes = higher pitches
- MIDI external only (virtual keyboard disabled)
- Best for pitch-accurate sample playback

## Effects

Chained in this order: Compressor → Decimator → Overdrive → Reverb.

### Compressor
- **Ratio**: Compression amount (1.0–8.0)
- **Mix**: Dry to wet blend

### Decimator
- **Depth**: Bit depth, 2–16 bits (lower = more degradation)
- **Mix**: Dry to wet blend

### Overdrive
- **Drive**: Amount of saturation
- **Mix**: Dry to wet blend

### Reverb
- **Mode**: Short or Long
- **Mix**: Dry (0%) to Wet (100%) blend
- Default: 0% (off)

## File Export

- **WAV Export**: Export individual slices or full audio at original quality
- **Project Save**: Save all slices, patterns, and settings as ZIP
- **Project Load**: Restore entire projects

## Project Structure

```
kerf/
├── index.html           # Product/landing page (kerf.monco.io)
├── kerf.html             # The app itself (PWA entry point)
├── manifest.json        # PWA configuration
├── service-worker.js    # Offline support
├── vendor/              # JSZip and the Tauri plugin bundle
├── scripts/             # Build helpers for the desktop app
├── src-tauri/           # Windows desktop app (Tauri)
├── plugin/              # Kerf Lite VST3 (JUCE, its own CMake project)
├── core/                # Engine shared by the handheld port (slicer, sequencer, projects) and its tests
├── handheld/            # Handheld port for the Anbernic RG35XX H (SDL2, CMake, PortMaster package)
├── third_party/         # Small libraries used by core/ and handheld/ (dr_libs, font8x8), with licences
├── downloads/           # Windows installers: desktop app and Kerf Lite VST3
├── images/              # Pictures for the landing page (index.html)
└── README.md           # This file
```

## Browser Support

- ✅ Chrome/Chromium 90+
- ✅ Firefox 88+
- ✅ Safari 14+
- ✅ Edge 90+

Web Audio API, File API, and Service Workers required.

MIDI controllers need Web MIDI: Chrome, Edge or Firefox. Safari doesn't support it, so on Safari play the slices from the computer keyboard.

## Design Philosophy

**Ethical use of AI**: Kerf is vibe-coded from scratch with Claude.ai as ideation and coding partner. The tool prioritizes:
- User control over automation
- Transparent parameter behavior
- Live feedback on all actions
- Offline-first architecture

## Roadmap - Mobile UI

**Next Version TODO:**
- Responsive UI for mobile/tablet
- Touch-optimized controls
- Vertical layout option
- Smaller screen breakpoints
- Mobile-safe waveform display
- Swipe gestures for navigation

The Editor tab has a mobile layout; the rest of the app is still desktop-first.

## Releasing

Releases are built by CI. Bump the version in `plugin/CMakeLists.txt`, `plugin/installer/KerfLite.iss`,
`src-tauri/tauri.conf.json` and `src-tauri/Cargo.toml` (plus the `kerf` entry in `src-tauri/Cargo.lock`),
add the changes to [CHANGELOG.md](CHANGELOG.md), commit, then push a matching tag:

```
git tag -a v0.1.2 -m "Kerf 0.1.2"
git push origin main v0.1.2
```

`.github/workflows/release.yml` then builds and tests Kerf Lite on a Windows runner, builds its installer,
the raw .vst3 zip and the desktop app, publishes a GitHub release, and commits the files to `downloads/`
with `index.html` pointing at them - which is what kerf.monco.io serves. If any step fails, nothing is
published and the site keeps the previous version.

The handheld port is not part of that workflow. Its PortMaster and Windows packages are built with
`handheld/tools/build-release.sh` (see [`handheld/README.md`](handheld/README.md)). Every tag that starts
with `v` runs the workflow above, which would fail for a handheld version, so give handheld releases a tag
with another prefix, for example `handheld-0.5.0`.

## Privacy

Nothing you create is sent to a server: your data stays in your browser. Privacy policy: <https://kerf.monco.io/privacy.html>

## License

MIT License - See LICENSE file for details

## Credits

**a David Marques design**  
vibe coded from scratch with Claude.ai as ideation and coding pal  
MIT License  

**a Monco.io product**

[Support on Ko-fi](https://ko-fi.com/dferreiramarques)

---

Made with ❤️ by monco.io studio
