// resona_bench: times Resona's DSP on this machine and prints it as a share of one CPU core at the
// given sample rate (100 % = the whole core, in real time). Each section runs alone so the numbers
// say where the time goes.
//
//   resona_bench [--seconds 20] [--rate 48000] [--block 512]
//
// Under qemu-aarch64 the numbers are only a rough ratio, not the speed of a real Cortex-A53.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "resona/character.h"
#include "resona/convolver.h"
#include "resona/constellation.h"
#include "resona/dsp.h"
#include "resona/resona_engine.h"
#include "resona/synth.h"
#include "resona/vocoder.h"

using namespace kerf::resona;

namespace
{
    volatile float g_sink = 0.0f;   // keeps the optimiser from dropping the work
    double g_worst = 0.0;           // the last timeIt's slowest block, as a share of its own time

    double timeIt (double seconds, double rate, int block, const std::function<void (float*, float*, int)>& fn)
    {
        std::vector<float> l ((size_t) block), r ((size_t) block);
        Rng rng (1);
        const long total = (long) (seconds * rate);
        double busy = 0.0;
        g_worst = 0.0;
        const double blockSeconds = block / rate;

        for (long done = 0; done < total; done += block)
        {
            for (int i = 0; i < block; ++i)
            {
                l[(size_t) i] = rng.bipolar() * 0.1f;
                r[(size_t) i] = rng.bipolar() * 0.1f;
            }

            const auto t0 = std::chrono::steady_clock::now();
            fn (l.data(), r.data(), block);
            const double spent = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            busy += spent;
            g_worst = std::max (g_worst, 100.0 * spent / blockSeconds);
            g_sink = g_sink + l[0] + r[(size_t) block - 1];
        }

        return 100.0 * busy / seconds;
    }
}

