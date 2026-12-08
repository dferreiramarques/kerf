// Tests for Resona's harmony, pitch detector, room analysis, grains, seed and constellation
// (core/src/resona): the web app's formulas with values worked out by hand from resona.html.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "minitest.h"
#include "resona/constellation.h"
#include "resona/grains.h"
#include "resona/harmony.h"
#include "resona/pitch.h"
#include "resona/seed.h"

using namespace kerf::resona;

namespace
{
    constexpr double kRate = 48000.0;

    std::vector<float> tone (double freq, double seconds, float amp, double rate = kRate)
    {
        std::vector<float> v ((size_t) (seconds * rate));
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = amp * (float) (std::sin (2 * 3.14159265358979 * freq * (double) i / rate)
                                  + 0.3 * std::sin (4 * 3.14159265358979 * freq * (double) i / rate));
        return v;
    }
}

KTEST (ResonaHarmony, ScaleNotesWrapByOctaves)
{
    EXPECT_EQ (scaleNote (Scale::minor, 0), 0);
    EXPECT_EQ (scaleNote (Scale::minor, 2), 3);
    EXPECT_EQ (scaleNote (Scale::minor, 7), 12);
    EXPECT_EQ (scaleNote (Scale::minor, -1), -2);
    EXPECT_EQ (scaleNote (Scale::pentaMinor, 5), 12);
    EXPECT_EQ (scaleNote (Scale::wholeTone, -1), -2);
}

KTEST (ResonaHarmony, TriadsAndLabels)
{
    auto c = chordShape (Scale::minor, 0);
    EXPECT_EQ (c.r, 0); EXPECT_EQ (c.t, 3); EXPECT_EQ (c.f, 7);
    c = chordShape (Scale::minor, 1);                      // ii diminished
    EXPECT_EQ (c.r, 2); EXPECT_EQ (c.t, 5); EXPECT_EQ (c.f, 8);
    c = chordShape (Scale::major, 4);                      // V, root kept around the tonic
    EXPECT_EQ (c.r, -5); EXPECT_EQ (c.t, -1); EXPECT_EQ (c.f, 2);

    char l[8];
    chordLabel (Scale::minor, 0, l, 8); EXPECT_TEXT (l, "i");
    chordLabel (Scale::minor, 1, l, 8); EXPECT_TEXT (l, "ii\xC2\xB0");
    chordLabel (Scale::major, 4, l, 8); EXPECT_TEXT (l, "V");
    chordLabel (Scale::harmonicMinor, 2, l, 8); EXPECT_TEXT (l, "III+");

    const auto pcs = chordPcs (Scale::minor, 2, 0);       // D minor: D F A
    EXPECT_EQ (pcs[0], 2); EXPECT_EQ (pcs[1], 5); EXPECT_EQ (pcs[2], 9);
}

KTEST (ResonaHarmony, DefaultChordAndArpeggio)
{
    Params p;                                              // D minor, "fifth", degrees 1 3 5, 2 octaves
    Chord ch;
    ch.apply (p, 0);
    EXPECT_EQ (ch.root, 50.0f);
    const float notes[4] = { 50, 57, 62, 69 };
    for (int i = 0; i < 4; ++i)
        EXPECT_EQ (ch.notes[i], notes[i]);
    const float arp[6] = { 62, 65, 69, 74, 77, 81 };
    EXPECT_EQ (ch.arpCount, 6);
    for (int i = 0; i < 6; ++i)
        EXPECT_EQ (ch.arp[i], arp[i]);

    p.voicing = Voicing::triad;
    p.arpOct = 1;
    p.arpDeg = { false, false, false, false, false, false, false };   // none: the root alone
    ch.apply (p, 3);                                       // iv: G minor (G Bb D)
    EXPECT_EQ (ch.root, 55.0f);
    EXPECT_EQ (ch.notes[1], 58.0f);
    EXPECT_EQ (ch.arpCount, 1);
    EXPECT_EQ (ch.arp[0], 67.0f);
    EXPECT_TEXT (ch.label, "iv");

    p.scale = Scale::pentaMajor;
    ch.apply (p, 6);                                       // out of range for 5 notes: back to 0
    EXPECT_EQ (ch.degree, 0);
}

