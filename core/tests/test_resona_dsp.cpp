// Tests for Resona's DSP primitives (core/src/resona): the FFT, the partitioned convolver against a
// direct convolution, the Web Audio biquads, AudioParam-like smoothing and ramps, the stereo
// panner, the oscillators, the impulse of makeIR and its normalisation.

#include <algorithm>
#include <cmath>
#include <vector>

#include "minitest.h"
#include "resona/convolver.h"
#include "resona/dsp.h"
#include "resona/fft.h"

using namespace kerf::resona;

namespace
{
    std::vector<float> noise (int n, uint32_t seed)
    {
        Rng r (seed);
        std::vector<float> v ((size_t) n);
        for (auto& x : v)
            x = r.bipolar();
        return v;
    }

    // Gain of a filter at `freq`: RMS out / RMS in of a sine, after the transient.
    double gainAt (Biquad f, double freq, double rate)
    {
        f.reset();
        const int n = (int) rate;
        double si = 0, so = 0;
        for (int i = 0; i < n; ++i)
        {
            const float x = (float) std::sin (2 * 3.14159265358979 * freq * i / rate);
            const float y = f.process (x);
            if (i > n / 2)
            {
                si += (double) x * x;
                so += (double) y * y;
            }
        }
        return std::sqrt (so / si);
    }

    double rms (const float* x, int n)
    {
        double s = 0;
        for (int i = 0; i < n; ++i)
            s += (double) x[i] * x[i];
        return std::sqrt (s / std::max (n, 1));
    }
}

KTEST (ResonaFft, MatchesADirectDft)
{
    for (int n : { 4, 16, 512 })
    {
        RealFft fft (n);
        auto x = noise (n, 7u + (uint32_t) n);
        std::vector<float> re ((size_t) fft.bins()), im ((size_t) fft.bins());
        fft.forward (x.data(), re.data(), im.data());

        double worst = 0;
        for (int k = 0; k <= n / 2; ++k)
        {
            double sr = 0, si = 0;
            for (int t = 0; t < n; ++t)
            {
                sr += x[(size_t) t] * std::cos (2 * 3.14159265358979 * k * t / n);
                si -= x[(size_t) t] * std::sin (2 * 3.14159265358979 * k * t / n);
            }
            worst = std::max (worst, std::fabs (sr - re[(size_t) k]) + std::fabs (si - im[(size_t) k]));
        }
        EXPECT (worst < 1e-3 * n);
    }
}

KTEST (ResonaFft, InverseGivesNTimesTheInput)
{
    const int n = 1024;
    RealFft fft (n);
    auto x = noise (n, 3);
    std::vector<float> re ((size_t) fft.bins()), im ((size_t) fft.bins()), y ((size_t) n);
    fft.forward (x.data(), re.data(), im.data());
    fft.inverse (re.data(), im.data(), y.data());

    double worst = 0;
    for (int i = 0; i < n; ++i)
        worst = std::max (worst, (double) std::fabs (y[(size_t) i] / n - x[(size_t) i]));
    EXPECT (worst < 1e-5);
}

namespace
{
    // Runs the convolver over `in` in uneven chunks and compares with a direct convolution delayed
    // by the convolver's latency.
    double convolverError (int irLen, int head, int mid, int tail, int inLen, float scale, bool worker = false)
    {
        auto ir = noise (irLen, 11);
        for (int i = 0; i < irLen; ++i)
            ir[(size_t) i] *= std::exp (-3.0f * i / irLen);
        auto in = noise (inLen, 12);

        PartitionedConvolver c;
        c.prepare (ir.data(), irLen, scale, head, mid, tail);
        ConvolverWorker w;               // after c: it stops before c goes
        if (worker)
        {
            c.setWorker (&w);
            w.start ({ &c });
        }

        std::vector<float> out ((size_t) inLen);
        const int chunks[] = { 37, 1, 100, 513, 64, 7, 2048, 300 };
        int pos = 0, ci = 0;
        while (pos < inLen)
        {
            const int k = std::min (chunks[ci++ % 8], inLen - pos);
            std::vector<float> buf (in.begin() + pos, in.begin() + pos + k);
            c.process (buf.data(), buf.data(), k);   // in place
            std::copy (buf.begin(), buf.end(), out.begin() + pos);
            pos += k;
        }

        const int lat = c.latency();
        double worst = 0, peak = 0;
        for (int n = 0; n < inLen; ++n)
        {
            double ref = 0;
            const int m = n - lat;
            if (m >= 0)
                for (int k = 0; k < irLen && k <= m; ++k)
                    ref += (double) ir[(size_t) k] * in[(size_t) (m - k)];
            ref *= scale;
            worst = std::max (worst, std::fabs (ref - out[(size_t) n]));
            peak = std::max (peak, std::fabs (ref));
        }
        return worst / std::max (peak, 1e-9);
    }
}

