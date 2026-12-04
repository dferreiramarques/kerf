#include "space.h"

#include <algorithm>
#include <cmath>

namespace kerf::resona
{
    namespace
    {
        float toDb (float x) noexcept { return x > 0.0f ? 20.0f * std::log10 (x) : -1000.0f; }
        float fromDb (float db) noexcept { return std::pow (10.0f, db / 20.0f); }
    }

    // --------------------------------------------------------------------------------- space

    void Space::prepare (double rate, uint32_t seed, bool reverbThread)
    {
        rate_ = rate;
        invRate_ = (float) (1.0 / rate);

        for (int i = 0; i < 2; ++i)
        {
            chL_[i].prepare ((int) (0.1 * rate));
            chR_[i].prepare ((int) (0.1 * rate));
            chPhase_[i] = 0.0f;
        }
        chDepth_[0].reset (0.0035f);
        chDepth_[1].reset (0.0028f);

        dlL_.prepare ((int) (2.0 * rate) + 8);
        dlR_.prepare ((int) (2.0 * rate) + 8);
        toneL_.c = toneR_.c = BiquadCoefs::lowpass (2600.0, 1.0, rate);
        toneL_.reset();
        toneR_.reset();
        delayTime_.reset (0.5f);
        fbGain_.reset (0.4f);
        delayWet_.reset (1.0f);

        preL_.prepare ((int) (0.5 * rate) + 8);
        preR_.prepare ((int) (0.5 * rate) + 8);
        predelay_.reset (0.07f);
        conv_.prepare (makeResonaIR (kReverbSeconds, rate, seed), reverbThread);
        reverbWet_.reset (1.0f);
        reverbDry_.reset (1.0f);
    }

    void Space::setParams (const Params& p, bool instant) noexcept
    {
        const float tau = instant ? 0.001f : 0.03f;
        chDepth_[0].setTarget (0.0035f * (0.2f + p.chorus * 1.8f), tau, rate_);
        chDepth_[1].setTarget (0.0028f * (0.2f + p.chorus * 1.8f), tau, rate_);
        fbGain_.setTarget (0.2f + 0.55f * p.delay, tau, rate_);
        delayWet_.setTarget (p.delay, tau, rate_);
        reverbWet_.setTarget (p.reverb * 1.4f, tau, rate_);
        reverbDry_.setTarget (1.0f - p.reverb * 0.5f, tau, rate_);
    }

    void Space::setTimes (float delaySeconds, float predelaySeconds, bool instant) noexcept
    {
        delayTime_.setTarget (delaySeconds, instant ? 0.001f : 0.15f, rate_);
        predelay_.setTarget (predelaySeconds, instant ? 0.001f : 0.1f, rate_);
    }

    void Space::process (const float* inL, const float* inR, float* outL, float* outR, int n) noexcept
    {
        const auto& sine = SineTable::get();
        const float d0 = chDepth_[0].advance (n), d1 = chDepth_[1].advance (n);
        const float dt = delayTime_.advance (n), fb = fbGain_.advance (n), dw = delayWet_.advance (n);
        const float dsamp = std::max (1.0f, dt * (float) rate_);
        // the convolver is late by its latency: take that off the pre-delay
        const float pre = std::max (0.0f, predelay_.advance (n) * (float) rate_ - (float) conv_.latency());
        const float rw = reverbWet_.advance (n), rd = reverbDry_.advance (n);
        const float sr = (float) rate_;

        for (int i = 0; i < n; ++i)
        {
            // chorus: OscillatorNode LFOs at 0.55 and 0.37 Hz on the delay times
            const float t0 = (0.022f + d0 * sine.at (chPhase_[0])) * sr;
            const float t1 = (0.017f + d1 * sine.at (chPhase_[1])) * sr;
            chPhase_[0] = wrap01 (chPhase_[0] + 0.55f * invRate_);
            chPhase_[1] = wrap01 (chPhase_[1] + 0.37f * invRate_);
            chL_[0].push (inL[i]); chR_[0].push (inR[i]);
            chL_[1].push (inL[i]); chR_[1].push (inR[i]);
            const float cl = 0.7f * inL[i] + 0.5f * (chL_[0].read (t0) + chL_[1].read (t1));
            const float cr = 0.7f * inR[i] + 0.5f * (chR_[0].read (t0) + chR_[1].read (t1));

            // feedback delay: y = x[n - d]; x = chorus + fb * tone(y)
            const float yl = dlL_.read (dsamp - 1.0f), yr = dlR_.read (dsamp - 1.0f);
            dlL_.push (cl + fb * toneL_.process (yl));
            dlR_.push (cr + fb * toneR_.process (yr));

            const float prl = cl + yl * dw, prr = cr + yr * dw;      // preReverb
            preL_.push (prl);
            preR_.push (prr);
            bufL_[i] = preL_.read (pre);
            bufR_[i] = preR_.read (pre);
            outL[i] = prl * rd;
            outR[i] = prr * rd;
        }

        conv_.process (bufL_, bufR_, convL_, convR_, n);
        for (int i = 0; i < n; ++i)
        {
            outL[i] += convL_[i] * rw;
            outR[i] += convR_[i] * rw;
        }
    }

