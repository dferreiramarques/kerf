#pragma once

// Resona's DSP building blocks: the parts of Web Audio that resona.html uses, written so that the
// same numbers come out where Web Audio defines them exactly (biquads, setTargetAtTime, exponential
// ramps, the stereo panner, channel up-mixing) and cheaply where it does not (oscillators are
// polyBLEP instead of Chromium's wavetables).
//
// Nothing here allocates after construction or prepare(), takes a lock or calls through a pointer:
// everything is meant to run inside the audio callback of a Cortex-A53.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#define KERF_RESONA_X86 1
#endif

namespace kerf::resona
{
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kTwoPi = 6.28318530717958647692f;

    inline float mtof (float midi) noexcept { return 440.0f * std::exp2 ((midi - 69.0f) / 12.0f); }
    inline float clamp01 (float v) noexcept { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

    // Denormals cost hundreds of cycles each on most CPUs: flush them to zero while rendering.
    class ScopedFlushDenormals
    {
    public:
        ScopedFlushDenormals() noexcept
        {
#if defined(KERF_RESONA_X86)
            saved_ = _mm_getcsr();
            _mm_setcsr ((unsigned) saved_ | 0x8040u);        // FTZ | DAZ
#elif defined(__aarch64__)
            uint64_t fpcr;
            asm volatile ("mrs %0, fpcr" : "=r" (fpcr));
            saved_ = fpcr;
            asm volatile ("msr fpcr, %0" :: "r" (fpcr | (1ull << 24)));   // FZ
#endif
        }

        ~ScopedFlushDenormals()
        {
#if defined(KERF_RESONA_X86)
            _mm_setcsr ((unsigned) saved_);
#elif defined(__aarch64__)
            asm volatile ("msr fpcr, %0" :: "r" ((uint64_t) saved_));
#endif
        }

        ScopedFlushDenormals (const ScopedFlushDenormals&) = delete;
        ScopedFlushDenormals& operator= (const ScopedFlushDenormals&) = delete;

    private:
        uint64_t saved_ = 0;
    };

    // ------------------------------------------------------------------------------------ random

    // xorshift32: the web app's Math.random(), but seeded, so that renders can be repeated.
    class Rng
    {
    public:
        explicit Rng (uint32_t seed = 0x9E3779B9u) noexcept { reseed (seed); }
        void reseed (uint32_t seed) noexcept { s_ = seed != 0 ? seed : 0x9E3779B9u; }

        uint32_t nextU32() noexcept
        {
            uint32_t x = s_;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            return s_ = x;
        }

        float uniform() noexcept { return (float) (nextU32() >> 8) * (1.0f / 16777216.0f); }   // [0, 1)
        float bipolar() noexcept { return uniform() * 2.0f - 1.0f; }                            // [-1, 1)

    private:
        uint32_t s_ = 1;
    };

    // ------------------------------------------------------------------ AudioParam-like movement

    // AudioParam.setTargetAtTime(target, now, tau): an exponential approach, one step per sample.
    class Smoother
    {
    public:
        void reset (float v) noexcept { value_ = target_ = v; }

        void setTarget (float target, float tauSeconds, double sampleRate) noexcept
        {
            target_ = target;
            k_ = tauSeconds <= 0.0f ? 1.0f : (float) (1.0 - std::exp (-1.0 / (tauSeconds * sampleRate)));
        }

        float next() noexcept
        {
            value_ += (target_ - value_) * k_;
            return value_;
        }

        // Advances n samples at once (for parameters that are read once per block).
        float advance (int n) noexcept
        {
            if (k_ >= 1.0f)
                value_ = target_;
            else
                value_ = target_ + (value_ - target_) * std::pow (1.0f - k_, (float) n);
            return value_;
        }

        float value() const noexcept { return value_; }
        float target() const noexcept { return target_; }

    private:
        float value_ = 0.0f;
        float target_ = 0.0f;
        float k_ = 1.0f;
    };

    // The envelope of a web-app note: setValueAtTime(floor) at the start, exponentialRampToValueAtTime
    // up to `peak` over `attack` seconds, then down to `end` at `decay` seconds after the start.
    // Exponential ramps are geometric, so one multiplication per sample is exact.
    class ExpEnvelope
    {
    public:
        void start (float floor, float peak, float attackSec, float end, float decaySec, double rate) noexcept
        {
            const int a = std::max (1, (int) std::lround (attackSec * rate));
            const int d = std::max (a + 1, (int) std::lround (decaySec * rate));
            value_ = floor;
            mulUp_ = (float) std::pow ((double) peak / floor, 1.0 / a);
            mulDown_ = (float) std::pow ((double) end / peak, 1.0 / (d - a));
            attackLeft_ = a;
            decayLeft_ = d - a;
            peak_ = peak;
        }

        bool active() const noexcept { return attackLeft_ > 0 || decayLeft_ > 0; }

        float next() noexcept
        {
            const float v = value_;

            if (attackLeft_ > 0)
            {
                if (--attackLeft_ == 0)
                    value_ = peak_;
                else
                    value_ *= mulUp_;
            }
            else if (decayLeft_ > 0)
            {
                --decayLeft_;
                value_ *= mulDown_;
            }
            else
            {
                return 0.0f;
            }

            return v;
        }

    private:
        float value_ = 0.0f, mulUp_ = 1.0f, mulDown_ = 1.0f, peak_ = 0.0f;
        int attackLeft_ = 0, decayLeft_ = 0;
    };

    // --------------------------------------------------------------------------------- biquads

    // BiquadFilterNode, with the coefficients of the Web Audio specification. Note the spec's
    // quirk: for lowpass and highpass Q is a resonance in dB; for bandpass it is the plain Q.
    struct BiquadCoefs
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

        static BiquadCoefs lowpass (double freq, double qDb, double rate) noexcept
        {
            const double w0 = kTwoPi * std::clamp (freq, 1.0, rate * 0.5 - 1.0) / rate;
            const double alpha = std::sin (w0) / (2.0 * std::pow (10.0, qDb / 20.0));
            const double c = std::cos (w0), a0 = 1.0 + alpha;
            return { (float) ((1 - c) * 0.5 / a0), (float) ((1 - c) / a0), (float) ((1 - c) * 0.5 / a0),
                     (float) (-2 * c / a0), (float) ((1 - alpha) / a0) };
        }

        static BiquadCoefs highpass (double freq, double qDb, double rate) noexcept
        {
            const double w0 = kTwoPi * std::clamp (freq, 1.0, rate * 0.5 - 1.0) / rate;
            const double alpha = std::sin (w0) / (2.0 * std::pow (10.0, qDb / 20.0));
            const double c = std::cos (w0), a0 = 1.0 + alpha;
            return { (float) ((1 + c) * 0.5 / a0), (float) (-(1 + c) / a0), (float) ((1 + c) * 0.5 / a0),
                     (float) (-2 * c / a0), (float) ((1 - alpha) / a0) };
        }

        static BiquadCoefs bandpass (double freq, double q, double rate) noexcept
        {
            const double w0 = kTwoPi * std::clamp (freq, 1.0, rate * 0.5 - 1.0) / rate;
            const double alpha = std::sin (w0) / (2.0 * std::max (q, 1e-4));
            const double c = std::cos (w0), a0 = 1.0 + alpha;
            return { (float) (alpha / a0), 0.0f, (float) (-alpha / a0), (float) (-2 * c / a0), (float) ((1 - alpha) / a0) };
        }
    };

