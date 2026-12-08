#include "resona_engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace kerf::resona
{
    namespace
    {
        constexpr double kLifePeriod = 0.25;        // lifeStep's setTimeout
        constexpr double kGrainPeriod = 0.04;       // scheduler's setTimeout
        constexpr double kFramePeriod = 1.0 / 60.0; // applyDerived runs every animation frame

        bool sameHarmony (const Params& a, const Params& b) noexcept
        {
            return a.scale == b.scale && a.root == b.root && a.voicing == b.voicing && a.chordFixed == b.chordFixed;
        }

        bool sameArp (const Params& a, const Params& b) noexcept
        {
            return a.arpDeg == b.arpDeg && a.arpOct == b.arpOct;
        }

        // A StereoPannerNode with a constant pan over a block, applied to n samples.
        void panInto (float* dstL, float* dstR, const float* l, const float* r, bool stereo, float pan, float gain, int n) noexcept
        {
            pan = std::clamp (pan, -1.0f, 1.0f);
            if (! stereo)
            {
                const PanGains g = PanGains::of (pan);
                for (int i = 0; i < n; ++i)
                {
                    dstL[i] += l[i] * gain * g.l;
                    dstR[i] += l[i] * gain * g.r;
                }
                return;
            }
            if (pan <= 0.0f)
            {
                const float x = (pan + 1.0f) * kPi * 0.5f, c = std::cos (x), s = std::sin (x);
                for (int i = 0; i < n; ++i)
                {
                    dstL[i] += (l[i] + r[i] * c) * gain;
                    dstR[i] += r[i] * s * gain;
                }
            }
            else
            {
                const float x = pan * kPi * 0.5f, c = std::cos (x), s = std::sin (x);
                for (int i = 0; i < n; ++i)
                {
                    dstL[i] += l[i] * c * gain;
                    dstR[i] += (r[i] + l[i] * s) * gain;
                }
            }
        }
    }

    void ResonaEngine::prepare (double sampleRate, uint32_t seed, const EngineState& initial, bool reverbThread)
    {
        rate_ = sampleRate;
        invRate_ = (float) (1.0 / sampleRate);
        samples_ = 0;
        rng_.reseed (seed);
        st_ = initial;

        tables_.prepare (rate_, seed * 7u + 1u);
        for (auto& e : eng_)
            e.prepare (rate_, &tables_);
        notes_.prepare (rate_, &tables_);
        vocoder_.prepare (rate_);
        character_.prepare (rate_, rng_);
        room_.prepare (rate_);
        grains_.prepare (rate_);
        seed_.prepare (rate_, seed * 13u + 2u);
        seed_.setScale (st_.p.scale, st_.p.root);
        space_.prepare (rate_, seed * 31u + 3u, reverbThread);
        comp_.prepare (rate_, -18.0f, 12.0f, 3.0f, 0.03f, 0.5f);
        limiter_.prepare (rate_, -3.0f, 0.0f, 20.0f, 0.002f, 0.15f);
        modHp_.c = BiquadCoefs::highpass (120.0, 1.0, rate_);
        modHp_.reset();

        // startEngine(): the engines, the first chord, every parameter at once
        eng_[0].setType (st_.p.engA, rng_);
        eng_[1].setType (st_.p.engB, rng_);
        chord_.apply (st_.p, 0);
        applyChord (0.02f);
        chordStart_ = 0.0;
        nextChordAt_ = chordTimeAfter (0.0);
        nextLife_ = nextGrainTick_ = nextGrain_ = nextDerived_ = 0.0;

        wetPre_.reset (0.4f);
        modGate_.reset (0.0f);
        send_.reset (st_.d.send);
        panA_.reset (st_.d.panA);
        panB_.reset (st_.d.panB);
        applyAll (true);
        applyDerived (true);

        beat_[0] = { 0.0, -1.0, 0, 1 };
        beat_[1] = { 0.0, -1.0, 3, -1 };
        beat_[1].idx = std::min (beat_[1].idx, chord_.arpCount - 1);
        curRatio_ = 1.0f;
        beatsCount_[0] = beatsCount_[1] = notesCount_[0] = notesCount_[1] = 0;
        chordsCount_ = 0;
        std::fill (std::begin (qIn_), std::end (qIn_), 0.0f);
        std::fill (std::begin (qL_), std::end (qL_), 0.0f);
        std::fill (std::begin (qR_), std::end (qR_), 0.0f);
        qPos_ = 0;
    }

    // ------------------------------------------------------------------------ parameters

    void ResonaEngine::applyAll (bool instant) noexcept
    {
        const Params& p = st_.p;
        const float tau = instant ? 0.001f : 0.03f;
        const float w = p.drywet;
        dry_.setTarget (std::cos (w * kPi * 0.5f), tau, rate_);
        wet_.setTarget (std::sin (w * kPi * 0.5f) * kWetMakeup, tau, rate_);
        master_.setTarget (std::pow (p.volume, 1.6f) * 1.1f, tau, rate_);
        gA_.setTarget (p.lvlA * p.lvlA * 1.3f, tau, rate_);
        gB_.setTarget (p.lvlB * p.lvlB * 1.3f, tau, rate_);
        arpBus_.setTarget (p.arpOn ? p.arpVol * 0.6f : 0.0f, tau, rate_);
        padGain_.setTarget (p.drone * (1.0f - p.react), tau, rate_);
        vocGain_.setTarget (p.drone * p.react, tau, rate_);
        texture_.setTarget (p.texture * 1.2f, tau, rate_);
        eng_[0].setBrightness (p.brightA, p.move);
        eng_[1].setBrightness (p.brightB, p.move);
        space_.setParams (p, instant);

        // applyInput(): 0 .. x4 (+12 dB), centre = 0 dB; pan +-0.9. Off: nothing comes in.
        inGain_.setTarget (p.inOn ? std::pow (p.inGy * 2.0f, 2.0f) * st_.inputTrim : 0.0f, instant ? 0.001f : 0.03f, rate_);
        inPan_.setTarget ((p.inGx * 2.0f - 1.0f) * 0.9f, instant ? 0.001f : 0.03f, rate_);

        if (instant)
        {
            for (Smoother* s : { &dry_, &wet_, &master_, &gA_, &gB_, &arpBus_, &padGain_, &vocGain_, &texture_, &inGain_, &inPan_ })
                s->reset (s->target());
        }
    }

    void ResonaEngine::applyDerived (bool instant) noexcept
    {
        const Derived& d = st_.d;
        space_.setTimes (d.delay, d.predelay, instant);
        panA_.setTarget (d.panA, 0.05f, rate_);
        panB_.setTarget (d.panB, 0.05f, rate_);
        send_.setTarget (d.send, 0.05f, rate_);
        vocoder_.setLowpassTarget (d.vocLP);
        character_.setMix (d.charPcm, d.charFm, d.charGrain, d.charNoise, d.derivaM, (double) samples_ / rate_);
    }

    void ResonaEngine::applyChord (float glide) noexcept
    {
        for (auto& e : eng_)
            e.setChord (chord_.notes, chord_.noteCount, chord_.root, glide);
        character_.setPitch (chord_.notes, chord_.noteCount, chord_.root, glide);
        for (auto& b : beat_)
            b.idx = std::min (b.idx, std::max (0, chord_.arpCount - 1));
    }

    void ResonaEngine::setEngine (int which, EngineType type) noexcept
    {
        notes_.silence (which);                     // eng.dispose() cuts its notes
        eng_[which].setType (type, rng_);
        eng_[which].setChord (chord_.notes, chord_.noteCount, chord_.root, 0.02f);
        eng_[which].setBrightness (which == 0 ? st_.p.brightA : st_.p.brightB, st_.p.move);
    }

    void ResonaEngine::takeState (bool) noexcept
    {
        EngineState ns;
        if (! mailbox_.read (ns))
            return;

        const double now = (double) samples_ / rate_;
        const EngineState old = st_;
        st_ = ns;

        if (ns.p.engA != old.p.engA)
            setEngine (0, ns.p.engA);
        if (ns.p.engB != old.p.engB)
            setEngine (1, ns.p.engB);

        if (! sameHarmony (ns.p, old.p))
        {
            if (ns.p.scale != old.p.scale)
                chord_.degree = 0;
            chord_.apply (ns.p, chord_.degree);
            applyChord (0.6f);
            chordStart_ = now;
            nextChordAt_ = chordTimeAfter (now);
            seed_.setScale (ns.p.scale, ns.p.root);
            ++chordsCount_;
        }
        else if (! sameArp (ns.p, old.p))
        {
            chord_.apply (ns.p, chord_.degree);     // buildArp() (and a fixed chord's notes)
            applyChord (0.6f);
        }
        if (ns.p.bpm != old.p.bpm || ns.p.chordBars != old.p.chordBars)
            nextChordAt_ = chordTimeAfter (now);

        applyAll (false);
    }

    // ------------------------------------------------------------------------------ timers

    double ResonaEngine::chordTimeAfter (double now) noexcept
    {
        const Params& p = st_.p;
        if (p.bpm <= 0)
            return now + chordPeriod (p.speed, rng_);
        const double bar = 240.0 / p.bpm;
        double t = std::floor (now / bar + 1e-6) * bar + bar * std::max (1, p.chordBars);
        if (t <= now + 0.01)
            t += bar;
        return t;
    }

    void ResonaEngine::lifeStep (double now) noexcept
    {
        const Params& p = st_.p;
        if (p.chordFixed)
            return;                                 // the chord stays where it is put

        // the room insists on a note outside the current chord -> move sooner
        if (p.snap > 0.3f && now - chordStart_ > 3.0 && now - room_.lastPitchTime < 1.0)
        {
            int pc = 0;
            for (int i = 1; i < 12; ++i)
                if (room_.pcHist[i] > room_.pcHist[pc])
                    pc = i;
            const auto pcs = chordPcs (p.scale, p.root, chord_.degree);
            if (room_.pcHist[pc] > 3.0f && pc != pcs[0] && pc != pcs[1] && pc != pcs[2])
            {
                if (p.bpm <= 0)
                    nextChordAt_ = now;
                else                                // on the next bar line
                    nextChordAt_ = std::min (nextChordAt_, std::ceil (now / (240.0 / p.bpm)) * (240.0 / p.bpm));
            }
        }

        if (now >= nextChordAt_)
        {
            const int deg = chooseDegree (p.scale, p.root, chord_.degree, room_.pcHist, p.snap, rng_);
            chord_.apply (p, deg);
            applyChord (0.9f);
            chordStart_ = now;
            nextChordAt_ = chordTimeAfter (now);
            ++chordsCount_;
        }
    }

    void ResonaEngine::fireBeat (int which, Beat& b, double when, double now) noexcept
    {
        const int n = chord_.arpCount;
        if (n <= 0)
            return;

        switch (st_.p.arpPat)
        {
            case ArpPattern::up: b.idx = (b.idx + 1) % n; break;
            case ArpPattern::down: b.idx = (b.idx - 1 + n) % n; break;
            case ArpPattern::random: b.idx = n > 1 ? (b.idx + 1 + (int) (rng_.uniform() * (float) (n - 1))) % n : 0; break;
            case ArpPattern::updown:
            default:
                b.idx += b.dir;
                if (b.idx >= n - 1) { b.idx = n - 1; b.dir = -1; }
                else if (b.idx <= 0) { b.idx = 0; b.dir = 1; }
                break;
        }

        if (! st_.p.arpOn)
            return;                                         // arpeggio off: no notes, no pulses

        ++beatsCount_[which];
        const float roomv = std::min (1.0f, room_.roomEnv * 15.0f);
        const float prob = st_.p.move * (0.35f + 0.65f * roomv);   // density on the pulse, opened up by the room
        const bool play = rng_.uniform() < prob;
        const float vel = 0.6f + rng_.uniform() * 0.4f;
        if (play)
        {
            const int delay = (int) std::lround ((when - now) * rate_);
            notes_.start (which, eng_[which].type(), chord_.arp[b.idx], delay, vel, eng_[which].cut(), st_.p.speed, rng_);
            ++notesCount_[which];
        }
    }

    void ResonaEngine::beats (double now, double end) noexcept
    {
        for (int which = 0; which < 2; ++which)
        {
            Beat& b = beat_[which];
            const double iv = std::max (0.01f, which == 0 ? st_.d.beatA : st_.d.beatB);
            // with a tempo the pulses sit on the grid of sixteenths, so A and B stay together
            const double unit = st_.p.bpm > 0 ? 15.0 / st_.p.bpm : 0.0;
            auto onGrid = [unit] (double t) { return unit > 0.0 ? std::ceil (t / unit - 1e-6) * unit : t; };
            if (b.next < now)
                b.next = onGrid (now + 0.05);
            if (b.last >= 0.0 && b.next > b.last + iv)
                b.next = onGrid (std::max (now + 0.02, b.last + iv));     // interval just got shorter
            while (b.next < end)
            {
                fireBeat (which, b, b.next, now);
                b.last = b.next;
                b.next += iv;
            }
        }
    }

    void ResonaEngine::grainTick (double now) noexcept
    {
        if (nextGrain_ < now)
            nextGrain_ = now;
        curRatio_ += (room_.targetRatio - curRatio_) * 0.25f;

        const Params& p = st_.p;
        if (p.texture > 0.001f)
        {
            const double interval = 1.0 / (4.0 + (1.0 - p.size) * 26.0);
            const double end = now + kGrainPeriod;
            while (nextGrain_ < end)
            {
                if (room_.roomEnv > 0.001f)
                    grains_.spawn ((int) std::lround ((nextGrain_ - now) * rate_), p.size, st_.d.grainBack, curRatio_,
                                   room_.historyWrite(), room_.historyLength(), rng_);
                nextGrain_ += interval * (0.6 + rng_.uniform() * 0.8);
            }
        }
        else
        {
            nextGrain_ = now;
        }
    }

    void ResonaEngine::control (int n) noexcept
    {
        const double now = (double) samples_ / rate_;
        takeState (false);

        if (now >= nextLife_)
        {
            lifeStep (now);
            nextLife_ += kLifePeriod;
        }
        if (now >= nextDerived_)
        {
            applyDerived (false);
            nextDerived_ += kFramePeriod;
        }
        if (now >= nextGrainTick_)
        {
            grainTick (now);
            nextGrainTick_ += kGrainPeriod;
        }
        beats (now, now + (double) n / rate_);
    }

    // ---------------------------------------------------------------------------- render

    void ResonaEngine::renderBlock (float* outL, float* outR, const float* input, int n) noexcept
    {
        control (n);
        const Params& p = st_.p;

        // ---- inputs: the dry path (inputNode) and what is listened to (anaBus)
        const float g = inGain_.advance (n);
        const float pan = inPan_.advance (n);
        const float send = send_.advance (n);
        float dryL[kSub], dryR[kSub];
        if (st_.inputPresent)
        {
            const PanGains pg = PanGains::of (pan);
            for (int i = 0; i < n; ++i)
            {
                const float x = (input != nullptr ? input[i] : 0.0f) * g;
                dryL[i] = x * pg.l;
                dryR[i] = x * pg.r;
                ana_[i] = x * send;
            }
        }
        else
        {
            seed_.render (inBuf_, n);            // listened to only, never heard dry
            for (int i = 0; i < n; ++i)
            {
                dryL[i] = dryR[i] = 0.0f;
                ana_[i] = inBuf_[i] * g * send;
            }
        }

        if (room_.push (ana_, n, (double) (samples_ + (uint64_t) n) / rate_, p))
        {
            wetPre_.setTarget (room_.wetPreTarget, 0.3f, rate_);
            modGate_.setTarget (room_.modGateTarget, 0.05f, rate_);
        }

        // ---- engines -> gA / gB -> panA / panB -> enginesBus (x 0.6)
        std::fill (busL_, busL_ + n, 0.0f);
        std::fill (busR_, busR_ + n, 0.0f);
        const float ga = gA_.advance (n), gb = gB_.advance (n);
        const float pa = panA_.advance (n), pb = panB_.advance (n);
        {
            const auto ca = eng_[0].render (aL_, aR_, n);
            if (ca != SynthEngine::Channels::silent)
                panInto (busL_, busR_, aL_, aR_, ca == SynthEngine::Channels::stereo, pa, ga * 0.6f, n);
            const auto cb = eng_[1].render (bL_, bR_, n);
            if (cb != SynthEngine::Channels::silent)
                panInto (busL_, busR_, bL_, bR_, cb == SynthEngine::Channels::stereo, pb, gb * 0.6f, n);
        }

        // ---- notes (arpA / arpB -> arpBus)
        std::fill (nAL_, nAL_ + n, 0.0f);
        std::fill (nAR_, nAR_ + n, 0.0f);
        std::fill (nBL_, nBL_ + n, 0.0f);
        std::fill (nBR_, nBR_ + n, 0.0f);
        notes_.render (nAL_, nAR_, nBL_, nBR_, n);

        // ---- character, vocoder, grains
        character_.process (busL_, busR_, charL_, charR_, n);
        const float mg = modGate_.advance (n);
        for (int i = 0; i < n; ++i)
            mod_[i] = modHp_.process (ana_[i]) * mg;
        vocoder_.process (charL_, charR_, mod_, vocL_, vocR_, n);
        std::fill (grL_, grL_ + n, 0.0f);
        std::fill (grR_, grR_ + n, 0.0f);
        grains_.render (grL_, grR_, n, room_.history(), room_.historyLength());

        // ---- wetPre
        const float arp = arpBus_.advance (n), pad = padGain_.advance (n), voc = vocGain_.advance (n);
        const float tex = texture_.advance (n), wp = wetPre_.advance (n);
        for (int i = 0; i < n; ++i)
        {
            preL_[i] = (arp * (ga * nAL_[i] + gb * nBL_[i]) + pad * charL_[i] + voc * vocL_[i] + tex * grL_[i]) * wp;
            preR_[i] = (arp * (ga * nAR_[i] + gb * nBR_[i]) + pad * charR_[i] + voc * vocR_[i] + tex * grR_[i]) * wp;
        }

        // ---- space, dry / wet, master, compressor, limiter
        space_.process (preL_, preR_, wetL_, wetR_, n);
        const float dg = dry_.advance (n), wg = wet_.advance (n), mv = master_.advance (n);
        for (int i = 0; i < n; ++i)
        {
            outL[i] = (wetL_[i] * wg + dryL[i] * dg) * mv;
            outR[i] = (wetR_[i] * wg + dryR[i] * dg) * mv;
        }
        comp_.process (outL, outR, n);
        limiter_.process (outL, outR, n);
        for (int i = 0; i < n; ++i)
        {
            // what the browser's output does to what gets past the limiter's attack
            outL[i] = std::clamp (outL[i], -1.0f, 1.0f);
            outR[i] = std::clamp (outR[i], -1.0f, 1.0f);
        }

        samples_ += (uint64_t) n;
    }

    void ResonaEngine::render (float* out, int frames, const float* input) noexcept
    {
        ScopedFlushDenormals ftz;
        float peak = 0.0f;
        double inSq = 0.0;

        // Always whole kSub blocks, whatever the host's buffer: the output is late by kSub samples
        // and the same for any buffer size.
        for (int i = 0; i < frames; ++i)
        {
            qIn_[qPos_] = input != nullptr ? input[i] : 0.0f;
            const float l = qL_[qPos_], r = qR_[qPos_];
            out[2 * i] = l;
            out[2 * i + 1] = r;
            peak = std::max (peak, std::max (std::fabs (l), std::fabs (r)));
            if (++qPos_ == kSub)
            {
                qPos_ = 0;
                renderBlock (qL_, qR_, qIn_, kSub);
                for (int k = 0; k < kSub; ++k)
                    inSq += (double) ana_[k] * ana_[k];
            }
        }

        status_.outPeak.store (peak, std::memory_order_relaxed);
        status_.inLevel.store (std::min (1.0f, (float) std::sqrt (inSq / std::max (1, frames)) * 8.0f), std::memory_order_relaxed);
        status_.roomEnv.store (room_.roomEnv, std::memory_order_relaxed);
        status_.reduction.store (comp_.reductionDb() + limiter_.reductionDb(), std::memory_order_relaxed);
        status_.chordDegree.store (chord_.degree, std::memory_order_relaxed);
        status_.chordRootMidi.store ((int) chord_.root, std::memory_order_relaxed);
        const double now = (double) samples_ / rate_;
        status_.followsRoom.store (st_.p.snap > 0.05f && now - room_.lastPitchTime < 3.0, std::memory_order_relaxed);
        for (int k = 0; k < 2; ++k)
        {
            status_.beats[k].store (beatsCount_[k], std::memory_order_relaxed);
            status_.notes[k].store (notesCount_[k], std::memory_order_relaxed);
        }
        status_.chords.store (chordsCount_, std::memory_order_relaxed);
        status_.grains.store (grains_.sounding(), std::memory_order_relaxed);
        status_.voices.store (notes_.sounding(), std::memory_order_relaxed);
        status_.seconds.store (now, std::memory_order_release);
    }
}
