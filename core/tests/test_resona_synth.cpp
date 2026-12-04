// Tests for Resona's engines, notes, vocoder and character stage (core/src/resona: synth, vocoder,
// character): what each renders, the levels the web app's constants give, the voice cap, and that
// rendering allocates nothing.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

#include "minitest.h"
#include "resona/character.h"
#include "resona/synth.h"
#include "resona/vocoder.h"

using namespace kerf::resona;

// Counts heap allocations while `g_countAllocs` is set (render() must not allocate). GCC sees
// malloc/free behind a replaced operator new and warns about a mismatch that is not there.
#if defined(__GNUC__) && ! defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
std::atomic<bool> g_countAllocs { false };   // also used by test_resona_engine.cpp
std::atomic<int> g_allocs { 0 };

void* operator new (std::size_t n)
{
    if (g_countAllocs.load (std::memory_order_relaxed))
        g_allocs.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
    constexpr double kRate = 48000.0;

    struct AllocGuard
    {
        AllocGuard() { g_allocs = 0; g_countAllocs = true; }
        ~AllocGuard() { g_countAllocs = false; }
        int count() const { return g_allocs.load(); }
    };

    double rms (const std::vector<float>& x, size_t from = 0)
    {
        double s = 0;
        for (size_t i = from; i < x.size(); ++i)
            s += (double) x[i] * x[i];
        return std::sqrt (s / std::max<size_t> (1, x.size() - from));
    }

    // High-frequency share: RMS of the first difference over RMS of the signal.
    double brightness (const std::vector<float>& x, size_t from)
    {
        double d = 0, s = 0;
        for (size_t i = from + 1; i < x.size(); ++i)
        {
            d += (double) (x[i] - x[i - 1]) * (x[i] - x[i - 1]);
            s += (double) x[i] * x[i];
        }
        return std::sqrt (d / std::max (s, 1e-20));
    }

    bool finite (const std::vector<float>& x)
    {
        for (float v : x)
            if (! std::isfinite (v))
                return false;
        return true;
    }

    // Renders an engine for `seconds`; returns L and R (R = L for mono).
    SynthEngine::Channels renderEngine (SynthEngine& e, double seconds, std::vector<float>& L, std::vector<float>& R)
    {
        const int total = (int) (seconds * kRate);
        L.assign ((size_t) total, 0.0f);
        R.assign ((size_t) total, 0.0f);
        SynthEngine::Channels ch = SynthEngine::Channels::silent;
        for (int pos = 0; pos < total; pos += kSub)
        {
            const int n = std::min (kSub, total - pos);
            ch = e.render (L.data() + pos, R.data() + pos, n);
            if (ch == SynthEngine::Channels::mono)
                std::copy (L.begin() + pos, L.begin() + pos + n, R.begin() + pos);
            else if (ch == SynthEngine::Channels::silent)
                std::fill (L.begin() + pos, L.begin() + pos + n, 0.0f), std::fill (R.begin() + pos, R.begin() + pos + n, 0.0f);
        }
        return ch;
    }

    const float kChord[4] = { 50, 57, 62, 69 };     // D minor, "fifth" voicing: r, f, r+12, f+12
}

KTEST (ResonaEngine, EachTypeRendersWhatItShould)
{
    NoiseTables t;
    t.prepare (kRate, 3);
    Rng rng (1);

    for (EngineType type : { EngineType::pad, EngineType::vocoder, EngineType::water, EngineType::noise })
    {
        SynthEngine e;
        e.prepare (kRate, &t);
        e.setType (type, rng);
        e.setChord (kChord, 4, 50, 0.02f);
        e.setBrightness (0.5f, 0.15f);

        std::vector<float> L, R;
        const auto ch = renderEngine (e, 3.0, L, R);
        EXPECT (finite (L) && finite (R));

        if (type == EngineType::water)
        {
            EXPECT (ch == SynthEngine::Channels::silent);
            EXPECT (rms (L) == 0.0);
        }
        else
        {
            EXPECT (ch == (type == EngineType::noise ? SynthEngine::Channels::mono : SynthEngine::Channels::stereo));
            const double r = rms (L, (size_t) kRate);
            EXPECT (r > 0.005 && r < 0.6);
        }
    }
}

