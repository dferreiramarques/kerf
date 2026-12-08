// Tests for Resona's space stage and the whole engine (core/src/resona: space, resona_engine): the
// compressor's static curve, that the engine sounds with no microphone (the seed), that its output
// does not depend on the host's buffer size, that it allocates nothing while rendering, the dry
// input path, the timers (pulses, notes, chords) and state changes from the UI thread.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "minitest.h"
#include "resona/constellation.h"
#include "resona/resona_engine.h"

using namespace kerf::resona;

extern std::atomic<bool> g_countAllocs;     // test_resona_synth.cpp counts operator new
extern std::atomic<int> g_allocs;

namespace
{
    constexpr double kRate = 48000.0;

    EngineState defaultState (bool input)
    {
        EngineState s;
        Constellation c;
        s.d = c.derive (s.p);
        s.inputPresent = input;
        return s;
    }

    // Renders `seconds` in host buffers of `block` frames; returns interleaved stereo.
    std::vector<float> run (ResonaEngine& e, double seconds, int block, const float* input = nullptr)
    {
        const int frames = (int) (seconds * kRate);
        std::vector<float> out ((size_t) frames * 2);
        for (int pos = 0; pos < frames; pos += block)
        {
            const int n = std::min (block, frames - pos);
            e.render (out.data() + (size_t) pos * 2, n, input != nullptr ? input + pos : nullptr);
        }
        return out;
    }

    double rms (const std::vector<float>& x, size_t from = 0)
    {
        double s = 0;
        for (size_t i = from; i < x.size(); ++i)
            s += (double) x[i] * x[i];
        return std::sqrt (s / (double) std::max<size_t> (1, x.size() - from));
    }

    bool allFinite (const std::vector<float>& x)
    {
        return std::all_of (x.begin(), x.end(), [] (float v) { return std::isfinite (v); });
    }

    float peakOf (const std::vector<float>& x, size_t from = 0)
    {
        float p = 0;
        for (size_t i = from; i < x.size(); ++i)
            p = std::max (p, std::fabs (x[i]));
        return p;
    }
}

KTEST (ResonaSpace, CompressorCurveFollowsChromium)
{
    Compressor c;
    c.prepare (kRate, -18.0f, 12.0f, 3.0f, 0.03f, 0.5f);
    const float thr = std::pow (10.0f, -18.0f / 20.0f);
    EXPECT_NEAR (c.staticCurve (thr * 0.5f), thr * 0.5f, 1e-6f);              // below: unity
    // well above the knee (-6 dB): 3:1
    const float a = std::pow (10.0f, -3.0f / 20.0f), b = std::pow (10.0f, 0.0f / 20.0f);
    const float slope = (20.0f * std::log10 (c.staticCurve (b)) - 20.0f * std::log10 (c.staticCurve (a))) / 3.0f;
    EXPECT_NEAR (slope, 1.0f / 3.0f, 0.01f);
    // makeup = (1 / curve(1))^0.6 > 1
    EXPECT_NEAR (c.makeupGain(), std::pow (1.0f / c.staticCurve (1.0f), 0.6f), 1e-5f);
    EXPECT (c.makeupGain() > 1.5f);
}

KTEST (ResonaSpace, ReverbTailFollowsAnImpulse)
{
    Space s;
    s.prepare (kRate, 7);
    Params p;
    p.delay = 0.0f;
    p.reverb = 1.0f;
    s.setParams (p, true);
    s.setTimes (0.5f, 0.07f, true);
    float inL[kSub] = {}, inR[kSub] = {}, oL[kSub], oR[kSub];
    inL[0] = inR[0] = 1.0f;
    double early = 0, late = 0, tail = 0;
    for (int b = 0; b < (int) (4.0 * kRate) / kSub; ++b)
    {
        s.process (inL, inR, oL, oR, kSub);
        inL[0] = inR[0] = 0.0f;
        const double t = (double) b * kSub / kRate;
        for (int i = 0; i < kSub; ++i)
        {
            const double e = (double) oL[i] * oL[i] + (double) oR[i] * oR[i];
            if (t > 0.1 && t < 0.6) early += e;
            else if (t > 1.5 && t < 2.0) late += e;
            else if (t > 3.5) tail += e;
            EXPECT (std::isfinite (oL[i]) && std::isfinite (oR[i]));
        }
    }
    EXPECT (early > 0.0);
    EXPECT (late < early * 0.5);         // it decays
    EXPECT (late > 0.0);                 // but is still there at 1.5 s
    EXPECT (tail < late * 0.1);          // and is gone after the impulse (3.2 s)
}

