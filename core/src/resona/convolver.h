#pragma once

// Resona's reverb is a ConvolverNode fed with a made-up impulse (makeIR in resona.html). This is the
// same convolution, cheap enough for a Cortex-A53: overlap-save in up to three stages of growing
// block size (non-uniform partitions, after Gardner):
//
//   head  blocks of H, the impulse's samples [0, 2M)          run in the audio thread, at once
//   mid   blocks of M, the impulse's samples [2M, 2T)          a job, due one block later
//   tail  blocks of T, the impulse's samples [2T, the end)     a job, due one block later
//
// A stage of block B that starts 2B into the impulse has a whole block of slack: what it computes
// when its input block is complete is not heard until B samples later. So the mid and tail stages
// are jobs: a ConvolverWorker thread does them on another core while the audio thread goes on, and
// the audio thread collects each result one block later (doing the job itself if no worker took
// it, or waiting for the worker if it is still on it). Without a worker the audio thread does each
// job when it is posted. Either way the output is the same, to the bit.
//
// The cost per sample is about (2M / H + 2T / M + rest / T) complex multiply-adds plus the FFTs;
// the latency is H samples (the engine takes it off the pre-delay).
//
// prepare() allocates; process() does not, and never takes a lock.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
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

    class ConvolverWorker;

    class PartitionedConvolver
    {
    public:
        PartitionedConvolver() = default;
        PartitionedConvolver (const PartitionedConvolver&) = delete;
        PartitionedConvolver& operator= (const PartitionedConvolver&) = delete;

        // `ir` is copied (and multiplied by `scale`). Block sizes are powers of two and grow:
        // head < mid < tail. mid = 0 (or tail = 0) leaves that stage and the ones after it out, so
        // the stage before covers the rest of the impulse.
        void prepare (const float* ir, int length, float scale, int headBlock = 256, int midBlock = 2048, int tailBlock = 16384);

        int latency() const noexcept { return stages_[0].block; }
        int stages() const noexcept { return numStages_; }
        // Audio thread (or with no audio running). Waits for a job the worker is on.
        void reset() noexcept;

        // out may be the same buffer as in.
        void process (const float* in, float* out, int numSamples) noexcept;

        // Set before audio starts, or nullptr: jobs are then done by process() as they come.
        void setWorker (ConvolverWorker* w) noexcept { worker_ = w; }

        // The worker's side: does every job that is posted and not taken. True if it did any.
        bool runPostedJobs() noexcept;
        bool hasPostedJob() const noexcept;

    private:
        enum JobState : int { idle = 0, posted = 1, running = 2, done = 3 };

        struct Stage
        {
            int block = 0;                      // B: new samples per run; the FFT is 2B
            int offset = 0;                     // where in the impulse this stage starts
            int parts = 0;                      // P
            int bins = 0;                       // B + 1
            std::unique_ptr<RealFft> fft;
            std::vector<float> hRe, hIm;        // P spectra of the impulse, pre-scaled by 1 / 2B
            std::vector<uint8_t> hZero;         // partitions that are all zero (skipped)
            std::vector<float> xRe, xIm;        // the last P input spectra (a ring)
            int xPos = 0;
            std::vector<float> in;              // 2B: the previous block and the newest (the job's)
            std::vector<float> filling;         // B: the block being filled (jobs only)
            int fill = 0;
            std::vector<float> accRe, accIm;    // B + 1
            std::vector<float> time;            // 2B
            std::vector<float> y;               // B: the result of the last run
            uint64_t outAt = 0;                 // the output time y[0] belongs to
            std::atomic<int> state { idle };

            void prepare (const float* ir, int length, float scale, int blockSize, int startsAt);
            void reset() noexcept;
            // On the 2B samples in `in`: writes B output samples to y.
            void run() noexcept;
        };

        // A job's stage: waits for (or does) the job posted a block ago and adds its result in.
        void collect (Stage& s) noexcept;
        void addAt (uint64_t at, const float* y, int n) noexcept;

        Stage stages_[3];
        int numStages_ = 0;
        std::vector<float> acc_;                // output accumulator, indexed by output time
        uint64_t accMask_ = 0;
        uint64_t t_ = 0;                        // input samples taken so far
        ConvolverWorker* worker_ = nullptr;
    };

    // One thread that does the convolvers' jobs. start() before audio; stop() (or the destructor)
    // after it. The audio thread only wakes it (notify_one, no lock).
    class ConvolverWorker
    {
    public:
        ConvolverWorker() = default;
        ConvolverWorker (const ConvolverWorker&) = delete;
        ConvolverWorker& operator= (const ConvolverWorker&) = delete;
        ~ConvolverWorker() { stop(); }

        void start (std::vector<PartitionedConvolver*> convolvers);
        void stop();
        bool running() const noexcept { return thread_.joinable(); }
        void wake() noexcept { cv_.notify_one(); }

        // Seconds spent on jobs since the last call (any thread; for the log).
        double takeBusySeconds() noexcept;

    private:
        void loop();

        std::vector<PartitionedConvolver*> list_;
        std::thread thread_;
        std::mutex mutex_;
        std::condition_variable cv_;
        std::atomic<bool> quit_ { false };
        std::atomic<uint64_t> busyNs_ { 0 };
    };

    // Two channels: left input with the left impulse, right with the right (as Chromium does for a
    // stereo input and a stereo impulse). With `background`, a worker thread does the long stages.
    class StereoConvolver
    {
    public:
        StereoConvolver() = default;
        ~StereoConvolver() { worker_.stop(); }      // before the convolvers it works on go

        void prepare (const ImpulseResponse& ir, bool background = false, int headBlock = 256, int midBlock = 2048, int tailBlock = 16384);
        int latency() const noexcept { return l_.latency(); }
        bool background() const noexcept { return worker_.running(); }
        void reset() noexcept { l_.reset(); r_.reset(); }
        void process (const float* inL, const float* inR, float* outL, float* outR, int n) noexcept
        {
            l_.process (inL, outL, n);
            r_.process (inR, outR, n);
        }
        double takeWorkerBusySeconds() noexcept { return worker_.takeBusySeconds(); }

    private:
        PartitionedConvolver l_, r_;
        ConvolverWorker worker_;
    };
}
