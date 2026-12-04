#pragma once

// A single-producer, single-consumer ring of mono samples: the UI thread writes what it read from
// the input (InputHub), the audio thread reads it in its callback. Lock-free and allocation-free
// after construction. When the reader is starved it gets what there is (the rest is silence); when
// the writer is ahead by more than the ring holds, the oldest samples are not overwritten: the new
// ones are dropped and counted.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <vector>

namespace kerf::resona::app
{
    class SampleFifo
    {
    public:
        explicit SampleFifo (int capacity = 16384) : buf_ ((size_t) capacity + 1) {}

        // ---- writer (UI thread)
        int write (const float* x, int n) noexcept
        {
            const size_t size = buf_.size();
            const size_t w = w_.load (std::memory_order_relaxed), r = r_.load (std::memory_order_acquire);
            const size_t space = (r + size - w - 1) % size;
            const int k = (int) std::min<size_t> ((size_t) n, space);
            size_t pos = w;
            for (int i = 0; i < k; ++i)
            {
                buf_[pos] = x[i];
                pos = pos + 1 == size ? 0 : pos + 1;
            }
            w_.store (pos, std::memory_order_release);
            if (k < n)
                dropped_.fetch_add ((uint64_t) (n - k), std::memory_order_relaxed);
            return k;
        }

        // ---- reader (audio thread): fills `out` with what there is, zero after that. Returns the count.
        int read (float* out, int n) noexcept
        {
            const size_t size = buf_.size();
            const size_t r = r_.load (std::memory_order_relaxed), w = w_.load (std::memory_order_acquire);
            const size_t have = (w + size - r) % size;
            const int k = (int) std::min<size_t> ((size_t) n, have);
            size_t pos = r;
            for (int i = 0; i < k; ++i)
            {
                out[i] = buf_[pos];
                pos = pos + 1 == size ? 0 : pos + 1;
            }
            for (int i = k; i < n; ++i)
                out[i] = 0.0f;
            r_.store (pos, std::memory_order_release);
            if (k < n)
                starved_.fetch_add ((uint64_t) (n - k), std::memory_order_relaxed);
            return k;
        }

        // As read(), but waits (gives silence) until `prefill` samples are there, and waits again
        // after running dry: the UI thread writes once a frame, so the reader keeps a cushion.
        int readPrimed (float* out, int n, int prefill) noexcept
        {
            if (! primed_)
            {
                if (available() < prefill)
                {
                    for (int i = 0; i < n; ++i)
                        out[i] = 0.0f;
                    return 0;
                }
                primed_ = true;
            }
            const int k = read (out, n);
            if (k < n)
                primed_ = false;
            return k;
        }

        // ---- either side
        int available() const noexcept
        {
            const size_t size = buf_.size();
            return (int) ((w_.load (std::memory_order_acquire) + size - r_.load (std::memory_order_acquire)) % size);
        }
        int capacity() const noexcept { return (int) buf_.size() - 1; }
        uint64_t dropped() const noexcept { return dropped_.load (std::memory_order_relaxed); }
        uint64_t starved() const noexcept { return starved_.load (std::memory_order_relaxed); }

    private:
        std::vector<float> buf_;
        std::atomic<size_t> w_ { 0 }, r_ { 0 };
        std::atomic<uint64_t> dropped_ { 0 }, starved_ { 0 };
        bool primed_ = false;           // the reader's
    };
}