    // One channel, transposed direct form II.
    struct Biquad
    {
        BiquadCoefs c;
        float z1 = 0, z2 = 0;

        void reset() noexcept { z1 = z2 = 0; }

        float process (float x) noexcept
        {
            const float y = c.b0 * x + z1;
            z1 = c.b1 * x - c.a1 * y + z2;
            z2 = c.b2 * x - c.a2 * y;
            return y;
        }
    };

    // --------------------------------------------------------------------------------- panning

    // StereoPannerNode (Web Audio specification, equal power).
    struct PanGains
    {
        float l = 0.70710678f, r = 0.70710678f;

        static PanGains of (float pan) noexcept
        {
            const float x = (std::clamp (pan, -1.0f, 1.0f) + 1.0f) * 0.5f;
            return { std::cos (x * kPi * 0.5f), std::sin (x * kPi * 0.5f) };
        }
    };

    // A mono input through a StereoPannerNode.
    inline void panMono (float in, float pan, float& l, float& r) noexcept
    {
        const PanGains g = PanGains::of (pan);
        l = in * g.l;
        r = in * g.r;
    }

    // A stereo input through a StereoPannerNode: the far side is folded into the near one.
    inline void panStereo (float inL, float inR, float pan, float& l, float& r) noexcept
    {
        pan = std::clamp (pan, -1.0f, 1.0f);

        if (pan <= 0.0f)
        {
            const float x = (pan + 1.0f) * kPi * 0.5f;
            l = inL + inR * std::cos (x);
            r = inR * std::sin (x);
        }
        else
        {
            const float x = pan * kPi * 0.5f;
            l = inL * std::cos (x);
            r = inR + inL * std::sin (x);
        }
    }

    // ------------------------------------------------------------------------------ oscillators

    // A 2048-point sine table read with linear interpolation (error below -100 dB).
    class SineTable
    {
    public:
        static constexpr int kSize = 2048;

        static const SineTable& get() noexcept
        {
            static const SineTable t;
            return t;
        }

        // phase in cycles, [0, 1)
        float at (float phase) const noexcept
        {
            const float p = phase * (float) kSize;
            const int i = (int) p;
            const float f = p - (float) i;
            return t_[i] + (t_[i + 1] - t_[i]) * f;
        }

    private:
        SineTable() noexcept
        {
            for (int i = 0; i <= kSize; ++i)
                t_[i] = (float) std::sin (2.0 * 3.14159265358979323846 * i / kSize);
        }

