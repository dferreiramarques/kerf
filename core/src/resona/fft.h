#pragma once

// A real FFT for the convolver: size N (a power of two, 4 or more), done as a complex FFT of N/2
// points plus a split step. Tables are built in the constructor; transforms do not allocate.
//
// Spectrum layout: N/2 + 1 complex bins, as separate re[] and im[] arrays (im[0] = im[N/2] = 0).
// inverse() is unscaled: inverse(forward(x)) = N * x.

#include <vector>

namespace kerf::resona
{
    class RealFft
    {
    public:
        explicit RealFft (int n);

        int size() const noexcept { return n_; }
        int bins() const noexcept { return n_ / 2 + 1; }

        // in: n samples. re, im: bins() values each.
        void forward (const float* in, float* re, float* im) noexcept;
        // re, im: bins() values each (left untouched). out: n samples.
        void inverse (const float* re, const float* im, float* out) noexcept;

    private:
        void complexFft (float* re, float* im, bool inverse) noexcept;

        int n_, h_;                                 // h_ = n_ / 2, the size of the complex FFT
        std::vector<int> bitrev_;
        std::vector<float> twRe_, twIm_;            // h_/2 twiddles of the complex FFT
        std::vector<float> spRe_, spIm_;            // h_ twiddles of the split step
        std::vector<float> wr_, wi_;                // work arrays (h_ each)
    };
}