KTEST (ResonaEngineAll, SoundsWithoutAMicrophone)
{
    auto e = std::make_unique<ResonaEngine>();
    e->prepare (kRate, 1234, defaultState (false));
    const auto out = run (*e, 8.0, 256);
    EXPECT (allFinite (out));
    const double level = rms (out, (size_t) (2.0 * kRate) * 2);
    EXPECT (level > 0.005);              // the seed is listened to, the engines and notes play
    EXPECT (peakOf (out) < 1.2f);        // compressor + limiter
    EXPECT (e->status().notes[0].load() + e->status().notes[1].load() > 0);
}

KTEST (ResonaEngineAll, SameOutputForAnyHostBuffer)
{
    std::vector<float> ref;
    for (int block : { 256, 100, 1031, 32 })
    {
        auto e = std::make_unique<ResonaEngine>();
        e->prepare (kRate, 99, defaultState (false));
        const auto out = run (*e, 3.0, block);
        if (ref.empty())
        {
            ref = out;
            continue;
        }
        bool same = out.size() == ref.size();
        for (size_t i = 0; same && i < out.size(); ++i)
            same = out[i] == ref[i];
        EXPECT (same);
    }
}

KTEST (ResonaEngineAll, SeedChangesTheOutput)
{
    auto a = std::make_unique<ResonaEngine>();
    auto b = std::make_unique<ResonaEngine>();
    a->prepare (kRate, 1, defaultState (false));
    b->prepare (kRate, 2, defaultState (false));
    const auto oa = run (*a, 3.0, 512), ob = run (*b, 3.0, 512);
    double diff = 0;
    for (size_t i = 0; i < oa.size(); ++i)
        diff += std::fabs (oa[i] - ob[i]);
    EXPECT (diff > 1.0);
}

KTEST (ResonaEngineAll, RenderAllocatesNothing)
{
    auto e = std::make_unique<ResonaEngine>();
    EngineState s = defaultState (true);
    s.p.texture = 1.0f;
    s.p.move = 1.0f;
    e->prepare (kRate, 5, s);
    std::vector<float> in ((size_t) (4.0 * kRate));
    for (size_t i = 0; i < in.size(); ++i)
        in[i] = 0.3f * std::sin (6.2831853f * 220.0f * (float) i / (float) kRate);
    std::vector<float> out (512 * 2);

    // state changes from the "UI" between blocks, as the program sends them
    EngineState t = s;
    t.p.engA = EngineType::noise;
    t.p.scale = Scale::dorian;
    g_allocs = 0;
    g_countAllocs = true;
    for (size_t pos = 0; pos + 512 <= in.size(); pos += 512)
    {
        if (pos == 48000)
            e->setState (t);
        e->render (out.data(), 512, in.data() + pos);
    }
    g_countAllocs = false;
    EXPECT_EQ (g_allocs.load(), 0);
}

KTEST (ResonaEngineAll, DryInputFollowsGainPanAndSwitch)
{
    std::vector<float> in ((size_t) (2.0 * kRate));
    for (size_t i = 0; i < in.size(); ++i)
        in[i] = 0.1f * std::sin (6.2831853f * 220.0f * (float) i / (float) kRate);

    auto measure = [&] (float gx, bool on) {
        EngineState s = defaultState (true);
        s.p.drywet = 0.0f;                   // dry only
        s.p.inGx = gx;
        s.p.inOn = on;
        auto e = std::make_unique<ResonaEngine>();
        e->prepare (kRate, 3, s);
        const auto out = run (*e, 2.0, 256, in.data());
        double l = 0, r = 0;
        for (size_t i = (size_t) kRate; i < out.size() / 2; ++i)
        {
            l += (double) out[2 * i] * out[2 * i];
            r += (double) out[2 * i + 1] * out[2 * i + 1];
        }
        return std::pair<double, double> { std::sqrt (l / kRate), std::sqrt (r / kRate) };
    };

    const auto centre = measure (0.5f, true);
    EXPECT (centre.first > 0.02);
    EXPECT_NEAR (centre.first, centre.second, centre.first * 0.02);
    const auto left = measure (0.0f, true);
    EXPECT (left.first > left.second * 5.0);
    const auto off = measure (0.5f, false);
    EXPECT (off.first < 1e-4 && off.second < 1e-4);
}