KTEST (ResonaConvolver, MatchesDirectConvolutionWithTwoStages)
{
    EXPECT (convolverError (5000, 64, 512, 0, 9000, 1.0f) < 1e-4);
}

KTEST (ResonaConvolver, MatchesDirectConvolutionWithOneStage)
{
    EXPECT (convolverError (300, 64, 512, 0, 3000, 0.5f) < 1e-4);    // impulse shorter than the tail block
    EXPECT (convolverError (512, 64, 512, 0, 3000, 1.0f) < 1e-4);    // exactly one tail block long
}

KTEST (ResonaConvolver, MatchesDirectConvolutionWithThreeStages)
{
    // head [0, 256), mid [256, 1024), tail [1024, 12000)
    EXPECT (convolverError (12000, 32, 128, 512, 20000, 1.0f) < 1e-4);
    // a mid stage that the impulse ends in, and a tail that is never made
    EXPECT (convolverError (700, 32, 128, 512, 4000, 1.0f) < 1e-4);
}

KTEST (ResonaConvolver, WorkerThreadGivesTheSameOutput)
{
    EXPECT (convolverError (12000, 32, 128, 512, 20000, 1.0f, true) < 1e-4);

    // to the bit: the jobs are summed in at the same moments whoever does them
    auto ir = noise (9000, 21);
    auto in = noise (30000, 22);
    PartitionedConvolver a, b;
    a.prepare (ir.data(), 9000, 0.5f, 32, 128, 512);
    b.prepare (ir.data(), 9000, 0.5f, 32, 128, 512);
    ConvolverWorker w;
    b.setWorker (&w);
    w.start ({ &b });
    std::vector<float> ya (in.size()), yb (in.size());
    for (size_t pos = 0; pos < in.size(); pos += 480)
    {
        const int k = (int) std::min<size_t> (480, in.size() - pos);
        a.process (in.data() + pos, ya.data() + pos, k);
        b.process (in.data() + pos, yb.data() + pos, k);
    }
    w.stop();
    EXPECT (ya == yb);
    EXPECT (w.takeBusySeconds() >= 0.0);
}

KTEST (ResonaConvolver, StereoWorkerStartsAndStops)
{
    auto ir = makeResonaIR (0.5, 48000.0, 3);
    StereoConvolver c;
    c.prepare (ir, true);
    EXPECT (c.background());
    std::vector<float> l (4800, 0.0f), r (4800, 0.0f);
    l[0] = r[0] = 1.0f;
    for (int i = 0; i < 4800; i += 32)
        c.process (l.data() + i, r.data() + i, l.data() + i, r.data() + i, 32);
    c.reset();
    c.prepare (ir, false);                     // again, now without the thread
    EXPECT (! c.background());
}

KTEST (ResonaConvolver, ResetForgetsTheTail)
{
    std::vector<float> ir (4000, 0.0f);
    ir[3000] = 1.0f;
    PartitionedConvolver c;
    c.prepare (ir.data(), (int) ir.size(), 1.0f, 64, 512);
    std::vector<float> x (2000, 0.0f);
    x[0] = 1.0f;
    c.process (x.data(), x.data(), 2000);
    c.reset();
    std::vector<float> y (6000, 0.0f);
    c.process (y.data(), y.data(), 6000);
    EXPECT (rms (y.data(), 6000) == 0.0);
}