        float t_[kSize + 1];
    };

    inline float wrap01 (float p) noexcept { return p - std::floor (p); }

    // polyBLEP: the correction that takes the aliasing step out of a naive saw or square.
    inline float polyBlep (float t, float dt) noexcept
    {
        if (t < dt)
        {
            t /= dt;
            return t + t - t * t - 1.0f;
        }
        if (t > 1.0f - dt)
        {
            t = (t - 1.0f) / dt;
            return t * t + t + t + 1.0f;
        }
        return 0.0f;
    }

    enum class Wave : uint8_t { sine, saw, square, triangle };

    // OscillatorNode with frequency in Hz. Peak amplitude 1, as Web Audio's.
    struct Osc
    {
        Wave wave = Wave::sine;
        float phase = 0.0f;
        float tri = 0.0f;          // integrator state of the triangle

        float next (float freq, double rate) noexcept { return tick (freq / (float) rate); }

        // inc: frequency / sample rate (cycles per sample)
        float tick (float inc) noexcept
        {
            const float dt = std::min (std::fabs (inc), 0.5f);
            float y;

            switch (wave)
            {
                case Wave::sine:
                    y = SineTable::get().at (phase);
                    break;
                case Wave::saw:
                    y = 2.0f * phase - 1.0f - polyBlep (phase, dt);
                    break;
                case Wave::square:
                {
                    y = phase < 0.5f ? 1.0f : -1.0f;
                    y += polyBlep (phase, dt);
                    y -= polyBlep (wrap01 (phase + 0.5f), dt);
                    break;
                }
                case Wave::triangle:
                default:
                {
                    // a leaky integral of the band-limited square, scaled to +-1
                    float sq = phase < 0.5f ? 1.0f : -1.0f;
                    sq += polyBlep (phase, dt);
                    sq -= polyBlep (wrap01 (phase + 0.5f), dt);
                    tri = 4.0f * dt * sq + (1.0f - 0.0005f) * tri;
                    y = tri;
                    break;
                }
            }

            phase += inc;
            if (phase >= 1.0f || phase < 0.0f)
                phase = wrap01 (phase);
            return y;
        }
    };

    inline float centsToRatio (float cents) noexcept { return std::exp2 (cents / 1200.0f); }

    // ------------------------------------------------------------------------------ delay lines

    // DelayNode: a power-of-two ring read at a fractional delay with linear interpolation.
    class DelayLine
    {
    public:
        void prepare (int maxSamples)
        {
            int n = 1;
            while (n < maxSamples + 4)
                n <<= 1;
            buf_.assign ((size_t) n, 0.0f);
            mask_ = n - 1;
            w_ = 0;
        }

        void clear() noexcept { std::fill (buf_.begin(), buf_.end(), 0.0f); }

        void push (float x) noexcept
        {
            buf_[(size_t) w_] = x;
            w_ = (w_ + 1) & mask_;
        }

        // Reads `delaySamples` behind the newest sample (0 = the sample just pushed).
        float read (float delaySamples) const noexcept
        {
            const float d = std::clamp (delaySamples, 0.0f, (float) (mask_ - 2));
            const int i = (int) d;
            const float f = d - (float) i;
            const float a = buf_[(size_t) ((w_ - 1 - i) & mask_)];
            const float b = buf_[(size_t) ((w_ - 2 - i) & mask_)];
            return a + (b - a) * f;
        }

        int capacity() const noexcept { return mask_ + 1; }

    private:
        std::vector<float> buf_ { 0.0f, 0.0f };
        int mask_ = 1;
        int w_ = 0;
    };

    // ------------------------------------------------------------------------------- noise

    // Paul Kellet's pink noise, as resona.html's pinkNoise() computes it.
    struct PinkNoise
    {
        float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

        float next (float white) noexcept
        {
            b0 = 0.99886f * b0 + white * 0.0555179f;
            b1 = 0.99332f * b1 + white * 0.0750759f;
            b2 = 0.96900f * b2 + white * 0.1538520f;
            b3 = 0.86650f * b3 + white * 0.3104856f;
            b4 = 0.55000f * b4 + white * 0.5329522f;
            b5 = -0.7616f * b5 - white * 0.0168980f;
            const float y = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362f) * 0.11f;
            b6 = white * 0.115926f;
            return y;
        }
    };

    // A looping one-channel buffer read at a playback rate (AudioBufferSourceNode with loop = true).
    struct LoopReader
    {
        const float* data = nullptr;
        int length = 0;
        double pos = 0.0;

        float next (double rate) noexcept
        {
            if (length <= 0)
                return 0.0f;
            const int i = (int) pos;
            const float f = (float) (pos - i);
            const int j = i + 1 < length ? i + 1 : 0;
            const float y = data[i] + (data[j] - data[i]) * f;
            pos += rate;
            if (pos >= length)
                pos -= length * std::floor (pos / length);
            return y;
        }
    };
}
