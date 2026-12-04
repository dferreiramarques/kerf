#include "pitch.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "dsp.h"
#include "harmony.h"

namespace kerf::resona
{
    PitchResult PitchDetector::detect (const float* buf, double sr) noexcept
    {
        const int N = kWindow;
        double sq = 0.0;
        for (int i = 0; i < N; ++i)
            sq += (double) buf[i] * buf[i];
        const float rms = (float) std::sqrt (sq / N);
        if (rms < 0.003f)
            return { -1.0f, 0.0f, rms };

        const int D = 2, n = N / D;
        for (int i = 0; i < n; ++i)
            b_[i] = 0.5f * (buf[i * D] + buf[i * D + 1]);
        const double sr2 = sr / D;
        const int minLag = std::max (2, (int) std::floor (sr2 / 1200.0));
        const int maxLag = std::min (n >> 1, (int) std::ceil (sr2 / 60.0));

        double m = 0.0;
        for (int i = 0; i < n; ++i)
            m += 2.0 * b_[i] * b_[i];
        if (m <= 0.0)
            return { -1.0f, 0.0f, rms };

        for (int lag = 0; lag <= maxLag + 1; ++lag)
        {
            if (lag > 0)
                m -= (double) b_[lag - 1] * b_[lag - 1] + (double) b_[n - lag] * b_[n - lag];
            double acf = 0.0;
            for (int j = 0; j < n - lag; ++j)
                acf += (double) b_[j] * b_[j + lag];
            nsdf_[lag] = m > 0.0 ? (float) (2.0 * acf / m) : 0.0f;
        }

        // key maxima: one per positive lobe after the first zero crossing
        int peaks = 0;
        int lag = 1;
        while (lag <= maxLag && nsdf_[lag] > 0.0f)
            ++lag;
        bool inLobe = false;
        int lobeLag = -1;
        float lobeV = -1.0f, best = -1.0f;
        for (; lag <= maxLag; ++lag)
        {
            const float v = nsdf_[lag];
            if (v > 0.0f)
            {
                if (! inLobe)
                {
                    inLobe = true;
                    lobeV = -1.0f;
                }
                if (v > lobeV && lag >= minLag)
                {
                    lobeV = v;
                    lobeLag = lag;
                }
            }
            else if (inLobe)
            {
                inLobe = false;
                if (lobeV > 0.0f)
                {
                    peakLag_[peaks] = lobeLag;
                    peakV_[peaks++] = lobeV;
                    best = std::max (best, lobeV);
                }
            }
        }
        if (inLobe && lobeV > 0.0f)
        {
            peakLag_[peaks] = lobeLag;
            peakV_[peaks++] = lobeV;
            best = std::max (best, lobeV);
        }
        if (peaks == 0)
            return { -1.0f, 0.0f, rms };

        int pick = peakLag_[0];
        for (int i = 0; i < peaks; ++i)
            if (peakV_[i] >= 0.85f * best)
            {
                pick = peakLag_[i];
                break;
            }

        const float a = nsdf_[pick - 1], c = nsdf_[pick], d = nsdf_[pick + 1];
        const float den = a - 2.0f * c + d;
        const float shift = den != 0.0f ? 0.5f * (a - d) / den : 0.0f;
        return { (float) (sr2 / (pick + shift)), c, rms };
    }

    // --------------------------------------------------------------------------------- room

    void RoomAnalysis::prepare (double sampleRate)
    {
        rate_ = sampleRate;
        ring_.assign ((size_t) std::ceil (sampleRate * 6.0), 0.0f);
        reset();
    }

    void RoomAnalysis::reset()
    {
        rawLevel = roomEnv = snappedClarity = 0.0f;
        noiseFloor = 0.002f;
        lastPitchTime = -99.0;
        std::fill (std::begin (pcHist), std::end (pcHist), 0.0f);
        targetRatio = 1.0f;
        wetPreTarget = 0.4f;
        modGateTarget = 0.0f;
        last = {};
        fill_ = 0;
        frame_ = 0;
        std::fill (std::begin (hist_), std::end (hist_), 0.0f);
        std::fill (ring_.begin(), ring_.end(), 0.0f);
        ringWrite_ = 0;
    }

    bool RoomAnalysis::push (const float* x, int n, double now, const Params& p) noexcept
    {
        bool analysed = false;
        const int len = (int) ring_.size();

        for (int i = 0; i < n; ++i)
        {
            ring_[(size_t) ringWrite_] = x[i];
            ringWrite_ = ringWrite_ + 1 == len ? 0 : ringWrite_ + 1;

            block_[fill_++] = x[i];
            if (fill_ == kBlock)
            {
                fill_ = 0;
                onBlock (now - (double) (n - 1 - i) / rate_, p);
                analysed = true;
            }
        }

        return analysed;
    }

    void RoomAnalysis::onBlock (double t, const Params& p) noexcept
    {
        // the worklet: slide the 2048-sample window, analyse one block in three
        std::memmove (hist_, hist_ + kBlock, sizeof (float) * (PitchDetector::kWindow - kBlock));
        std::memcpy (hist_ + PitchDetector::kWindow - kBlock, block_, sizeof (float) * kBlock);
        PitchResult res;
        if ((frame_++ % 3) == 0)
            res = detector_.detect (hist_, rate_);
        double sq = 0.0;
        for (float v : block_)
            sq += (double) v * v;
        res.rms = (float) std::sqrt (sq / kBlock);
        last = res;

        const float rms = res.rms;
        const double dt = (double) kBlock / rate_;

        rawLevel = rawLevel * 0.7f + rms * 0.3f;
        // adaptive noise floor: follows quiet moments quickly, rises slowly with steady hum
        noiseFloor += (rms - noiseFloor) * (rms < noiseFloor ? 0.2f : 0.0004f);
        noiseFloor = std::max (noiseFloor, 0.0005f);
        const float sig = std::max (0.0f, rms - noiseFloor * 1.5f);
        roomEnv += (sig - roomEnv) * (sig > roomEnv ? 0.25f : 0.03f);
        const float lvl = std::min (1.0f, roomEnv * 12.0f);

        wetPreTarget = (1.0f - p.envsens * 0.7f) * 0.5f + p.envsens * lvl * 0.6f;
        modGateTarget = std::min (1.0f, roomEnv * 60.0f);

        const float decay = (float) std::exp (-dt / 6.0);
        for (float& h : pcHist)
            h *= decay;

        if (res.f0 == 0.0f)
            return;                                                 // block not analysed

        if (res.f0 > 60.0f && res.f0 < 1200.0f && res.clarity > 0.8f && rms > 0.004f)
        {
            const double midi = 69.0 + 12.0 * std::log2 (res.f0 / 440.0);
            const int pc = (((int) std::lround (midi) % 12) + 12) % 12;
            pcHist[pc] += res.clarity * std::min (1.0f, rms * 20.0f);
            snappedClarity = res.clarity;
            lastPitchTime = t;
            targetRatio = mtof ((float) snapToScale (p.scale, p.root, midi)) / res.f0;
        }
        else
        {
            snappedClarity *= 0.85f;
            targetRatio = targetRatio * 0.9f + 0.1f;
        }
    }
}