KTEST (ResonaHarmony, SnapToScale)
{
    EXPECT_EQ (snapToScale (Scale::minor, 2, 61.0), 62);    // C# in D minor: D (first found)
    EXPECT_EQ (snapToScale (Scale::minor, 2, 64.4), 64);
    EXPECT_EQ (snapToScale (Scale::major, 0, 66.0), 65);
    EXPECT_EQ (snapToScale (Scale::major, 0, 70.6), 71);
}

KTEST (ResonaHarmony, ChooseDegreeFollowsWeightsAndTheRoom)
{
    Rng rng (1);
    float none[12] = {};
    int count[7] = {};
    for (int i = 0; i < 20000; ++i)
        ++count[chooseDegree (Scale::minor, 2, 0, none, 0.8f, rng)];
    // weights I 2.4*0.12, ii .5, iii .8, IV 1.3, V 1.3, vi 1.1, vii .35 -> IV and V most likely
    EXPECT (count[3] > count[0] * 3);
    EXPECT (count[4] > count[6] * 2);
    EXPECT (count[0] > 0);

    // the room sings G, Bb and D (iv in D minor): with snap 1 iv wins clearly
    float hist[12] = {};
    hist[7] = 3; hist[10] = 2; hist[2] = 2;
    int c2[7] = {};
    for (int i = 0; i < 20000; ++i)
        ++c2[chooseDegree (Scale::minor, 2, 0, hist, 1.0f, rng)];
    for (int d = 0; d < 7; ++d)
        if (d != 3)
            EXPECT (c2[3] > c2[d]);

    for (int i = 0; i < 1000; ++i)
    {
        const float t = chordPeriod (0.4f, rng);
        EXPECT (t >= (18 - 13 * 0.4f) * 0.75f - 1e-4f && t <= (18 - 13 * 0.4f) * 1.25f + 1e-4f);
    }
}

KTEST (ResonaPitch, FindsTheFundamental)
{
    PitchDetector det;
    for (double f : { 82.4, 110.0, 220.0, 440.0, 880.0 })
    {
        const auto v = tone (f, 0.1, 0.3f);
        const PitchResult r = det.detect (v.data(), kRate);
        EXPECT_NEAR (r.f0, f, f * 0.01);
        EXPECT (r.clarity > 0.9f);
    }

    std::vector<float> quiet (PitchDetector::kWindow, 0.001f);
    EXPECT_EQ (det.detect (quiet.data(), kRate).f0, -1.0f);   // below the rms gate

    Rng rng (2);
    std::vector<float> noise (PitchDetector::kWindow);
    for (auto& x : noise) x = rng.bipolar() * 0.3f;
    const PitchResult n = det.detect (noise.data(), kRate);
    EXPECT (n.f0 == -1.0f || n.clarity < 0.8f);
}

KTEST (ResonaRoom, SungNoteFillsTheHistogramAndTunesTheGrains)
{
    Params p;
    RoomAnalysis room;
    room.prepare (kRate);

    // 2 s of a slightly flat F (F3 = 174.6 Hz, sung at 172 Hz) in D minor
    const auto v = tone (172.0, 2.0, 0.2f);
    double t = 0;
    for (size_t pos = 0; pos < v.size(); pos += 512)
    {
        const int n = (int) std::min<size_t> (512, v.size() - pos);
        t += n / kRate;
        room.push (v.data() + pos, n, t, p);
    }

    int top = 0;
    for (int i = 1; i < 12; ++i)
        if (room.pcHist[i] > room.pcHist[top]) top = i;
    EXPECT_EQ (top, 5);                                       // F
    EXPECT (room.roomEnv > 0.05f);
    EXPECT_NEAR (room.modGateTarget, 1.0, 1e-6);
    EXPECT (room.lastPitchTime > 1.5);
    EXPECT_NEAR (room.targetRatio, mtof (53.0f) / 172.0, 0.01);   // up to F3
    EXPECT (room.wetPreTarget > (1 - 0.6f * 0.7f) * 0.5f);

    // then silence: the envelope falls, the ratio drifts back to 1
    std::vector<float> s (48000 * 3, 0.0f);
    for (size_t pos = 0; pos < s.size(); pos += 512)
    {
        const int n = (int) std::min<size_t> (512, s.size() - pos);
        t += n / kRate;
        room.push (s.data() + pos, n, t, p);
    }
    EXPECT (room.roomEnv < 0.01f);
    EXPECT_NEAR (room.targetRatio, 1.0, 0.01);

    // the history ring holds what was heard
    EXPECT_EQ (room.historyLength(), (int) std::ceil (kRate * 6.0));
}

