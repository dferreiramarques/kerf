#pragma once

// What Resona hears: the McLeod pitch detector of capture-worklet.js and the room analysis of
// onBlock() in resona.html (level, adaptive noise floor, the room envelope, the pitch-class
// histogram, the ratio that tunes the grains to the scale), plus the 6-second history of the
// listening signal that the grains are taken from. Fixed-size buffers: nothing is allocated after
// prepare().

#include <cstdint>
#include <vector>

#include "params.h"

namespace kerf::resona
{
    struct PitchResult
    {
        float f0 = 0.0f;           // Hz; -1 = analysed but unpitched
        float clarity = 0.0f;
        float rms = 0.0f;
    };

    class PitchDetector
    {
    public:
        static constexpr int kWindow = 2048;

        // McLeod NSDF: decimate by 2, normalised autocorrelation, the first key maximum within
        // 0.85 of the best, parabolic interpolation. `buf` holds kWindow samples.
        PitchResult detect (const float* buf, double sampleRate) noexcept;

    private:
        float b_[kWindow / 2];
        float nsdf_[kWindow / 4 + 2];
        int peakLag_[kWindow / 4];
        float peakV_[kWindow / 4];
    };

    class RoomAnalysis
    {
    public:
        static constexpr int kBlock = 1024;

        void prepare (double sampleRate);
        void reset();

        // The listening signal (anaBus, mono), n samples ending at time `now` (seconds). Each
        // complete block of kBlock samples runs onBlock(); returns true when one did (its targets
        // for wetPre and modGate are then fresh).
        bool push (const float* x, int n, double now, const Params& p) noexcept;

        // ---- onBlock()'s state
        float rawLevel = 0, roomEnv = 0, noiseFloor = 0.002f, snappedClarity = 0;
        double lastPitchTime = -99.0;
        float pcHist[12] = {};
        float targetRatio = 1.0f;
        float wetPreTarget = 0.4f;          // wetPre.gain's target
        float modGateTarget = 0.0f;         // modGate.gain's target
        PitchResult last;                   // the last analysis (f0 = 0: none yet)

        // ---- the history ring (grains read it)
        const float* history() const noexcept { return ring_.data(); }
        int historyLength() const noexcept { return (int) ring_.size(); }
        int historyWrite() const noexcept { return ringWrite_; }

    private:
        void onBlock (double now, const Params& p) noexcept;

        double rate_ = 48000.0;
        PitchDetector detector_;
        float block_[kBlock] = {};
        int fill_ = 0;
        float hist_[PitchDetector::kWindow] = {};
        uint32_t frame_ = 0;
        std::vector<float> ring_;
        int ringWrite_ = 0;
    };
}
