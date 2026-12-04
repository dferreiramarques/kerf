#pragma once

// Resona's granular texture (spawnGrain in resona.html): short pieces of what the room said a
// moment ago (D.grainBack seconds back, give or take 40 %), played at the ratio that tunes the last
// sung pitch to the scale, under a Hann envelope at half height, panned at random within +-0.6.
// kMaxGrains at once; the oldest is stolen.

#include <cmath>
#include <cstdint>

#include "dsp.h"
#include "params.h"

namespace kerf::resona
{
    class GrainPool
    {
    public:
        static constexpr int kCurve = 256;

        void prepare (double rate) noexcept
        {
            rate_ = rate;
            for (int i = 0; i < kCurve; ++i)
                curve_[i] = 0.5f * (0.5f - 0.5f * std::cos (2.0f * kPi * (float) i / (float) (kCurve - 1)));
            for (auto& g : g_)
                g.active = false;
        }

        // spawnGrain(when): `delay` samples from the start of the next render(); the history is
        // the listening ring, `write` its write position now. Returns false if too short.
        bool spawn (int delay, float size, float grainBack, float ratio, int write, int length, Rng& rng) noexcept
        {
            const float dur = sizeSec (size);
            const int gs = (int) std::floor (dur * rate_);
            if (gs < 64)
                return false;

            const int back = (int) std::floor (rate_ * std::min (4.6f, grainBack * (0.6f + rng.uniform() * 0.8f))) + gs;
            const int start = ((write - back) % length + length) % length;
            const float pan = rng.bipolar() * 0.6f;

            Grain* g = nullptr;
            for (auto& c : g_)
                if (! c.active) { g = &c; break; }
            if (g == nullptr)
            {
                g = &g_[0];
                for (auto& c : g_)
                    if (c.serial < g->serial)
                        g = &c;
            }

            g->active = true;
            g->serial = ++serial_;
            g->wait = std::max (0, delay);
            g->pos = (double) start;
            g->ratio = std::max (0.05f, ratio);
            g->total = std::max (1, (int) std::lround (gs / g->ratio));      // pd = dur / ratio
            g->elapsed = 0;
            g->pan = PanGains::of (pan);
            return true;
        }

        int sounding() const noexcept
        {
            int n = 0;
            for (const auto& g : g_)
                n += g.active ? 1 : 0;
            return n;
        }

        // Adds the grains (n <= any block size) to L / R, reading the history ring.
        void render (float* L, float* R, int n, const float* history, int length) noexcept
        {
            for (auto& g : g_)
            {
                if (! g.active)
                    continue;
                if (g.wait >= n)
                {
                    g.wait -= n;
                    continue;
                }

                const float scale = (float) (kCurve - 1) / (float) g.total;
                for (int i = g.wait; i < n; ++i)
                {
                    if (g.elapsed >= g.total)
                    {
                        g.active = false;
                        break;
                    }
                    const int ip = (int) g.pos;
                    const float fr = (float) (g.pos - ip);
                    const int j = ip + 1 == length ? 0 : ip + 1;
                    const float x = history[ip] + (history[j] - history[ip]) * fr;
                    const float c = (float) g.elapsed * scale;
                    const int ci = std::min ((int) c, kCurve - 2);
                    const float env = curve_[ci] + (curve_[ci + 1] - curve_[ci]) * (c - (float) ci);
                    const float y = x * env;
                    L[i] += y * g.pan.l;
                    R[i] += y * g.pan.r;
                    g.pos += g.ratio;
                    if (g.pos >= length)
                        g.pos -= length;
                    ++g.elapsed;
                }
                g.wait = 0;
            }
        }

    private:
        struct Grain
        {
            bool active = false;
            uint64_t serial = 0;
            int wait = 0;
            double pos = 0;
            float ratio = 1;
            int total = 0, elapsed = 0;
            PanGains pan;
        };

        double rate_ = 48000.0;
        float curve_[kCurve] = {};
        Grain g_[kMaxGrains];
        uint64_t serial_ = 0;
    };
}