int main (int argc, char** argv)
{
    double seconds = 20.0, rate = 48000.0;
    int block = 512;

    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&] { return i + 1 < argc ? std::atof (argv[++i]) : 0.0; };
        if (a == "--seconds") seconds = next();
        else if (a == "--rate") rate = next();
        else if (a == "--block") block = (int) next();
        else { std::fprintf (stderr, "usage: resona_bench [--seconds S] [--rate HZ] [--block N]\n"); return 2; }
    }

    ScopedFlushDenormals ftz;
    std::printf ("resona_bench: %.0f s of audio at %.0f Hz, blocks of %d (%% of one core)\n", seconds, rate, block);

    double total = 0.0;
    // each line: the average share of a core, then the slowest block's time as a share of the
    // time that block of audio lasts (over 100 % the sound card runs dry)
    auto report = [&] (const char* name, double pct) { total += pct; std::printf ("  %-44s %6.2f %%  worst block %4.0f %%\n", name, pct, g_worst); };

    // the reverb: Resona's 3.2 s impulse, stereo
    const auto ir = makeResonaIR (3.2, rate, 1);
    // (not summed: for comparison) the two-stage convolver of 0.1.0, and the three stages in one thread
    auto convolverAlone = [&] (const char* name, int mid, int tail) {
        StereoConvolver conv;
        conv.prepare (ir, false, 256, mid, tail);
        const double pct = timeIt (seconds, rate, block, [&] (float* l, float* r, int n) { conv.process (l, r, l, r, n); });
        std::printf ("  %-44s %6.2f %%  worst block %4.0f %%  (not summed)\n", name, pct, g_worst);
    };
    convolverAlone ("convolver 3.2 s stereo, 256 / 2048 (0.1.0)", 2048, 0);
    convolverAlone ("convolver, 256 / 2048 / 16384, one thread", 2048, 16384);
    {
        StereoConvolver conv;
        conv.prepare (ir, true);
        conv.takeWorkerBusySeconds();
        report ("convolver, long stages on a thread", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            conv.process (l, r, l, r, n);
        }));
        std::printf ("  %-44s %6.2f %%\n", "  + its thread (on another core)", 100.0 * conv.takeWorkerBusySeconds() / seconds);
    }

    // two pad engines: 3 slots x (2 saws + sub), stereo low-pass
    {
        Osc o[18];
        for (int i = 0; i < 18; ++i)
            o[i].wave = (i % 3 == 2) ? Wave::sine : Wave::saw;
        Biquad f[4];
        for (auto& b : f) b.c = BiquadCoefs::lowpass (900, 0.9, rate);
        report ("2 pad engines (18 oscillators, 4 biquads)", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            for (int i = 0; i < n; ++i)
            {
                float a = 0, b = 0;
                for (int k = 0; k < 9; ++k) a += o[k].next (110.0f + k, rate);
                for (int k = 9; k < 18; ++k) b += o[k].next (165.0f + k, rate);
                l[i] = f[0].process (a) + f[2].process (b);
                r[i] = f[1].process (a) + f[3].process (b);
            }
        }));
    }

    // vocoder: 8 bands x (2 carrier band-passes + modulator band-pass + 22 Hz low-pass)
    {
        Biquad cb[16], mb[8], lp[8];
        for (int b = 0; b < 8; ++b)
        {
            const double f = 170.0 * std::pow (5600.0 / 170.0, b / 7.0);
            cb[2 * b].c = cb[2 * b + 1].c = BiquadCoefs::bandpass (f, 6, rate);
            mb[b].c = BiquadCoefs::bandpass (f, 6, rate);
            lp[b].c = BiquadCoefs::lowpass (22, 1, rate);
        }
        report ("vocoder, 8 bands (32 biquads)", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            for (int i = 0; i < n; ++i)
            {
                const float m = l[i] - r[i];
                float ol = 0, orr = 0;
                for (int b = 0; b < 8; ++b)
                {
                    const float env = lp[b].process (std::fabs (mb[b].process (m))) * 9.0f;
                    ol += cb[2 * b].process (l[i]) * env;
                    orr += cb[2 * b + 1].process (r[i]) * env;
                }
                l[i] = ol;
                r[i] = orr;
            }
        }));
    }

    // 16 note voices: 2 oscillators + a low-pass whose cutoff moves (coefficients every 32 samples)
    {
        struct V { Osc a, b; Biquad f; ExpEnvelope e; float cut; };
        V v[16];
        for (int k = 0; k < 16; ++k)
        {
            v[k].a.wave = Wave::saw;
            v[k].b.wave = Wave::triangle;
            v[k].cut = 4000.0f;
        }
        report ("16 note voices (32 oscillators, 16 moving filters)", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            for (int k = 0; k < 16; ++k)
                if (! v[k].e.active())
                    v[k].e.start (0.0001f, 0.15f, 0.025f, 0.0001f, 1.5f, rate), v[k].cut = 4000.0f;
            for (int i0 = 0; i0 < n; i0 += 32)
            {
                const int m = std::min (32, n - i0);
                for (int k = 0; k < 16; ++k)
                {
                    v[k].cut *= 0.995f;
                    v[k].f.c = BiquadCoefs::lowpass (v[k].cut + 150.0f, 1.5, rate);
                }
                for (int i = i0; i < i0 + m; ++i)
                {
                    float s = 0;
                    for (int k = 0; k < 16; ++k)
                        s += v[k].f.process (v[k].a.next (220.0f + 30 * k, rate) + v[k].b.next (221.0f + 30 * k, rate)) * v[k].e.next();
                    l[i] = s;
                    r[i] = s;
                }
            }
        }));
    }

    // space without the reverb: 2 chorus lines, the feedback delay with its tone filter, pre-delay
    {
        DelayLine c1l, c1r, c2l, c2r, dl, dr, pl, pr;
        for (auto* d : { &c1l, &c1r, &c2l, &c2r })
            d->prepare ((int) (0.1 * rate));
        dl.prepare ((int) (2.0 * rate));
        dr.prepare ((int) (2.0 * rate));
        pl.prepare ((int) (0.5 * rate));
        pr.prepare ((int) (0.5 * rate));
        Biquad tl, tr;
        tl.c = tr.c = BiquadCoefs::lowpass (2600, 1, rate);
        float ph1 = 0, ph2 = 0, fbl = 0, fbr = 0;
        const auto& sine = SineTable::get();
        report ("chorus + feedback delay + pre-delay", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            for (int i = 0; i < n; ++i)
            {
                ph1 = wrap01 (ph1 + 0.55f / (float) rate);
                ph2 = wrap01 (ph2 + 0.37f / (float) rate);
                c1l.push (l[i]); c1r.push (r[i]); c2l.push (l[i]); c2r.push (r[i]);
                const float d1 = (float) ((0.022 + 0.0035 * sine.at (ph1)) * rate), d2 = (float) ((0.017 + 0.0028 * sine.at (ph2)) * rate);
                const float cl = 0.7f * l[i] + 0.5f * (c1l.read (d1) + c2l.read (d2));
                const float cr = 0.7f * r[i] + 0.5f * (c1r.read (d1) + c2r.read (d2));
                dl.push (cl + fbl); dr.push (cr + fbr);
                const float yl = dl.read ((float) (0.5 * rate)), yr = dr.read ((float) (0.5 * rate));
                fbl = tl.process (yl) * 0.4f; fbr = tr.process (yr) * 0.4f;
                pl.push (cl + yl); pr.push (cr + yr);
                l[i] = pl.read ((float) (0.07 * rate));
                r[i] = pr.read ((float) (0.07 * rate));
            }
        }));
    }

    std::printf ("  %-44s %6.2f %%\n", "sum of the synthetic sections above", total);
    total = 0.0;
    std::printf ("Resona's own classes:\n");

    NoiseTables tables;
    tables.prepare (rate, 3);
    const float chord[4] = { 50, 57, 62, 69 };

    // both engines as pads (the heaviest pair), in kSub blocks
    {
        Rng rng (1);
        SynthEngine a, b;
        a.prepare (rate, &tables);
        b.prepare (rate, &tables);
        a.setType (EngineType::pad, rng);
        b.setType (EngineType::vocoder, rng);
        a.setChord (chord, 4, 50, 0.5f);
        b.setChord (chord, 4, 50, 0.5f);
        a.setBrightness (0.5f, 0.15f);
        b.setBrightness (0.5f, 0.15f);
        float al[kSub], ar[kSub];
        report ("engines A pad + B vocoder (3 slots each)", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            for (int p = 0; p < n; p += kSub)
            {
                const int m = std::min (kSub, n - p);
                a.render (l + p, r + p, m);
                b.render (al, ar, m);
                for (int i = 0; i < m; ++i) { l[p + i] += al[i]; r[p + i] += ar[i]; }
            }
        }));
    }

    // a full pool of notes, refilled as they end (worst case: kMaxNotes plucks at once)
    {
        Rng rng (2);
        NotePool pool;
        pool.prepare (rate, &tables);
        float bl[kSub], br[kSub];
        report ("notes: 16 plucks sounding", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            while (pool.sounding() < kMaxNotes)
                pool.start (pool.sounding() % 2, EngineType::pad, 60.0f + (float) pool.sounding(), 0, 0.8f, 900.0f, 0.4f, rng);
            for (int p = 0; p < n; p += kSub)
            {
                const int m = std::min (kSub, n - p);
                std::fill (l + p, l + p + m, 0.0f);
                std::fill (r + p, r + p + m, 0.0f);
                pool.render (l + p, r + p, bl, br, m);
            }
        }));
    }

    {
        Vocoder voc;
        voc.prepare (rate);
        float ol[kSub], orr[kSub];
        report ("vocoder (8 bands)", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            for (int p = 0; p < n; p += kSub)
            {
                const int m = std::min (kSub, n - p);
                voc.process (l + p, r + p, l + p, ol, orr, m);
                std::copy (ol, ol + m, l + p);
                std::copy (orr, orr + m, r + p);
            }
        }));
    }

    // the character stage with every colour on (the worst case; at the centre it is a gain)
    {
        Rng rng (3);
        Character ch;
        ch.prepare (rate, rng);
        ch.setPitch (chord, 4, 50, 0.5f);
        ch.setMix (0.25f, 0.25f, 0.25f, 0.25f, 0.5f, 0.0);
        float ol[kSub], orr[kSub];
        report ("character, all four colours on", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            for (int p = 0; p < n; p += kSub)
            {
                const int m = std::min (kSub, n - p);
                ch.process (l + p, r + p, ol, orr, m);
                std::copy (ol, ol + m, l + p);
                std::copy (orr, orr + m, r + p);
            }
        }));
    }

    std::printf ("  %-44s %6.2f %%\n", "sum of Resona's classes above", total);

    // the whole graph, as the program runs it (input: the bench's noise, or the internal seed)
    std::printf ("The whole engine (ResonaEngine::render, the reverb's long stages on their own thread as in the program):\n");
    auto whole = [&] (const char* name, EngineState s, bool thread) {
        auto e = std::make_unique<ResonaEngine>();
        e->prepare (rate, 77, s, thread);
        e->takeReverbThreadSeconds();
        std::vector<float> out ((size_t) block * 2);
        const double pct = timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            e->render (out.data(), n, s.inputPresent ? l : nullptr);
            l[0] = out[0];
            r[(size_t) n - 1] = out[(size_t) n * 2 - 1];
        });
        std::printf ("  %-44s %6.2f %%  worst block %4.0f %%  (notes %u, grains now %d)\n", name, pct, g_worst,
                     (unsigned) (e->status().notes[0].load() + e->status().notes[1].load()), e->status().grains.load());
        if (thread)
            std::printf ("  %-44s %6.2f %%\n", "  + the reverb's thread (on another core)", 100.0 * e->takeReverbThreadSeconds() / seconds);
    };
    {
        EngineState s;
        Constellation c;
        s.d = c.derive (s.p);
        whole ("defaults, no microphone, all in one thread", s, false);
        whole ("defaults, no microphone (seed)", s, true);
        s.inputPresent = true;
        whole ("defaults, microphone (noise)", s, true);
        // the heaviest corners: every colour, dense notes and grains, a vocoder engine
        s.p.move = 1.0f;
        s.p.texture = 1.0f;
        s.p.size = 0.0f;
        s.p.engB = EngineType::vocoder;
        s.d.charPcm = s.d.charFm = s.d.charGrain = s.d.charNoise = 0.25f;
        s.d.beatA = s.d.beatB = 0.12f;
        whole ("worst case: all colours, dense notes, grains", s, true);
    }
    return 0;
}
