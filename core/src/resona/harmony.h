#pragma once

// Resona's harmony (resona.html, "harmony"): scales, the triad on each degree, its voicing on the
// pads, the choice of the next degree (weighted, pulled towards what the room plays), the
// arpeggio's notes, and the snapping of a sung pitch to the scale. Pure functions and one small
// state struct; nothing here allocates.

#include <array>
#include <cstdint>

#include "dsp.h"
#include "params.h"

namespace kerf::resona
{
    struct ScaleDef
    {
        int size;
        int steps[7];
    };

    const ScaleDef& scaleDef (Scale s) noexcept;
    const char* scaleName (Scale s) noexcept;       // in English (the web app's are Portuguese)
    const char* noteName (int pc) noexcept;          // C, C#, ...

    // scaleNote(idx): semitones of scale degree idx (any integer; wraps by octaves).
    int scaleNote (Scale s, int idx) noexcept;
    // stepTo(d, target, std)
    int stepTo (Scale s, int d, double target, int stdSteps) noexcept;

    struct ChordShape { int r, t, f; };
    ChordShape chordShape (Scale s, int degree) noexcept;
    // chordPcs(d): pitch classes of the triad on degree d, with the root note `root` (0..11).
    std::array<int, 3> chordPcs (Scale s, int root, int degree) noexcept;
    std::array<int, 4> voicingOf (Voicing v, const ChordShape& c) noexcept;

    // chordLabel: roman numeral, lower case for minor, ° diminished, + augmented (UTF-8).
    void chordLabel (Scale s, int degree, char* out, int size) noexcept;

    // snapToScale(midi)
    int snapToScale (Scale s, int root, double midi) noexcept;

    // chooseDegree(): the weights of the web app (DEG_WEIGHT7 for 7-note scales), the current
    // degree made unlikely, pulled towards the room's pitch-class histogram by `snap`.
    int chooseDegree (Scale s, int root, int current, const float pcHist[12], float snap, Rng& rng) noexcept;

    // chordPeriod(): ~18 s slow .. ~5 s fast, +-25 %.
    float chordPeriod (float speed, Rng& rng) noexcept;

    // The chord that sounds and the arpeggio built on it (applyChord + buildArp).
    struct Chord
    {
        int degree = 0;
        float root = 50;                 // chordRoot, MIDI
        float notes[4] = {};             // chordNotes (the voicing), MIDI
        int noteCount = 4;               // how many of notes[] are used (fixed chord: the ticked degrees, up to 4)
        int arpCount = 0;
        float arp[21] = {};              // arpTones: up to 7 degrees x 3 octaves, sorted
        char label[8] = "I";

        // applyChord(): computes everything for `degree` with the parameters in p. With
        // p.chordFixed the degree is always I and the notes are the ticked degrees.
        void apply (const Params& p, int degree) noexcept;
    };
}