KTEST (ResonaGrains, PlayTheHistoryUnderTheirEnvelope)
{
    GrainPool g;
    g.prepare (kRate);
    const int len = 48000 * 6;
    std::vector<float> hist ((size_t) len, 0.5f);
    Rng rng (3);

    EXPECT (! g.spawn (0, -0.2f, 1.0f, 1.0f, 1000, len, rng));     // sizeSec < 64 samples: none
    EXPECT (g.spawn (100, 0.0f, 1.0f, 1.0f, 0, len, rng));          // 30 ms grain, wraps the ring

    std::vector<float> L (4000, 0.0f), R (4000, 0.0f);
    g.render (L.data(), R.data(), 4000, hist.data(), len);
    EXPECT (L[99] == 0.0f && R[99] == 0.0f);                        // waits 100 samples
    const int gs = (int) std::floor (sizeSec (0.0f) * kRate);
    float peak = 0;
    for (float x : L) peak = std::max (peak, x);
    float peakR = 0;
    for (float x : R) peakR = std::max (peakR, x);
    EXPECT (std::max (peak, peakR) > 0.5f * 0.5f * 0.5f);           // value x hann/2 x pan
    EXPECT (std::max (peak, peakR) <= 0.5f * 0.5f + 1e-4f);
    EXPECT_EQ (g.sounding(), 0);                                    // over after gs samples
    EXPECT (L[(size_t) (100 + gs + 1)] == 0.0f);

    for (int i = 0; i < 40; ++i)
        g.spawn (0, 0.5f, 1.0f, 1.0f, 100000, len, rng);
    EXPECT_EQ (g.sounding(), kMaxGrains);
}

KTEST (ResonaSeed, HumsPitchedPhrasesWithRests)
{
    Seed a, b;
    a.prepare (kRate, 7);
    b.prepare (kRate, 7);
    a.setScale (Scale::minor, 2);
    b.setScale (Scale::minor, 2);
    const int n = (int) (kRate * 20);
    std::vector<float> x ((size_t) n), y ((size_t) n);
    a.render (x.data(), n);
    b.render (y.data(), n);
    EXPECT (std::memcmp (x.data(), y.data(), sizeof (float) * (size_t) n) == 0);   // deterministic

    // the analysis hears notes of D minor in it
    Params p;
    RoomAnalysis room;
    room.prepare (kRate);
    room.push (x.data(), n, 20.0, p);
    float total = 0, inScale = 0;
    const auto& d = scaleDef (Scale::minor);
    for (int pc = 0; pc < 12; ++pc)
    {
        total += room.pcHist[pc];
        for (int k = 0; k < d.size; ++k)
            if ((2 + d.steps[k]) % 12 == pc)
                inScale += room.pcHist[pc];
    }
    EXPECT (total > 0.5f);
    EXPECT (inScale > 0.9f * total);

    // with rests: some blocks are far quieter than others
    float loud = 0, soft = 1;
    for (int blk = 0; blk + 4800 <= n; blk += 4800)
    {
        double s = 0;
        for (int i = blk; i < blk + 4800; ++i) s += (double) x[(size_t) i] * x[(size_t) i];
        const float r = (float) std::sqrt (s / 4800);
        loud = std::max (loud, r);
        soft = std::min (soft, r);
    }
    EXPECT (loud > 0.03f && loud < 0.15f);
    EXPECT (soft < loud * 0.2f);
}