    // ---------------------------------------------------------------------------- compressor

    float Compressor::kneeCurve (float x, float k) const noexcept
    {
        if (x < linThreshold_)
            return x;
        return linThreshold_ + (1.0f - std::exp (-k * (x - linThreshold_))) / k;
    }

    float Compressor::slopeAt (float x, float k) const noexcept
    {
        if (x < linThreshold_)
            return 1.0f;
        const float x2 = x * 1.001f;
        const float xDb = toDb (x), x2Db = toDb (x2);
        const float yDb = toDb (kneeCurve (x, k)), y2Db = toDb (kneeCurve (x2, k));
        return (y2Db - yDb) / (x2Db - xDb);
    }

    float Compressor::kAtSlope (float desired) const noexcept
    {
        const float x = kneeThreshold_;
        float minK = 0.1f, maxK = 10000.0f, k = 5.0f;
        for (int i = 0; i < 15; ++i)
        {
            const float s = slopeAt (x, k);
            if (s < desired)
                maxK = k;
            else
                minK = k;
            k = std::sqrt (minK * maxK);
        }
        return k;
    }

    float Compressor::staticCurve (float x) const noexcept
    {
        if (x < linThreshold_)
            return x;
        if (x < kneeThreshold_)
            return kneeCurve (x, k_);
        return fromDb (yKneeDb_ + slope_ * (toDb (x) - kneeThresholdDb_));
    }

    void Compressor::prepare (double rate, float thresholdDb, float kneeDb, float ratio, float attack, float release)
    {
        linThreshold_ = fromDb (thresholdDb);
        slope_ = 1.0f / ratio;
        kneeThresholdDb_ = thresholdDb + kneeDb;
        kneeThreshold_ = fromDb (kneeThresholdDb_);
        k_ = kAtSlope (slope_);
        yKneeDb_ = toDb (kneeCurve (kneeThreshold_, k_));
        makeup_ = std::pow (1.0f / staticCurve (1.0f), 0.6f);
        attackCoef_ = (float) (1.0 - std::exp (-1.0 / (std::max (attack, 0.0005f) * rate)));
        releaseCoef_ = (float) (1.0 - std::exp (-1.0 / (std::max (release, 0.001f) * rate)));
        gain_ = 1.0f;
        look_ = (int) std::lround (0.006 * rate);
        lookL_.prepare (look_ + 4);
        lookR_.prepare (look_ + 4);
    }

    void Compressor::process (float* L, float* R, int n) noexcept
    {
        float most = 1.0f;
        for (int i = 0; i < n; ++i)
        {
            const float peak = std::max (std::fabs (L[i]), std::fabs (R[i]));
            const float want = peak > 0.0001f ? staticCurve (peak) / peak : 1.0f;
            gain_ += (want - gain_) * (want < gain_ ? attackCoef_ : releaseCoef_);
            most = std::min (most, gain_);
            lookL_.push (L[i]);
            lookR_.push (R[i]);
            const float g = gain_ * makeup_;
            L[i] = lookL_.read ((float) look_) * g;
            R[i] = lookR_.read ((float) look_) * g;
        }
        reductionDb_ = -toDb (most);
    }
}
