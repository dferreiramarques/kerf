#include "convolver.h"

#include <algorithm>
#include <chrono>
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

    void PartitionedConvolver::Stage::prepare (const float* ir, int length, float scale, int blockSize, int startsAt)
    {
        block = blockSize;
        offset = startsAt;
        bins = block + 1;
        parts = std::max (1, (length + block - 1) / block);
        fft = std::make_unique<RealFft> (2 * block);

        hRe.assign ((size_t) parts * bins, 0.0f);
        hIm.assign ((size_t) parts * bins, 0.0f);
        hZero.assign ((size_t) parts, 0);
        xRe.assign ((size_t) parts * bins, 0.0f);
        xIm.assign ((size_t) parts * bins, 0.0f);
        in.assign ((size_t) 2 * block, 0.0f);
        filling.assign ((size_t) block, 0.0f);
        accRe.assign ((size_t) bins, 0.0f);
        accIm.assign ((size_t) bins, 0.0f);
        time.assign ((size_t) 2 * block, 0.0f);
        y.assign ((size_t) block, 0.0f);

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
        std::fill (filling.begin(), filling.end(), 0.0f);
        xPos = 0;
        fill = 0;
        outAt = 0;
        state.store (idle, std::memory_order_relaxed);
    }

    void PartitionedConvolver::Stage::run() noexcept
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
        std::memcpy (y.data(), time.data() + block, sizeof (float) * (size_t) block);
        xPos = xPos + 1 == parts ? 0 : xPos + 1;
    }

    // ---------------------------------------------------------------------------- convolver

    void PartitionedConvolver::prepare (const float* ir, int length, float scale, int headBlock, int midBlock, int tailBlock)
    {
        // a worker must not be on this one while it is rebuilt
        for (auto& s : stages_)
            while (s.state.load (std::memory_order_acquire) == running)
                std::this_thread::yield();

        const int blocks[3] = { headBlock, midBlock, tailBlock };
        int count = 1;
        if (midBlock > headBlock)
            count = tailBlock > midBlock ? 3 : 2;

        numStages_ = 0;
        int start = 0, maxOffset = 0;
        for (int i = 0; i < count; ++i)
        {
            if (i > 0 && start >= length)
                break;
            // a stage of block B starts 2B into the impulse, so the one before ends there
            const int end = i + 1 < count ? std::min (length, 2 * blocks[i + 1]) : length;
            stages_[i].prepare (ir + start, std::max (0, end - start), scale, blocks[i], start);
            maxOffset = start;
            ++numStages_;
            start = end;
        }

        // unread output reaches back b0 samples; a job's output reaches `offset` ahead
        uint64_t r = 1;
        while (r < (uint64_t) (maxOffset + 2 * headBlock + blocks[numStages_ - 1]))
            r <<= 1;
        acc_.assign ((size_t) r, 0.0f);
        accMask_ = r - 1;
        t_ = 0;
    }

    void PartitionedConvolver::reset() noexcept
    {
        for (int i = 1; i < numStages_; ++i)
        {
            auto& s = stages_[i];
            int e = posted;
            if (! s.state.compare_exchange_strong (e, idle, std::memory_order_acq_rel))
                while (s.state.load (std::memory_order_acquire) == running)
                    std::this_thread::yield();
        }
        for (int i = 0; i < numStages_; ++i)
            stages_[i].reset();
        std::fill (acc_.begin(), acc_.end(), 0.0f);
        t_ = 0;
    }

    void PartitionedConvolver::addAt (uint64_t at, const float* y, int n) noexcept
    {
        for (int i = 0; i < n; ++i)
            acc_[(size_t) ((at + (uint64_t) i) & accMask_)] += y[i];
    }

    void PartitionedConvolver::collect (Stage& s) noexcept
    {
        int st = s.state.load (std::memory_order_acquire);
        if (st == idle)
            return;

        if (st == posted)
        {
            // no worker took it: do it here
            int e = posted;
            if (s.state.compare_exchange_strong (e, running, std::memory_order_acq_rel))
            {
                s.run();
                st = done;
            }
            else
            {
                st = e;
            }
        }

        while (st == running)
        {
            std::this_thread::yield();
            st = s.state.load (std::memory_order_acquire);
        }

        addAt (s.outAt, s.y.data(), s.block);
        s.state.store (idle, std::memory_order_relaxed);
    }

    bool PartitionedConvolver::hasPostedJob() const noexcept
    {
        for (int i = 1; i < numStages_; ++i)
            if (stages_[i].state.load (std::memory_order_relaxed) == posted)
                return true;
        return false;
    }

    bool PartitionedConvolver::runPostedJobs() noexcept
    {
        bool did = false;
        for (int i = 1; i < numStages_; ++i)
        {
            auto& s = stages_[i];
            int e = posted;
            if (s.state.compare_exchange_strong (e, running, std::memory_order_acq_rel))
            {
                s.run();
                s.state.store (done, std::memory_order_release);
                did = true;
            }
        }
        return did;
    }

    void PartitionedConvolver::process (const float* in, float* out, int n) noexcept
    {
        Stage& head = stages_[0];
        const int b0 = head.block;

        while (n > 0)
        {
            const int k = std::min (n, b0 - head.fill);

            // take the input first (out may alias in)
            std::memcpy (head.in.data() + b0 + head.fill, in, sizeof (float) * (size_t) k);
            for (int s = 1; s < numStages_; ++s)
                std::memcpy (stages_[s].filling.data() + stages_[s].fill, in, sizeof (float) * (size_t) k);

            // output for these k inputs: what was computed for b0 samples ago
            for (int i = 0; i < k; ++i)
            {
                const int64_t idx = (int64_t) (t_ + (uint64_t) i) - b0;
                if (idx >= 0)
                {
                    float& a = acc_[(size_t) ((uint64_t) idx & accMask_)];
                    out[i] = a;
                    a = 0.0f;
                }
                else
                {
                    out[i] = 0.0f;
                }
            }

            head.fill += k;
            for (int s = 1; s < numStages_; ++s)
                stages_[s].fill += k;
            t_ += (uint64_t) k;
            in += k;
            out += k;
            n -= k;

            if (head.fill == b0)
            {
                // y for output times [t - b0, t)
                head.run();
                addAt (t_ - (uint64_t) b0, head.y.data(), b0);
                std::memcpy (head.in.data(), head.in.data() + b0, sizeof (float) * (size_t) b0);
                head.fill = 0;
            }

            for (int i = 1; i < numStages_; ++i)
            {
                Stage& s = stages_[i];
                if (s.fill < s.block)
                    continue;

                // the job posted a block ago is due now: its output starts at t
                collect (s);

                const int B = s.block;
                std::memcpy (s.in.data(), s.in.data() + B, sizeof (float) * (size_t) B);
                std::memcpy (s.in.data() + B, s.filling.data(), sizeof (float) * (size_t) B);
                s.fill = 0;
                // the stage starts `offset` into the impulse: this block lands on [t - B + offset, ...)
                s.outAt = t_ + (uint64_t) s.offset - (uint64_t) B;

                if (worker_ != nullptr)
                {
                    s.state.store (posted, std::memory_order_release);
                    worker_->wake();
                }
                else
                {
                    s.run();
                    s.state.store (done, std::memory_order_relaxed);
                }
            }
        }
    }

    // ------------------------------------------------------------------------------- worker

    void ConvolverWorker::start (std::vector<PartitionedConvolver*> convolvers)
    {
        stop();
        list_ = std::move (convolvers);
        quit_.store (false);
        thread_ = std::thread ([this] { loop(); });
    }

    void ConvolverWorker::stop()
    {
        if (! thread_.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock (mutex_);
            quit_.store (true);
        }
        cv_.notify_all();
        thread_.join();
        quit_.store (false);
    }

    double ConvolverWorker::takeBusySeconds() noexcept
    {
        return (double) busyNs_.exchange (0, std::memory_order_relaxed) * 1e-9;
    }

    void ConvolverWorker::loop()
    {
        ScopedFlushDenormals ftz;
        auto anyPosted = [this] {
            for (auto* c : list_)
                if (c->hasPostedJob())
                    return true;
            return false;
        };

        while (! quit_.load())
        {
            const auto t0 = std::chrono::steady_clock::now();
            bool did = false;
            for (auto* c : list_)
                did = c->runPostedJobs() || did;

            if (did)
            {
                const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now() - t0).count();
                busyNs_.fetch_add ((uint64_t) ns, std::memory_order_relaxed);
                continue;
            }

            // the audio thread wakes us without the lock, so a wake can be missed: look again
            // every few milliseconds (a job has a whole block, 42 ms or more, to be done in)
            std::unique_lock<std::mutex> lock (mutex_);
            cv_.wait_for (lock, std::chrono::milliseconds (5), [&] { return quit_.load() || anyPosted(); });
        }
    }

    void StereoConvolver::prepare (const ImpulseResponse& ir, bool background, int headBlock, int midBlock, int tailBlock)
    {
        worker_.stop();
        l_.setWorker (nullptr);
        r_.setWorker (nullptr);

        const float scale = webAudioNormalizationScale (ir);
        l_.prepare (ir.left.data(), (int) ir.left.size(), scale, headBlock, midBlock, tailBlock);
        r_.prepare (ir.right.data(), (int) ir.right.size(), scale, headBlock, midBlock, tailBlock);

        if (background && l_.stages() > 1)
        {
            l_.setWorker (&worker_);
            r_.setWorker (&worker_);
            worker_.start ({ &l_, &r_ });
        }
    }
}