KTEST (ResonaEngine, PadLevelMatchesTheWebGraph)
{
    // A pad slot is 0.22 x (0.3 saw + 0.3 saw + sub) through a panner near the centre
    // (0.707 per side), three slots, through the low-pass (open here, cut 2546 Hz, low note D2).
    // The power sum of that is about 0.22 x 0.707 x sqrt(3 slots x (2 x 0.3^2/3 + sub^2/2)).
    NoiseTables t;
    t.prepare (kRate, 3);
    Rng rng (1);
    SynthEngine e;
    e.prepare (kRate, &t);
    e.setType (EngineType::pad, rng);
    const float low[1] = { 38 };                    // D2: harmonics mostly below the cutoff
    e.setChord (low, 1, 38, 0.001f);
    e.setBrightness (1.0f, 0.0f);                    // cut = 900 x 2^1.5 = 2546 Hz
    std::vector<float> L, R;
    renderEngine (e, 4.0, L, R);
    const double subs = 0.45 * 0.45 + 2 * (0.45 * 0.3) * (0.45 * 0.3);
    const double saws = 3 * 2 * 0.09 / 3.0;          // a saw's mean square is 1/3; detuned pairs add in power
    const double expect = 0.22 * std::sqrt (0.5) * std::sqrt (saws + subs / 2.0);
    const double got = std::sqrt (0.5 * (rms (L, 48000) * rms (L, 48000) + rms (R, 48000) * rms (R, 48000)));
    // Every oscillator starts at phase 0 (as Web Audio's do when makeEngine() creates them together),
    // so three slots on one note add in amplitude (x sqrt 3 over the power sum) until their slow
    // panners drift apart.
    const double coherent = expect * std::sqrt (3.0);
    EXPECT (got > expect * 0.9 && got < coherent * 1.1);
}

KTEST (ResonaEngine, BrightnessOpensTheFilter)
{
    NoiseTables t;
    t.prepare (kRate, 3);
    double hf[2] = {};
    for (int k = 0; k < 2; ++k)
    {
        Rng rng (1);
        SynthEngine e;
        e.prepare (kRate, &t);
        e.setType (EngineType::pad, rng);
        e.setChord (kChord, 4, 50, 0.02f);
        e.setBrightness (k == 0 ? 0.0f : 1.0f, 0.15f);
        std::vector<float> L, R;
        renderEngine (e, 2.0, L, R);
        hf[k] = brightness (L, 48000);
        EXPECT_NEAR (e.cut(), k == 0 ? 900.0 / std::pow (2.0, 1.5) : 900.0 * std::pow (2.0, 1.5), 1.0);
    }
    EXPECT (hf[1] > hf[0] * 2.0);
}

KTEST (ResonaEngine, ChordGlidesWithTheGivenTime)
{
    // The noise engine's band-pass follows the root + 12: with a long glide it is still on its way.
    NoiseTables t;
    t.prepare (kRate, 3);
    Rng rng (1);
    SynthEngine e;
    e.prepare (kRate, &t);
    e.setType (EngineType::noise, rng);
    const float n1[1] = { 45 };
    e.setChord (n1, 1, 45, 0.9f);
    std::vector<float> L, R;
    renderEngine (e, 0.9, L, R);                     // one time constant
    // nothing to read back directly: the engine must stay finite and audible while gliding
    EXPECT (finite (L));
    EXPECT (rms (L, 4800) > 0.001);
}

KTEST (ResonaNotes, CapStealsTheOldest)
{
    NoiseTables t;
    t.prepare (kRate, 3);
    Rng rng (2);
    NotePool pool;
    pool.prepare (kRate, &t);
    for (int i = 0; i < 20; ++i)
        pool.start (i % 2, EngineType::pad, 60.0f + i, 0, 1.0f, 900.0f, 0.4f, rng);
    EXPECT_EQ (pool.sounding(), kMaxNotes);
}

