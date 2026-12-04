#pragma once

// Resona's vocoder (buildGraph in resona.html), with kVocoderBands bands spread geometrically from
// BAND_LO to BAND_HI. Per band: the carrier (the synth, stereo) through a band-pass whose gain is
// the modulator (what the room says, mono) through the same band-pass, rectified, smoothed by a
// low-pass at D.vocLP and multiplied by VOC_MAKEUP. Both band-passes have Q 6; the low-pass has
// Web Audio's default Q (1 dB).

#include <cmath>

#include "dsp.h"
#include "params.h"

namespace kerf::resona
{
    class Vocoder
    {
    public:
        void prepare (double rate)
        {
            rate_ = rate;
            for (int b = 0; b < kVocoderBands; ++b)
            {
                const double f = kBandLo * std::pow ((double) kBandHi / kBandLo, (double) b / (kVocoderBands - 1));
                const BiquadCoefs bp = BiquadCoefs::bandpass (f, 6.0, rate);
                carL_[b].c = carR_[b].c = mod_[b].c = bp;
                carL_[b].reset();
                carR_[b].reset();
                mod_[b].reset();
                lp_[b].reset();
            }
            lpFreq_.reset (22.0f);
            setLowpassTarget (22.0f);
            updateLowpass (1);
        }

        // D.vocLP (articulation), reached with setTargetAtTime(.., 0.05).
        void setLowpassTarget (float hz) noexcept { lpFreq_.setTarget (hz, 0.05f, rate_); }
        float lowpass() const noexcept { return lpFreq_.value(); }

        // n <= kSub. car: the synth after the character stage; mod: the gated, high-passed room.
        // Writes the vocoder's output (before vocGain) to outL / outR.
        void process (const float* carL, const float* carR, const float* mod, float* outL, float* outR, int n) noexcept
        {
            updateLowpass (n);

            for (int i = 0; i < n; ++i)
            {
                outL[i] = 0.0f;
                outR[i] = 0.0f;
            }

            for (int b = 0; b < kVocoderBands; ++b)
            {
                Biquad& m = mod_[b];
                Biquad& lp = lp_[b];
                Biquad& cl = carL_[b];
                Biquad& cr = carR_[b];

                for (int i = 0; i < n; ++i)
                {
                    const float env = lp.process (std::fabs (m.process (mod[i]))) * kVocMakeup;
                    outL[i] += cl.process (carL[i]) * env;
                    outR[i] += cr.process (carR[i]) * env;
                }
            }
        }

    private:
        void updateLowpass (int n) noexcept
        {
            const BiquadCoefs c = BiquadCoefs::lowpass (lpFreq_.advance (n), 1.0, rate_);
            for (auto& lp : lp_)
                lp.c = c;
        }

        double rate_ = 48000.0;
        Biquad carL_[kVocoderBands], carR_[kVocoderBands], mod_[kVocoderBands], lp_[kVocoderBands];
        Smoother lpFreq_;
    };
}
