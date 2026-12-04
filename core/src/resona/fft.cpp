#include "fft.h"

#include <cmath>
#include <stdexcept>

namespace kerf::resona
{
    RealFft::RealFft (int n) : n_ (n), h_ (n / 2)
    {
        if (n < 4 || (n & (n - 1)) != 0)
            throw std::invalid_argument ("RealFft: size must be a power of two, 4 or more");

        int bits = 0;
        while ((1 << bits) < h_)
            ++bits;

        bitrev_.resize ((size_t) h_);
        for (int i = 0; i < h_; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b))
                    r |= 1 << (bits - 1 - b);
            bitrev_[(size_t) i] = r;
        }

        const double pi = 3.14159265358979323846;
        twRe_.resize ((size_t) std::max (1, h_ / 2));
        twIm_.resize ((size_t) std::max (1, h_ / 2));
        for (int j = 0; j < h_ / 2; ++j)
        {
            twRe_[(size_t) j] = (float) std::cos (2.0 * pi * j / h_);
            twIm_[(size_t) j] = (float) -std::sin (2.0 * pi * j / h_);
        }

        spRe_.resize ((size_t) h_ + 1);
        spIm_.resize ((size_t) h_ + 1);
        for (int k = 0; k <= h_; ++k)
        {
            spRe_[(size_t) k] = (float) std::cos (2.0 * pi * k / n_);
            spIm_[(size_t) k] = (float) -std::sin (2.0 * pi * k / n_);
        }

        wr_.resize ((size_t) h_);
        wi_.resize ((size_t) h_);
    }

    void RealFft::complexFft (float* re, float* im, bool inverse) noexcept
    {
        for (int i = 0; i < h_; ++i)
        {
            const int j = bitrev_[(size_t) i];
            if (j > i)
            {
                std::swap (re[i], re[j]);
                std::swap (im[i], im[j]);
            }
        }

        const float sign = inverse ? -1.0f : 1.0f;

        for (int len = 2; len <= h_; len <<= 1)
        {
            const int half = len >> 1;
            const int step = h_ / len;

            for (int start = 0; start < h_; start += len)
            {
                for (int k = 0; k < half; ++k)
                {
                    const float wr = twRe_[(size_t) (k * step)];
                    const float wi = sign * twIm_[(size_t) (k * step)];
                    const int a = start + k, b = a + half;
                    const float tr = re[b] * wr - im[b] * wi;
                    const float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr;
                    im[b] = im[a] - ti;
                    re[a] += tr;
                    im[a] += ti;
                }
            }
        }
    }

    void RealFft::forward (const float* in, float* re, float* im) noexcept
    {
        float* zr = wr_.data();
        float* zi = wi_.data();

        for (int k = 0; k < h_; ++k)
        {
            zr[k] = in[2 * k];
            zi[k] = in[2 * k + 1];
        }

        complexFft (zr, zi, false);

        for (int k = 0; k <= h_; ++k)
        {
            const int a = k == h_ ? 0 : k;
            const int b = k == 0 ? 0 : h_ - k;
            // E = (Z[k] + conj Z[h-k]) / 2, O = (Z[k] - conj Z[h-k]) / 2i
            const float er = 0.5f * (zr[a] + zr[b]);
            const float ei = 0.5f * (zi[a] - zi[b]);
            const float orr = 0.5f * (zi[a] + zi[b]);
            const float oi = -0.5f * (zr[a] - zr[b]);
            const float wr = spRe_[(size_t) k], wi = spIm_[(size_t) k];
            re[k] = er + wr * orr - wi * oi;
            im[k] = ei + wr * oi + wi * orr;
        }

        im[0] = 0.0f;
        im[h_] = 0.0f;
    }

    void RealFft::inverse (const float* re, const float* im, float* out) noexcept
    {
        float* zr = wr_.data();
        float* zi = wi_.data();

        for (int k = 0; k < h_; ++k)
        {
            const int b = h_ - k;
            // E = X[k] + conj X[h-k], O = (X[k] - conj X[h-k]) * conj(W^k); Z = E + i O
            const float er = re[k] + re[b];
            const float ei = im[k] - im[b];
            const float dr = re[k] - re[b];
            const float di = im[k] + im[b];
            const float wr = spRe_[(size_t) k], wi = -spIm_[(size_t) k];
            const float orr = dr * wr - di * wi;
            const float oi = dr * wi + di * wr;
            zr[k] = er - oi;
            zi[k] = ei + orr;
        }

        complexFft (zr, zi, true);

        for (int k = 0; k < h_; ++k)
        {
            out[2 * k] = zr[k];
            out[2 * k + 1] = zi[k];
        }
    }
}
