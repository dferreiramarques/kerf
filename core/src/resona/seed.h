#pragma once

// The internal seed: what Resona listens to when there is no microphone (not in the web app, which
// needs one). A quiet voice-like hum on notes of the scale, in phrases with silences between them,
// over a faint breath of noise, so that the room analysis has pitches to follow and levels to react
// to. It feeds only the listening path (the vocoder's modulator, the analysis and the grains), not
// the dry output. Deterministic for a given seed.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "dsp.h"
#include "harmony.h"
#include "params.h"

namespace kerf::resona
{
    class Seed
    {
    public:
        void prepare (double rate, uint32_t seed) noexcept
        {
            rate_ = rate;
            rng_.reseed (seed);
            phase_ = vib_ = swell_ = 0.0f;
            amp_ = 0.0f;
            left_ = (int) (rate * 1.0);           // a second of quiet first
            sounding_ = false;
            breathLp_.c = BiquadCoefs::lowpass (900.0, 0.0, rate);
            breathLp_.reset();
        }

        void setScale (Scale s, int root) noexcept
        {
            scale_ = s;
            root_ = root;
        }

        bool sounding() const noexcept { return sounding_; }
        float frequency() const noexcept { return freq_; }

        // Writes n samples (mono).
        void render (float* out, int n) noexcept
        {
            const auto& sine = SineTable::get();
            const float inv = (float) (1.0 / rate_);

            for (int i = 0; i < n; ++i)
            {
                if (--left_ <= 0)
                    nextPhrase();

                const float target = sounding_ ? level_ : 0.0f;
                amp_ += (target - amp_) * (sounding_ ? attack_ : release_);

                vib_ = wrap01 (vib_ + 5.0f * inv);
                const float f = freq_ * (1.0f + 0.009f * sine.at (vib_));       // +-0.15 semitone
                phase_ = wrap01 (phase_ + f * inv);
                const float tone = sine.at (phase_) + 0.3f * sine.at (wrap01 (phase_ * 2.0f));

                swell_ = wrap01 (swell_ + 0.1f * inv);
                const float breath = breathLp_.process (pink_.next (rng_.bipolar())) * (0.004f + 0.003f * sine.at (swell_));

                out[i] = tone * amp_ + breath;
            }
        }

    private:
        void nextPhrase() noexcept
        {
            if (sounding_)
            {
                sounding_ = false;
                left_ = (int) (rate_ * (0.5 + rng_.uniform() * 3.5));          // 0.5 .. 4 s of quiet
                return;
            }

            // a note of the scale between A3 and D5
            const int midi = snapToScale (scale_, root_, 57.0 + (double) (int) (rng_.uniform() * 18.0f));
            freq_ = mtof ((float) midi);
            level_ = 0.06f + rng_.uniform() * 0.06f;
            sounding_ = true;
            left_ = (int) (rate_ * (0.8 + rng_.uniform() * 2.2));              // 0.8 .. 3 s
            attack_ = (float) (1.0 - std::exp (-1.0 / (0.08 * rate_)));
            release_ = (float) (1.0 - std::exp (-1.0 / (0.2 * rate_)));
        }

        double rate_ = 48000.0;
        Rng rng_;
        PinkNoise pink_;
        Biquad breathLp_;
        Scale scale_ = Scale::minor;
        int root_ = 2;
        bool sounding_ = false;
        int left_ = 0;
        float freq_ = 220.0f, level_ = 0.08f, amp_ = 0.0f;
        float attack_ = 0.001f, release_ = 0.0005f;
        float phase_ = 0.0f, vib_ = 0.0f, swell_ = 0.0f;
    };
}
