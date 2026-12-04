#pragma once

// Resona's reverb is a ConvolverNode fed with a made-up impulse (makeIR in resona.html). This is the
// same convolution, cheap enough for a Cortex-A53: uniformly partitioned overlap-save in two
// stages, the head of the impulse in blocks of `headBlock` samples and the rest in blocks of
// `tailBlock`. The cost per sample is about (impulse length / tailBlock) complex multiply-adds, plus
// the FFTs; the latency is `headBlock` samples (the engine takes it off the pre-delay).
//
// prepare() allocates; process() does not.

#include <cstdint>
#include <memory>
#include <vector>

#include "dsp.h"
#include "fft.h"

namespace kerf::resona
{
    // resona.html's makeIR(sec): 25 ms of silence, then noise through a one-pole low-pass that
    // closes over time, with an exponential decay to -60 dB at `seconds`. Two decorrelated channels.
    struct ImpulseResponse
    {
        double sampleRate = 48000.0;
        std::vector<float> left, right;
    };

    ImpulseResponse makeResonaIR (double seconds, double sampleRate, uint32_t seed);

    // The scale Chromium's ConvolverNode applies when `normalize` is true (the default, and what
    // resona.html uses): 1 / RMS of the impulse, times -58 dB, times 44100 / sample rate.
    float webAudioNormalizationScale (const ImpulseResponse& ir);

    class PartitionedConvolver
    {
    public:
        // `ir` is copied (and multiplied by `scale`). Block sizes are powers of two, tail >= head.
        void prepare (const float* ir, int length, float scale, int headBlock = 256, int tailBlock = 2048);

        int latency() const noexcept { return head_.block; }
        void reset() noexcept;

        // out may be the same buffer as in.
        void process (const float* in, float* out, int numSamples) noexcept;

    private:
        struct Stage
        {
            int block = 0;                      // B: new samples per run; the FFT is 2B
            int parts = 0;                      // P
            int bins = 0;                       // B + 1
            std::unique_ptr<RealFft> fft;
            std::vector<float> hRe, hIm;        // P spectra of the impulse, pre-scaled by 1 / 2B
            std::vector<uint8_t> hZero;         // partitions that are all zero (skipped)
            std::vector<float> xRe, xIm;        // the last P input spectra (a ring)
            int xPos = 0;
            std::vector<float> in;              // 2B: the previous block and the one being filled
            int fill = 0;
            std::vector<float> accRe, accIm;    // B + 1
            std::vector<float> time;            // 2B

            void prepare (const float* ir, int length, float scale, int blockSize);
            void reset() noexcept;
            // Runs on a full input block; writes B output samples to y.
            void run (float* y) noexcept;
        };

        Stage head_, tail_;
        bool hasTail_ = false;
        std::vector<float> acc_;                // output accumulator, indexed by output time
        int accMask_ = 0;
        uint64_t t_ = 0;                        // input samples taken so far
        std::vector<float> scratch_;
    };

    // Two channels: left input with the left impulse, right with the right (as Chromium does for a
    // stereo input and a stereo impulse).
    class StereoConvolver
    {
    public:
        void prepare (const ImpulseResponse& ir, int headBlock = 256, int tailBlock = 2048);
        int latency() const noexcept { return l_.latency(); }
        void reset() noexcept { l_.reset(); r_.reset(); }
        void process (const float* inL, const float* inR, float* outL, float* outR, int n) noexcept
        {
            l_.process (inL, outL, n);
            r_.process (inR, outR, n);
        }

    private:
        PartitionedConvolver l_, r_;
    };
}