KTEST (ResonaConvolver, ImpulseLandsAtItsDelayPlusLatency)
{
    std::vector<float> ir (6000, 0.0f);
    ir[10] = 1.0f;
    ir[4321] = 0.5f;
    PartitionedConvolver c;
    c.prepare (ir.data(), (int) ir.size(), 1.0f, 256, 2048);
    std::vector<float> x (9000, 0.0f);
    x[100] = 1.0f;
    c.process (x.data(), x.data(), 9000);
    const int lat = c.latency();
    EXPECT_NEAR (x[(size_t) (100 + 10 + lat)], 1.0, 1e-5);
    EXPECT_NEAR (x[(size_t) (100 + 4321 + lat)], 0.5, 1e-5);
    EXPECT_NEAR (x[(size_t) (100 + 11 + lat)], 0.0, 1e-5);
}

KTEST (ResonaImpulse, ShapeOfMakeIR)
{
    const double rate = 48000;
    auto ir = makeResonaIR (3.2, rate, 1);
    const int pre = (int) std::floor (rate * 0.025);
    EXPECT_EQ ((int) ir.left.size(), pre + (int) std::floor (rate * 3.2));
    EXPECT_EQ (ir.left.size(), ir.right.size());

    double before = 0;
    for (int i = 0; i < pre; ++i)
        before += std::fabs (ir.left[(size_t) i]);
    EXPECT (before == 0.0);

    // -60 dB at the end: the last 10 % is far quieter than the first
    const int tenth = (int) ir.left.size() / 10;
    const double first = rms (ir.left.data() + pre, tenth);
    const double last = rms (ir.left.data() + ir.left.size() - tenth, tenth);
    EXPECT (last < first * 0.01);
    EXPECT (ir.left[(size_t) pre + 1000] != ir.right[(size_t) pre + 1000]);   // decorrelated

    const float s = webAudioNormalizationScale (ir);
    EXPECT (std::isfinite (s) && s > 0.0f);
    // Chromium: scale = (1 / rms) * 10^(-58/20) * 44100 / rate
    double p = 0;
    for (float v : ir.left) p += (double) v * v;
    for (float v : ir.right) p += (double) v * v;
    const double r = std::sqrt (p / (2.0 * ir.left.size()));
    EXPECT_NEAR (s, (1.0 / r) * std::pow (10.0, -2.9) * 44100.0 / rate, 1e-4 * s);
}

KTEST (ResonaBiquad, LowpassFollowsTheWebAudioFormulas)
{
    const double rate = 48000;
    Biquad lp;
    lp.c = BiquadCoefs::lowpass (1000, 0.0, rate);           // Q in dB: 0 dB = unity at the cutoff
    EXPECT_NEAR (gainAt (lp, 50, rate), 1.0, 0.01);
    EXPECT_NEAR (gainAt (lp, 1000, rate), 1.0, 0.02);
    EXPECT (gainAt (lp, 8000, rate) < 0.03);

    lp.c = BiquadCoefs::lowpass (1000, 12.0, rate);          // +12 dB of resonance
    EXPECT_NEAR (gainAt (lp, 1000, rate), std::pow (10.0, 12.0 / 20.0), 0.08);

    Biquad hp;
    hp.c = BiquadCoefs::highpass (120, 1.0, rate);
    EXPECT (gainAt (hp, 20, rate) < 0.05);
    EXPECT_NEAR (gainAt (hp, 5000, rate), 1.0, 0.01);
}

KTEST (ResonaBiquad, BandpassPeaksAtUnity)
{
    const double rate = 48000;
    Biquad bp;
    bp.c = BiquadCoefs::bandpass (440, 6.0, rate);
    EXPECT_NEAR (gainAt (bp, 440, rate), 1.0, 0.01);
    // -3 dB points at f0 (sqrt(1 + 1/4Q^2) +- 1/2Q)
    const double q = 6.0, lo = 440 * (std::sqrt (1 + 1 / (4 * q * q)) - 1 / (2 * q));
    EXPECT_NEAR (gainAt (bp, lo, rate), std::sqrt (0.5), 0.02);
    EXPECT (gainAt (bp, 4400, rate) < 0.05);
}

