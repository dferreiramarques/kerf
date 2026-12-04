#include "convolver.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace kerf::resona
{
    ImpulseResponse makeResonaIR (double seconds, double sampleRate, uint32_t seed)
    {
        ImpulseResponse ir;
        ir.sampleRate = sampleRate;
        const int pre = (int) std::floor (sampleRate * 0.025);
        const int len = (int) std::floor (sampleRate * seconds);
        Rng rng (seed);

        for (int ch = 0; ch < 2; ++ch)
        {
            auto& d = ch == 0 ? ir.left : ir.right;
            d.assign ((size_t) (pre + len), 0.0f);
            double y = 0.0;

            for (int i = 0; i < len; ++i)
            {
                const double t = i / sampleRate;
                const double a = 0.05 + 0.85 * std::exp (-t * 1.4);      // one-pole low-pass closing over time
                y += a * (rng.bipolar() - y);
                d[(size_t) (pre + i)] = (float) (y * std::exp (-6.9 * t / seconds));
            }
        }

        return ir;
    }

    float webAudioNormalizationScale (const ImpulseResponse& ir)
    {
        const double minPower = 0.000125;
        double power = 0.0;
        for (float v : ir.left) power += (double) v * v;
        for (float v : ir.right) power += (double) v * v;
        const size_t length = std::max (ir.left.size(), ir.right.size());
        power = std::sqrt (power / (2.0 * (double) std::max<size_t> (length, 1)));
        if (! std::isfinite (power) || power < minPower)
            power = minPower;
        double scale = 1.0 / power;
        scale *= std::pow (10.0, -58.0 * 0.05);
        scale *= 44100.0 / ir.sampleRate;
        return (float) scale;
    }

    // ------------------------------------------------------------------------------------ stage

    void PartitionedConvolver::Stage::prepare (const float* ir, int length, float scale, int blockSize)
    {
        block = blockSize;
        bins = block + 1;
        parts = std::max (1, (length + block - 1) / block);
        fft = std::make_unique<RealFft> (2 * block);

        hRe.assign ((size_t) parts * bins, 0.0f);
        hIm.assign ((size_t) parts * bins, 0.0f);
        hZero.assign ((size_t) parts, 0);
        xRe.assign ((size_t) parts * bins, 0.0f);
        xIm.assign ((size_t) parts * bins, 0.0f);
        in.assign ((size_t) 2 * block, 0.0f);
        accRe.assign ((size_t) bins, 0.0f);
        accIm.assign ((size_t) bins, 0.0f);
        time.assign ((size_t) 2 * block, 0.0f);

        // The inverse FFT is unscaled (x 2B): fold 1 / 2B into the impulse's spectra.
        const float s = scale / (float) (2 * block);

        for (int p = 0; p < parts; ++p)
        {
            std::fill (time.begin(), time.end(), 0.0f);
            bool zero = true;

            for (int i = 0; i < block; ++i)
            {
                const int k = p * block + i;
                const float v = k < length ? ir[k] * s : 0.0f;
                time[(size_t) i] = v;
                zero = zero && v == 0.0f;
            }

            hZero[(size_t) p] = zero ? 1 : 0;
            fft->forward (time.data(), hRe.data() + (size_t) p * bins, hIm.data() + (size_t) p * bins);
        }

        reset();
    }

    void PartitionedConvolver::Stage::reset() noexcept
    {
        std::fill (xRe.begin(), xRe.end(), 0.0f);
        std::fill (xIm.begin(), xIm.end(), 0.0f);
        std::fill (in.begin(), in.end(), 0.0f);
        xPos = 0;
        fill = 0;
    }

    void PartitionedConvolver::Stage::run (float* y) noexcept
    {
        float* xr = xRe.data() + (size_t) xPos * bins;
        float* xi = xIm.data() + (size_t) xPos * bins;
        fft->forward (in.data(), xr, xi);

        std::fill (accRe.begin(), accRe.end(), 0.0f);
        std::fill (accIm.begin(), accIm.end(), 0.0f);
        float* __restrict ar = accRe.data();
        float* __restrict ai = accIm.data();

        // y = sum over partitions p of X[now - p] * H[p]
        for (int p = 0; p < parts; ++p)
        {
            if (hZero[(size_t) p])
                continue;

            int slot = xPos - p;
            if (slot < 0)
                slot += parts;

            const float* __restrict a = xRe.data() + (size_t) slot * bins;
            const float* __restrict b = xIm.data() + (size_t) slot * bins;
            const float* __restrict c = hRe.data() + (size_t) p * bins;
            const float* __restrict d = hIm.data() + (size_t) p * bins;

            for (int k = 0; k < bins; ++k)
            {
                ar[k] += a[k] * c[k] - b[k] * d[k];
                ai[k] += a[k] * d[k] + b[k] * c[k];
            }
        }

        fft->inverse (ar, ai, time.data());
        std::memcpy (y, time.data() + block, sizeof (float) * (size_t) block);

        // the block just taken becomes the "previous" half
        std::memcpy (in.data(), in.data() + block, sizeof (float) * (size_t) block);
        fill = 0;
        xPos = xPos + 1 == parts ? 0 : xPos + 1;
    }

    // ---------------------------------------------------------------------------- convolver

    void PartitionedConvolver::prepare (const float* ir, int length, float scale, int headBlock, int tailBlock)
    {
        tailBlock = std::max (tailBlock, headBlock);
        const int headLen = std::min (length, tailBlock);
        head_.prepare (ir, headLen, scale, headBlock);
        hasTail_ = length > tailBlock;
        if (hasTail_)
            tail_.prepare (ir + tailBlock, length - tailBlock, scale, tailBlock);

        int r = 1;
        while (r < 2 * (headBlock + tailBlock))
            r <<= 1;
        acc_.assign ((size_t) r, 0.0f);
        accMask_ = r - 1;
        scratch_.assign ((size_t) tailBlock, 0.0f);
        t_ = 0;
    }

    void PartitionedConvolver::reset() noexcept
    {
        head_.reset();
        if (hasTail_)
            tail_.reset();
        std::fill (acc_.begin(), acc_.end(), 0.0f);
        t_ = 0;
    }

    void PartitionedConvolver::process (const float* in, float* out, int n) noexcept
    {
        const int b1 = head_.block;

        while (n > 0)
        {
            const int k = std::min (n, b1 - head_.fill);

            // take the input first (out may alias in)
            std::memcpy (head_.in.data() + b1 + head_.fill, in, sizeof (float) * (size_t) k);
            if (hasTail_)
                std::memcpy (tail_.in.data() + tail_.block + tail_.fill, in, sizeof (float) * (size_t) k);

            // output for these k inputs: what was computed for b1 samples ago
            for (int i = 0; i < k; ++i)
            {
                const int64_t idx = (int64_t) (t_ + (uint64_t) i) - b1;
                if (idx >= 0)
                {
                    float& a = acc_[(size_t) (idx & accMask_)];
                    out[i] = a;
                    a = 0.0f;
                }
                else
                {
                    out[i] = 0.0f;
                }
            }

            head_.fill += k;
            if (hasTail_)
                tail_.fill += k;
            t_ += (uint64_t) k;
            in += k;
            out += k;
            n -= k;

            if (head_.fill == b1)
            {
                // y for output times [t - b1, t)
                head_.run (scratch_.data());
                const uint64_t base = t_ - (uint64_t) b1;
                for (int i = 0; i < b1; ++i)
                    acc_[(size_t) ((base + (uint64_t) i) & (uint64_t) accMask_)] += scratch_[(size_t) i];
            }

            if (hasTail_ && tail_.fill == tail_.block)
            {
                // the tail starts tailBlock samples into the impulse: its block lands on [t, t + B2)
                tail_.run (scratch_.data());
                for (int i = 0; i < tail_.block; ++i)
                    acc_[(size_t) ((t_ + (uint64_t) i) & (uint64_t) accMask_)] += scratch_[(size_t) i];
            }
        }
    }

    void StereoConvolver::prepare (const ImpulseResponse& ir, int headBlock, int tailBlock)
    {
        const float scale = webAudioNormalizationScale (ir);
        l_.prepare (ir.left.data(), (int) ir.left.size(), scale, headBlock, tailBlock);
        r_.prepare (ir.right.data(), (int) ir.right.size(), scale, headBlock, tailBlock);
    }
}
