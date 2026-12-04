#include "character.h"

#include <algorithm>
#include <cmath>

namespace kerf::resona
{
    namespace
    {
        constexpr float kSilent = 1e-5f;        // below this a colour is not computed at all

        bool silent (const Smoother& s) noexcept { return s.value() < kSilent && s.target() < kSilent; }
    }

    void Character::prepare (double rate, Rng& rng)
    {
        rate_ = rate;
        invRate_ = (float) (1.0 / rate);

        // grainEnv(): grains of 15..85 ms, gaps of 0..60 ms, levels 0.5..1, sin^2 shape
        const int len = (int) (rate * 3.0);
        chopEnv_.assign ((size_t) len, 0.0f);
        for (int i = 0; i < len;)
        {
            const int g = (int) std::floor (rate * (0.015 + rng.uniform() * 0.07));
            const int gap = (int) std::floor (rate * rng.uniform() * 0.06);
            const float a = 0.5f + 0.5f * rng.uniform();
            for (int k = 0; k < g && i + k < len; ++k)
            {
                const float s = std::sin (kPi * (float) k / (float) g);
                chopEnv_[(size_t) (i + k)] = a * s * s;
            }
            i += g + gap;
        }
        chop_ = LoopReader { chopEnv_.data(), len, 0.0 };

        // pcmNoise(): a 15-bit LFSR, each value held for rate / (4 x middle C) samples
        const int nlen = (int) (rate * 2.0);
        lfsr_.assign ((size_t) nlen, 0.0f);
        const int hold = std::max (1, (int) std::lround (rate / (mtof (60.0f) * 4.0)));
        int r = 1, c = 0;
        float v = 0.0f;
        for (int i = 0; i < nlen; ++i)
        {
            if (c-- <= 0)
            {
                const int bit = (r ^ (r >> 1)) & 1;
                r = (r >> 1) | (bit << 14);
                v = (r & 1) ? 0.5f : -0.5f;
                c = hold;
            }
            lfsr_[(size_t) i] = v;
        }
        noise_ = LoopReader { lfsr_.data(), nlen, 0.0 };
        noiseLp_.c = BiquadCoefs::lowpass (7000.0, 1.0, rate);
        noiseLp_.reset();
        noiseRate_.reset (1.0f);

        clean_.reset (1.0f);
        crushG_.reset (0.0f);
        bits_.reset (12.0f);
        hold_.reset (1.0f);
        chopG_.reset (0.0f);
        chopRate_.reset (1.0f);
        fmG_.reset (0.0f);
        noiseG_.reset (0.0f);
        crushCount_[0] = crushCount_[1] = 0;
        crushValue_[0] = crushValue_[1] = 0.0f;

        const float ratios[3] = { 1.0f, 2.0f, 1.414f };
        for (int i = 0; i < kFmVoices; ++i)
        {
            FmVoice& f = fm_[i];
            f.car = f.mod = 0.0f;
            f.ratio = ratios[i % 3];
            f.target = 220.0f;
            f.ph = rng.uniform() * 6.0f;
            f.carF.reset (440.0f);
            f.modF.reset (440.0f);
            f.index.reset (0.0f);
            f.pan = PanGains::of ((float) (i - 1) * 0.6f);
        }
    }

    void Character::setPitch (const float* chordNotes, int count, float chordRoot, float glide) noexcept
    {
        if (count <= 0)
            return;

        for (int i = 0; i < kFmVoices; ++i)
        {
            FmVoice& f = fm_[i];
            f.target = mtof (chordNotes[i % count] + 12.0f);
            f.carF.setTarget (f.target, glide, rate_);
            f.modF.setTarget (f.target * f.ratio, glide, rate_);
        }

        noiseRate_.setTarget (mtof (chordRoot) / mtof (60.0f), glide, rate_);
    }