KTEST (ResonaSmoother, SetTargetAtTimeReaches63PercentAfterTau)
{
    const double rate = 48000;
    Smoother s;
    s.reset (0.0f);
    s.setTarget (1.0f, 0.1f, rate);
    float v = 0;
    for (int i = 0; i < 4800; ++i)
        v = s.next();
    EXPECT_NEAR (v, 1.0 - std::exp (-1.0), 1e-3);

    Smoother b;
    b.reset (0.0f);
    b.setTarget (1.0f, 0.1f, rate);
    EXPECT_NEAR (b.advance (4800), v, 1e-4);
}

KTEST (ResonaEnvelope, ExponentialRampsLandOnTheirValues)
{
    const double rate = 48000;
    ExpEnvelope e;
    e.start (0.0001f, 0.15f, 0.025f, 0.0001f, 1.0f, rate);
    float peak = 0, at = 0;
    int n = 0;
    while (e.active())
    {
        const float v = e.next();
        if (v > peak) { peak = v; at = (float) n; }
        ++n;
    }
    EXPECT_NEAR (peak, 0.15, 1e-3);
    EXPECT_NEAR (at / rate, 0.025, 1e-3);
    EXPECT_NEAR (n / rate, 1.0, 1e-3);
    EXPECT_EQ (e.next(), 0.0f);
}

KTEST (ResonaPanner, EqualPowerAsWebAudio)
{
    float l, r;
    panMono (1.0f, 0.0f, l, r);
    EXPECT_NEAR (l, std::sqrt (0.5), 1e-5);
    EXPECT_NEAR (r, std::sqrt (0.5), 1e-5);
    panMono (1.0f, -1.0f, l, r);
    EXPECT_NEAR (l, 1.0, 1e-5);
    EXPECT_NEAR (r, 0.0, 1e-5);

    panStereo (0.3f, -0.2f, 0.0f, l, r);                       // centre: untouched
    EXPECT_NEAR (l, 0.3, 1e-6);
    EXPECT_NEAR (r, -0.2, 1e-6);
    panStereo (0.3f, -0.2f, -1.0f, l, r);                      // hard left: everything on the left
    EXPECT_NEAR (l, 0.1, 1e-6);
    EXPECT_NEAR (r, 0.0, 1e-6);
}

KTEST (ResonaOsc, WavesHaveTheirPitchAndLevel)
{
    const double rate = 48000;
    for (Wave w : { Wave::sine, Wave::saw, Wave::square, Wave::triangle })
    {
        Osc o;
        o.wave = w;
        const int n = 48000;
        std::vector<float> y ((size_t) n);
        for (int i = 0; i < n; ++i)
            y[(size_t) i] = o.next (220.0f, rate);

        // pitch from rising zero crossings over the last half second
        int crossings = 0;
        float mx = 0, mean = 0;
        for (int i = n / 2 + 1; i < n; ++i)
        {
            if (y[(size_t) i - 1] < 0 && y[(size_t) i] >= 0) ++crossings;
            mx = std::max (mx, std::fabs (y[(size_t) i]));
            mean += y[(size_t) i];
        }
        mean /= n / 2;
        EXPECT_NEAR (crossings / 0.5, 220.0, 4.0);
        EXPECT (mx > 0.9f && mx < 1.15f);
        EXPECT (std::fabs (mean) < 0.02f);
    }
}

KTEST (ResonaDelay, ReadsBetweenSamples)
{
    DelayLine d;
    d.prepare (100);
    for (int i = 0; i < 50; ++i)
        d.push ((float) i);
    EXPECT_NEAR (d.read (0.0f), 49.0, 1e-6);
    EXPECT_NEAR (d.read (10.0f), 39.0, 1e-6);
    EXPECT_NEAR (d.read (10.25f), 38.75, 1e-5);
}

KTEST (ResonaNoise, RandomAndPinkStayInRange)
{
    Rng r (5);
    PinkNoise p;
    float lo = 1, hi = -1, plo = 0, phi = 0;
    for (int i = 0; i < 100000; ++i)
    {
        const float u = r.uniform();
        lo = std::min (lo, u);
        hi = std::max (hi, u);
        const float v = p.next (r.bipolar());
        plo = std::min (plo, v);
        phi = std::max (phi, v);
    }
    EXPECT (lo >= 0.0f && lo < 0.001f);
    EXPECT (hi < 1.0f && hi > 0.999f);
    EXPECT (plo > -1.5f && phi < 1.5f && phi > 0.2f);
}