KTEST (ResonaConstellation, DefaultLayoutGivesTheWebAppsD)
{
    Params p;
    Constellation c;
    const Derived d = c.derive (p);
    EXPECT_EQ (d.stepsA, 3);                                 // D's starting values in resona.html
    EXPECT_EQ (d.stepsB, 6);
    EXPECT_NEAR (d.beatA, 3 * (0.25 - 0.21 * 0.4), 1e-5);
    EXPECT_NEAR (d.predelay, 0.3 * std::hypot (0.13 * 1.6, 0.22), 1e-5);
    EXPECT_NEAR (d.grainBack, 0.12 + 4 * std::hypot (0.13 * 1.6, 0.34), 1e-5);
    EXPECT_NEAR (d.delay, 3 * (0.25 - 0.21 * 0.4), 1e-5);     // dtime 0.37 -> DELAY_STEPS[2] = 3 pulses
    EXPECT_NEAR (d.send, 1.4 - 1.6 * 0.21 * 1.6, 1e-5);      // entrada 0.21 left of sala
    EXPECT_NEAR (d.panA, 0.1 * 1.3 * 0.8, 1e-5);
    EXPECT (d.charPcm == 0 && d.charFm == 0 && d.charGrain == 0 && d.charNoise == 0);
    EXPECT_NEAR (d.vocLP, 45 - 35 * std::hypot (0.42 * 1.6, 0.0), 1e-4);

    c.setPosition (Node::A, 0.42f, 0.18f + 1.0f / 12.0f);   // right next to vida: one pulse
    EXPECT_EQ (c.derive (p).stepsA, 1);
}

KTEST (ResonaConstellation, DerivaSweepsTowardsACorner)
{
    Params p;
    p.dvx = 1.0f;                                            // full speed to the right
    p.dvy = 0.5f;
    Constellation c;
    EXPECT_NEAR (derivaVec (p).m, 1.0, 1e-6);

    float most = 0;
    for (int i = 0; i < 60 * 4; ++i)                         // 4 s at 60 frames: ~one sweep at full speed
    {
        c.step (p, 1.0f / 60.0f);
        most = std::max (most, c.derivaLive()[0]);
    }
    EXPECT (most > 0.95f);                                   // reached the right edge
    p.dvx = 0.5f;                                            // stop: the ghost comes home
    for (int i = 0; i < 60 * 10; ++i)
        c.step (p, 1.0f / 60.0f);
    EXPECT_NEAR (c.derivaLive()[0], 0.45, 0.01);

    c.setPosition (Node::deriva, 0.0f, 0.0f);                // the pcm corner
    c.step (p, 0.016f);
    EXPECT_NEAR (c.derive (p).charPcm, 1.0, 1e-5);
}

KTEST (ResonaHarmony, FixedChordSoundsTheTickedDegrees)
{
    Params p;                                                // D minor
    p.chordFixed = true;
    p.arpDeg = { true, false, false, false, false, false, false };
    Chord ch;
    ch.apply (p, 4);                                         // asked for V: fixed stays on I
    EXPECT_EQ (ch.degree, 0);
    EXPECT_EQ (ch.noteCount, 1);
    EXPECT_NEAR (ch.notes[0], 50.0, 1e-6);                   // D3, one note

    p.arpDeg = { true, false, true, false, true, false, false };
    ch.apply (p, 0);
    EXPECT_EQ (ch.noteCount, 3);
    EXPECT_NEAR (ch.notes[1], 53.0, 1e-6);                   // F
    EXPECT_NEAR (ch.notes[2], 57.0, 1e-6);                   // A

    p.chordFixed = false;
    ch.apply (p, 0);
    EXPECT_EQ (ch.noteCount, 4);                             // the voicing again
}