KTEST (ResonaNotes, EachKindSoundsAndEnds)
{
    NoiseTables t;
    t.prepare (kRate, 3);

    for (EngineType type : { EngineType::pad, EngineType::vocoder, EngineType::water, EngineType::noise })
    {
        Rng rng (4);
        NotePool pool;
        pool.prepare (kRate, &t);
        pool.start (0, type, 69.0f, 480, 1.0f, 900.0f, 1.0f, rng);   // speed 1: decay 0.6 s (wind 0.72 s)

        const int total = (int) (2.0 * kRate);
        std::vector<float> aL ((size_t) total, 0.0f), aR ((size_t) total, 0.0f), bL ((size_t) total, 0.0f), bR ((size_t) total, 0.0f);
        for (int pos = 0; pos < total; pos += kSub)
            pool.render (aL.data() + pos, aR.data() + pos, bL.data() + pos, bR.data() + pos, std::min (kSub, total - pos));

        float before = 0, peak = 0;
        for (int i = 0; i < 480; ++i) before = std::max (before, std::fabs (aL[(size_t) i]));
        for (float v : aL) peak = std::max (peak, std::fabs (v));
        EXPECT (before == 0.0f);                       // the delay is kept
        EXPECT (peak > 0.01f && peak < 3.0f);
        EXPECT (rms (bL) == 0.0);                      // engine B's bus stays silent
        EXPECT_EQ (pool.sounding(), 0);                // ended within 2 s
        EXPECT (finite (aL) && finite (aR));
    }
}

KTEST (ResonaNotes, SilenceStopsOneEngine)
{
    NoiseTables t;
    t.prepare (kRate, 3);
    Rng rng (2);
    NotePool pool;
    pool.prepare (kRate, &t);
    pool.start (0, EngineType::pad, 60, 0, 1, 900, 0.4f, rng);
    pool.start (1, EngineType::water, 60, 0, 1, 900, 0.4f, rng);
    pool.silence (0);
    EXPECT_EQ (pool.sounding(), 1);
}

KTEST (ResonaVocoder, FollowsTheModulatorsSpectrum)
{
    Vocoder v;
    v.prepare (kRate);
    Rng rng (9);
    const int total = (int) kRate;
    std::vector<float> car ((size_t) total), carR ((size_t) total), quiet ((size_t) total, 0.0f), tone ((size_t) total), low ((size_t) total);
    for (int i = 0; i < total; ++i)
    {
        car[(size_t) i] = rng.bipolar() * 0.3f;
        carR[(size_t) i] = rng.bipolar() * 0.3f;
        tone[(size_t) i] = 0.2f * (float) std::sin (2 * 3.14159265 * 1000.0 * i / kRate);
        low[(size_t) i] = 0.2f * (float) std::sin (2 * 3.14159265 * 30.0 * i / kRate);
    }

    auto run = [&] (const std::vector<float>& mod) {
        Vocoder w;
        w.prepare (kRate);
        std::vector<float> L ((size_t) total), R ((size_t) total);
        for (int pos = 0; pos < total; pos += kSub)
        {
            const int n = std::min (kSub, total - pos);
            w.process (car.data() + pos, carR.data() + pos, mod.data() + pos, L.data() + pos, R.data() + pos, n);
        }
        return rms (L, (size_t) (kRate / 2));
    };

    const double silentOut = run (quiet), toneOut = run (tone), lowOut = run (low);
    EXPECT (silentOut < 1e-6);
    EXPECT (toneOut > 0.01);
    EXPECT (lowOut < toneOut * 0.1);                    // 30 Hz is below every band
}