KTEST (ResonaEngineAll, PulsesFollowTheBeat)
{
    EngineState s = defaultState (false);
    auto e = std::make_unique<ResonaEngine>();
    e->prepare (kRate, 11, s);
    run (*e, 20.0, 480);
    const double expectA = 20.0 / s.d.beatA, expectB = 20.0 / s.d.beatB;
    EXPECT_NEAR ((double) e->status().beats[0].load(), expectA, 2.0);
    EXPECT_NEAR ((double) e->status().beats[1].load(), expectB, 2.0);
    EXPECT (e->status().notes[0].load() <= e->status().beats[0].load());

    // arpeggio off: no more pulses or notes
    s.p.arpOn = false;
    e->setState (s);
    run (*e, 0.1, 480);
    const uint32_t beats = e->status().beats[0].load(), notes = e->status().notes[0].load();
    run (*e, 5.0, 480);
    EXPECT_EQ (e->status().beats[0].load(), beats);
    EXPECT_EQ (e->status().notes[0].load(), notes);
}

KTEST (ResonaEngineAll, ChordsMove)
{
    EngineState s = defaultState (false);
    s.p.speed = 1.0f;                        // fastest chord changes
    auto e = std::make_unique<ResonaEngine>();
    e->prepare (kRate, 21, s);
    run (*e, 60.0, 1024);
    EXPECT (e->status().chords.load() >= 2);
    EXPECT (e->status().seconds.load() > 59.9);
}

KTEST (ResonaEngineAll, ScaleChangeRestartsTheHarmony)
{
    EngineState s = defaultState (false);
    auto e = std::make_unique<ResonaEngine>();
    e->prepare (kRate, 8, s);
    run (*e, 1.0, 256);
    const uint32_t before = e->status().chords.load();
    s.p.scale = Scale::major;
    s.p.root = 7;
    e->setState (s);
    run (*e, 0.5, 256);
    EXPECT_EQ (e->status().chords.load(), before + 1);
    EXPECT_EQ (e->status().chordDegree.load(), 0);
}

KTEST (ResonaEngineAll, FixedChordNeverMoves)
{
    EngineState s = defaultState (false);
    s.p.speed = 1.0f;                        // would change chords every ~5 s
    s.p.chordFixed = true;
    auto e = std::make_unique<ResonaEngine>();
    e->prepare (kRate, 21, s);
    run (*e, 1.0, 1024);
    const uint32_t before = e->status().chords.load();
    run (*e, 40.0, 1024);
    EXPECT_EQ (e->status().chords.load(), before);
    EXPECT_EQ (e->status().chordDegree.load(), 0);
}

KTEST (ResonaEngineAll, TempoSetsPulsesAndChordBars)
{
    EngineState s = defaultState (false);
    s.p.bpm = 120;                           // a sixteenth = 0.125 s, a bar = 2 s
    s.p.chordBars = 1;
    Constellation c;
    s.d = c.derive (s.p);
    EXPECT_NEAR (s.d.beatA, s.d.stepsA * 0.125, 1e-6);
    auto e = std::make_unique<ResonaEngine>();
    e->prepare (kRate, 5, s);
    run (*e, 1.0, 480);
    const uint32_t before = e->status().chords.load();
    run (*e, 20.0, 480);
    EXPECT_NEAR ((double) (e->status().chords.load() - before), 10.0, 1.0);
    EXPECT_NEAR ((double) e->status().beats[0].load(), 21.0 / s.d.beatA, 2.0);
}

KTEST (ResonaEngineAll, InputTrimScalesTheInput)
{
    std::vector<float> in ((size_t) (2.0 * kRate));
    for (size_t i = 0; i < in.size(); ++i)
        in[i] = 0.05f * std::sin (6.2831853f * 220.0f * (float) i / (float) kRate);
    auto level = [&] (float trim) {
        EngineState s = defaultState (true);
        s.p.drywet = 0.0f;
        s.inputTrim = trim;
        auto e = std::make_unique<ResonaEngine>();
        e->prepare (kRate, 3, s);
        return rms (run (*e, 2.0, 256, in.data()), (size_t) kRate * 2);
    };
    const double one = level (1.0f), two = level (2.0f);
    EXPECT (one > 0.005);
    EXPECT_NEAR (two / one, 2.0, 0.1);
}