    void Character::setMix (float pcm, float fm, float grain, float noise, float derivaM, double seconds) noexcept
    {
        clean_.setTarget (std::max (0.1f, 1.0f - 0.8f * std::max (pcm, grain) - 0.3f * fm - 0.3f * noise), 0.15f, rate_);
        crushG_.setTarget (pcm * 0.24f, 0.15f, rate_);
        bits_.setTarget (12.0f - 9.0f * pcm, 0.1f, rate_);
        hold_.setTarget (1.0f + 30.0f * pcm * pcm, 0.1f, rate_);
        chopG_.setTarget (grain * 2.1f, 0.15f, rate_);
        chopRate_.setTarget (0.6f + derivaM * 1.6f, 0.2f, rate_);
        fmG_.setTarget (fm * 0.38f, 0.15f, rate_);
        noiseG_.setTarget (noise * 0.10f, 0.15f, rate_);

        for (int i = 0; i < kFmVoices; ++i)
        {
            FmVoice& f = fm_[i];
            const float idx = (0.4f + 5.5f * fm) * (0.75f + 0.25f * (float) std::sin (seconds * 0.31 + f.ph));
            f.index.setTarget (f.target * f.ratio * idx, 0.12f, rate_);
        }
    }

    void Character::process (const float* busL, const float* busR, float* outL, float* outR, int n) noexcept
    {
        const float clean = clean_.advance (n);
        for (int i = 0; i < n; ++i)
        {
            outL[i] = busL[i] * clean;
            outR[i] = busR[i] * clean;
        }

        // pcm: x4, quantised to `bits`, held for `hold` samples
        {
            const float g = crushG_.advance (n);
            const float bits = bits_.advance (n);
            const int hold = std::max (1, (int) std::lround (hold_.advance (n)));
            if (! silent (crushG_))
            {
                const float q = std::exp2 (bits - 1.0f), iq = 1.0f / q;
                const float* in[2] = { busL, busR };
                float* out[2] = { outL, outR };
                for (int ch = 0; ch < 2; ++ch)
                {
                    int c = crushCount_[ch];
                    float v = crushValue_[ch];
                    for (int i = 0; i < n; ++i)
                    {
                        if (c <= 0)
                        {
                            v = std::floor (in[ch][i] * 4.0f * q + 0.5f) * iq;   // Math.round
                            c = hold;
                        }
                        --c;
                        out[ch][i] += v * g;
                    }
                    crushCount_[ch] = c;
                    crushValue_[ch] = v;
                }
            }
        }

        // grain: the bus times the grain envelope
        {
            const float g = chopG_.advance (n);
            const double rate = chopRate_.advance (n);
            if (! silent (chopG_))
            {
                for (int i = 0; i < n; ++i)
                {
                    const float e = chop_.next (rate) * g;
                    outL[i] += busL[i] * e;
                    outR[i] += busR[i] * e;
                }
            }
            else
            {
                chop_.pos = std::fmod (chop_.pos + rate * n, (double) chop_.length);
            }
        }

        // fm: carrier frequency = its own + the modulator times the index
        {
            const float g = fmG_.advance (n);
            float cf[kFmVoices], mf[kFmVoices], ix[kFmVoices];
            for (int v = 0; v < kFmVoices; ++v)
            {
                cf[v] = fm_[v].carF.advance (n);
                mf[v] = fm_[v].modF.advance (n);
                ix[v] = fm_[v].index.advance (n);
            }

            if (! silent (fmG_))
            {
                const auto& sine = SineTable::get();
                for (int v = 0; v < kFmVoices; ++v)
                {
                    FmVoice& f = fm_[v];
                    const float gl = f.pan.l * 0.22f * g, gr = f.pan.r * 0.22f * g;
                    const float modInc = mf[v] * invRate_;
                    for (int i = 0; i < n; ++i)
                    {
                        const float m = sine.at (f.mod) * ix[v];
                        const float y = sine.at (f.car);
                        f.car = wrap01 (f.car + (cf[v] + m) * invRate_);
                        f.mod = wrap01 (f.mod + modInc);
                        outL[i] += y * gl;
                        outR[i] += y * gr;
                    }
                }
            }
        }

        // noise: the LFSR played at the root's rate, low-passed at 7 kHz, mono (the same on both sides)
        {
            const float g = noiseG_.advance (n);
            const double rate = noiseRate_.advance (n);
            if (! silent (noiseG_))
            {
                for (int i = 0; i < n; ++i)
                {
                    const float y = noiseLp_.process (noise_.next (rate)) * g;
                    outL[i] += y;
                    outR[i] += y;
                }
            }
            else
            {
                noise_.pos = std::fmod (noise_.pos + rate * n, (double) noise_.length);
            }
        }
    }
}