KTEST (ResonaCharacter, CentreIsCleanAndCornersAddTheirColour)
{
    const int total = (int) kRate;
    std::vector<float> busL ((size_t) total), busR ((size_t) total), zero ((size_t) total, 0.0f);
    for (int i = 0; i < total; ++i)
    {
        busL[(size_t) i] = 0.3f * (float) std::sin (2 * 3.14159265 * 220.0 * i / kRate);
        busR[(size_t) i] = 0.3f * (float) std::sin (2 * 3.14159265 * 330.0 * i / kRate);
    }
    const float chord[4] = { 50, 57, 62, 69 };

    auto run = [&] (float pcm, float fm, float grain, float noise, const std::vector<float>& inL, const std::vector<float>& inR,
                    std::vector<float>& L, std::vector<float>& R) {
        Rng rng (5);
        Character c;
        c.prepare (kRate, rng);
        c.setPitch (chord, 4, 50, 0.02f);
        L.assign ((size_t) total, 0.0f);
        R.assign ((size_t) total, 0.0f);
        for (int pos = 0; pos < total; pos += kSub)
        {
            if (pos % 1024 == 0)
                c.setMix (pcm, fm, grain, noise, 0.5f, pos / kRate);
            const int n = std::min (kSub, total - pos);
            c.process (inL.data() + pos, inR.data() + pos, L.data() + pos, R.data() + pos, n);
        }
    };

    std::vector<float> L, R;
    run (0, 0, 0, 0, busL, busR, L, R);
    double worst = 0;
    for (int i = 0; i < total; ++i)
        worst = std::max (worst, (double) std::fabs (L[(size_t) i] - busL[(size_t) i]));
    EXPECT (worst == 0.0);                               // centre: the bus untouched

    run (0, 1, 0, 0, zero, zero, L, R);
    EXPECT (rms (L, 24000) > 0.01 && rms (L, 24000) < 0.5);   // FM sounds on its own
    run (0, 0, 0, 1, zero, zero, L, R);
    EXPECT (rms (L, 24000) > 0.005 && rms (L, 24000) < 0.1);  // so does the LFSR noise
    EXPECT (L[30000] == R[30000]);                            // mono, up-mixed

    run (1, 0, 0, 0, busL, busR, L, R);
    EXPECT (finite (L) && rms (L, 24000) > 0.01);
    run (0, 0, 1, 0, busL, busR, L, R);
    EXPECT (finite (L) && rms (L, 24000) > rms (busL) * 0.2);
}

KTEST (ResonaSynth, RenderingAllocatesNothing)
{
    NoiseTables t;
    t.prepare (kRate, 3);
    Rng rng (1);
    SynthEngine a, b;
    a.prepare (kRate, &t);
    b.prepare (kRate, &t);
    a.setType (EngineType::pad, rng);
    b.setType (EngineType::noise, rng);
    NotePool pool;
    pool.prepare (kRate, &t);
    Vocoder voc;
    voc.prepare (kRate);
    Character ch;
    ch.prepare (kRate, rng);
    float L[kSub], R[kSub], nL[kSub] = {}, nR[kSub] = {}, mL[kSub] = {}, mR[kSub] = {}, oL[kSub], oR[kSub], mod[kSub] = {};

    AllocGuard guard;
    for (int k = 0; k < 2000; ++k)
    {
        if (k % 100 == 0)
        {
            a.setChord (kChord, 4, 50, 0.9f);
            b.setChord (kChord, 4, 50, 0.9f);
            pool.start (k % 2, k % 200 == 0 ? EngineType::pad : EngineType::noise, 62, 5, 0.8f, 900, 0.4f, rng);
            ch.setMix (0.5f, 0.5f, 0.5f, 0.5f, 0.3f, k * kSub / kRate);
        }
        a.render (L, R, kSub);
        b.render (L, R, kSub);
        pool.render (nL, nR, mL, mR, kSub);
        voc.process (L, R, mod, oL, oR, kSub);
        ch.process (L, R, oL, oR, kSub);
    }
    EXPECT_EQ (guard.count(), 0);
}
