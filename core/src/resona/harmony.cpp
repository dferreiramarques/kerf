#include "harmony.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace kerf::resona
{
    namespace
    {
        constexpr ScaleDef kScaleDefs[kScales] = {
            { 7, { 0, 2, 4, 5, 7, 9, 11 } },     // major
            { 7, { 0, 2, 3, 5, 7, 8, 10 } },     // minor
            { 7, { 0, 2, 3, 5, 7, 8, 11 } },     // harmonicMinor
            { 7, { 0, 2, 3, 5, 7, 9, 10 } },     // dorian
            { 7, { 0, 1, 3, 5, 7, 8, 10 } },     // phrygian
            { 7, { 0, 2, 4, 6, 7, 9, 11 } },     // lydian
            { 7, { 0, 2, 4, 5, 7, 9, 10 } },     // mixolydian
            { 5, { 0, 2, 4, 7, 9 } },            // pentaMajor
            { 5, { 0, 3, 5, 7, 10 } },           // pentaMinor
            { 6, { 0, 2, 4, 6, 8, 10 } },        // wholeTone
        };

        constexpr const char* kScaleNames[kScales] = { "major", "minor", "harm. minor", "dorian", "phrygian", "lydian",
                                                       "mixolydian", "major penta", "minor penta", "whole tone" };
        constexpr const char* kNotes[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        constexpr float kDegWeight7[7] = { 2.4f, 0.5f, 0.8f, 1.3f, 1.3f, 1.1f, 0.35f };   // I ii iii IV V vi vii
        constexpr const char* kRoman[7] = { "I", "II", "III", "IV", "V", "VI", "VII" };

        int floorDiv (int a, int b) noexcept { return (int) std::floor ((double) a / b); }
        int mod (int a, int b) noexcept { return ((a % b) + b) % b; }
    }

    const ScaleDef& scaleDef (Scale s) noexcept { return kScaleDefs[std::clamp ((int) s, 0, kScales - 1)]; }
    const char* scaleName (Scale s) noexcept { return kScaleNames[std::clamp ((int) s, 0, kScales - 1)]; }
    const char* noteName (int pc) noexcept { return kNotes[mod (pc, 12)]; }

    int scaleNote (Scale s, int idx) noexcept
    {
        const ScaleDef& d = scaleDef (s);
        return d.steps[mod (idx, d.size)] + 12 * floorDiv (idx, d.size);
    }

    int stepTo (Scale s, int d, double target, int stdSteps) noexcept
    {
        const int L = scaleDef (s).size;
        const int r = scaleNote (s, d);
        int best = 0;
        double bs = 1e9;
        for (int k = 1; k <= L; ++k)
        {
            const int iv = scaleNote (s, d + k) - r;
            const double sc = std::fabs (iv - target) + 0.01 * std::abs (k - stdSteps);
            if (sc < bs)
            {
                bs = sc;
                best = iv;
            }
        }
        return best;
    }

    ChordShape chordShape (Scale s, int degree) noexcept
    {
        int r = scaleNote (s, degree);
        if (r >= 7)
            r -= 12;                                    // keep chord roots around the tonic
        return { r, r + stepTo (s, degree, 3.5, 2), r + stepTo (s, degree, 7.0, 4) };
    }

    std::array<int, 3> chordPcs (Scale s, int root, int degree) noexcept
    {
        const ChordShape c = chordShape (s, degree);
        return { mod (c.r + root, 12), mod (c.t + root, 12), mod (c.f + root, 12) };
    }

    std::array<int, 4> voicingOf (Voicing v, const ChordShape& c) noexcept
    {
        switch (v)
        {
            case Voicing::unison: return { c.r, c.r + 12, c.r - 12, c.r + 24 };
            case Voicing::octave: return { c.r, c.r + 12, c.r + 24, c.r - 12 };
            case Voicing::triad: return { c.r, c.t, c.f, c.r + 12 };
            case Voicing::fifth:
            default: return { c.r, c.f, c.r + 12, c.f + 12 };
        }
    }

    void chordLabel (Scale s, int degree, char* out, int size) noexcept
    {
        const ChordShape c = chordShape (s, degree);
        const int third = c.t - c.r, fifth = c.f - c.r;
        char rn[16];
        if (degree >= 0 && degree < 7)
            std::snprintf (rn, sizeof rn, "%s", kRoman[degree]);
        else
            std::snprintf (rn, sizeof rn, "%d", degree + 1);
        if (third == 3)
            for (char* p = rn; *p; ++p)
                *p = (char) std::tolower ((unsigned char) *p);
        const char* suffix = fifth == 6 ? "\xC2\xB0" : (fifth == 8 ? "+" : "");
        std::snprintf (out, (size_t) size, "%s%s", rn, suffix);
    }

    int snapToScale (Scale s, int root, double midi) noexcept
    {
        const ScaleDef& d = scaleDef (s);
        const int oct = (int) std::floor (midi / 12.0);
        double best = midi, bd = 1e9;
        for (int o = -1; o <= 1; ++o)
            for (int i = 0; i < d.size; ++i)
            {
                const int pc = (root + d.steps[i]) % 12;
                const int c = oct * 12 + pc + o * 12;
                const double dd = std::fabs (c - midi);
                if (dd < bd)
                {
                    bd = dd;
                    best = c;
                }
            }
        return (int) std::lround (best);
    }

    int chooseDegree (Scale s, int root, int current, const float pcHist[12], float snap, Rng& rng) noexcept
    {
        const int L = scaleDef (s).size;
        float hmax = pcHist[0];
        for (int i = 1; i < 12; ++i)
            hmax = std::max (hmax, pcHist[i]);

        float w[7] = {};
        float tot = 0.0f;
        for (int d = 0; d < L; ++d)
        {
            float wt = L == 7 ? kDegWeight7[d] : (d == 0 ? 2.4f : 1.0f);
            if (d == current)
                wt *= 0.12f;
            if (snap > 0.05f && hmax > 0.2f)
            {
                const auto pcs = chordPcs (s, root, d);
                float sum = 0.0f;
                for (int pc : pcs)
                    sum += pcHist[pc] / hmax;
                sum /= 3.0f;
                wt *= (1.0f - snap) + snap * (0.1f + 4.0f * sum * sum);
            }
            w[d] = wt;
            tot += wt;
        }

        float x = rng.uniform() * tot;
        for (int d = 0; d < L; ++d)
        {
            x -= w[d];
            if (x <= 0.0f)
                return d;
        }
        return 0;
    }

    float chordPeriod (float speed, Rng& rng) noexcept
    {
        return (18.0f - 13.0f * speed) * (0.75f + rng.uniform() * 0.5f);
    }

    void Chord::apply (const Params& p, int deg) noexcept
    {
        const int L = scaleDef (p.scale).size;
        if (deg >= L || deg < 0 || p.chordFixed)
            deg = 0;
        degree = deg;

        const ChordShape c = chordShape (p.scale, deg);
        const int base = 48 + p.root;
        root = (float) (base + c.r);
        const auto v = voicingOf (p.voicing, c);
        for (int i = 0; i < 4; ++i)
            notes[i] = (float) (base + v[(size_t) i]);
        noteCount = 4;

        auto semis = [&] (int k) { return c.r + scaleNote (p.scale, deg + k) - scaleNote (p.scale, deg); };
        if (p.chordFixed)
        {
            noteCount = 0;
            for (int k = 0; k < L && noteCount < 4; ++k)
                if (p.arpDeg[(size_t) k])
                    notes[noteCount++] = (float) (base + semis (k));
            if (noteCount == 0)
                notes[noteCount++] = (float) base;
        }

        // buildArp(): the chosen scale degrees counted from the chord's root, over arpOct octaves
        int sel[7];
        int ns = 0;
        for (int k = 0; k < L; ++k)
            if (p.arpDeg[(size_t) k])
                sel[ns++] = semis (k);
        if (ns == 0)
            sel[ns++] = semis (0);

        arpCount = 0;
        const int octs = std::clamp (p.arpOct, 1, 3);
        for (int o = 0; o < octs; ++o)
            for (int i = 0; i < ns; ++i)
                arp[arpCount++] = (float) (base + sel[i] + 12 + 12 * o);
        std::sort (arp, arp + arpCount);

        chordLabel (p.scale, deg, label, (int) sizeof label);
    }
}
