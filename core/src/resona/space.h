#pragma once

// Resona's space and output (buildGraph in resona.html):
//   wetPre -> chorus (dry 0.7 + two modulated delays at 0.5) -> chorusOut
//   chorusOut -> feedback delay (up to 2 s, a 2.6 kHz low-pass in the loop) -> delayWet
//   chorusOut + delayWet -> preReverb -> reverbDry
//                                     -> pre-delay -> convolver (makeIR) -> reverbWet
// and the master: gain -> DynamicsCompressor (-18 dB, knee 12, 3:1) -> limiter (-3 dB, 20:1).
//
// The compressors follow Chromium's DynamicsCompressorKernel where it decides the level: the same
// static curve (soft knee solved for the slope at its end) and the same automatic makeup gain
// ((1 / curve(1))^0.6). Its detector and its adaptive release are simplified to one-pole attack
// and release on the peak of both channels, with Chromium's 6 ms look-ahead.

#include <cstdint>
#include <vector>

#include "convolver.h"
#include "dsp.h"
#include "params.h"

namespace kerf::resona
{
    class Space
    {
    public:
        // reverbThread: a worker thread does the reverb's long stages (see convolver.h)
        void prepare (double rate, uint32_t seed, bool reverbThread = false);

        // applyAll()'s chorus / delay / reverb (tau 0.03, or `instant`) and applyDerived()'s delay
        // time (tau 0.15) and pre-delay (tau 0.1).
        void setParams (const Params& p, bool instant) noexcept;
        void setTimes (float delaySeconds, float predelaySeconds, bool instant) noexcept;

        // n <= kSub. in: wetPre (stereo). Writes the wet sum (before wetOut's gain).
        void process (const float* inL, const float* inR, float* outL, float* outR, int n) noexcept;

        int convolverLatency() const noexcept { return conv_.latency(); }
        double takeReverbThreadSeconds() noexcept { return conv_.takeWorkerBusySeconds(); }

    private:
        double rate_ = 48000.0;
        float invRate_ = 1.0f / 48000.0f;

        DelayLine chL_[2], chR_[2];
        float chPhase_[2] = { 0, 0 };
        Smoother chDepth_[2];

        DelayLine dlL_, dlR_;
        Biquad toneL_, toneR_;
        Smoother delayTime_, fbGain_, delayWet_;

        DelayLine preL_, preR_;
        Smoother predelay_;
        StereoConvolver conv_;
        Smoother reverbWet_, reverbDry_;

        float bufL_[64] = {}, bufR_[64] = {}, convL_[64] = {}, convR_[64] = {};
    };

    // One DynamicsCompressorNode.
    class Compressor
    {
    public:
        void prepare (double rate, float thresholdDb, float kneeDb, float ratio, float attack, float release);
        void process (float* L, float* R, int n) noexcept;

        float makeupGain() const noexcept { return makeup_; }
        float staticCurve (float x) const noexcept;        // saturate(x, k)
        float reductionDb() const noexcept { return reductionDb_; }

    private:
        float kneeCurve (float x, float k) const noexcept;
        float slopeAt (float x, float k) const noexcept;
        float kAtSlope (float desired) const noexcept;

        float linThreshold_ = 1, kneeThresholdDb_ = 0, kneeThreshold_ = 1, slope_ = 1, k_ = 1, yKneeDb_ = 0;
        float makeup_ = 1;
        float attackCoef_ = 1, releaseCoef_ = 1;
        float gain_ = 1;
        float reductionDb_ = 0;
        DelayLine lookL_, lookR_;
        int look_ = 0;
    };
}
