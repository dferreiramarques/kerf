// resona_bench: times Resona's DSP on this machine and prints it as a share of one CPU core at the
// given sample rate (100 % = the whole core, in real time). Each section runs alone so the numbers
// say where the time goes.
//
//   resona_bench [--seconds 20] [--rate 48000] [--block 512]
//
// Under qemu-aarch64 the numbers are only a rough ratio, not the speed of a real Cortex-A53.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "resona/convolver.h"
#include "resona/dsp.h"

using namespace kerf::resona;

namespace
{
    volatile float g_sink = 0.0f;   // keeps the optimiser from dropping the work

    double timeIt (double seconds, double rate, int block, const std::function<void (float*, float*, int)>& fn)
    {
        std::vector<float> l ((size_t) block), r ((size_t) block);
        Rng rng (1);
        const long total = (long) (seconds * rate);
        double busy = 0.0;

        for (long done = 0; done < total; done += block)
        {
            for (int i = 0; i < block; ++i)
            {
                l[(size_t) i] = rng.bipolar() * 0.1f;
                r[(size_t) i] = rng.bipolar() * 0.1f;
            }

            const auto t0 = std::chrono::steady_clock::now();
            fn (l.data(), r.data(), block);
            busy += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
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
    auto report = [&] (const char* name, double pct) { total += pct; std::printf ("  %-44s %6.2f %%\n", name, pct); };

    // the reverb: Resona's 3.2 s impulse, stereo
    {
        StereoConvolver conv;
        conv.prepare (makeResonaIR (3.2, rate, 1));
        report ("convolver 3.2 s stereo (256 / 2048)", timeIt (seconds, rate, block, [&] (float* l, float* r, int n) {
            conv.process (l, r, l, r, n);
        }));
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

    std::printf ("  %-44s %6.2f %%\n", "sum of the sections above", total);
    return 0;
}
