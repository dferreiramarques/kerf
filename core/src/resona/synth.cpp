#include "synth.h"

#include <algorithm>
#include <cmath>

namespace kerf::resona
{
    void NoiseTables::prepare (double rate, uint32_t seed)
    {
        Rng rng (seed);
        PinkNoise p;
        pink.assign ((size_t) std::floor (rate * 2.0), 0.0f);
        for (auto& v : pink)
            v = p.next (rng.bipolar());
    }

    // ------------------------------------------------------------------------------ engines

    void SynthEngine::prepare (double rate, const NoiseTables* tables)
    {
        rate_ = rate;
        invRate_ = (float) (1.0 / rate);
        tables_ = tables;
        if (tables_ != nullptr)
        {
            pink_.data = tables_->pink.data();
            pink_.length = (int) tables_->pink.size();
        }
    }

    void SynthEngine::setType (EngineType type, Rng& rng)
    {
        type_ = type;
        filtL_.reset();
        filtR_.reset();
        noiseLp_.reset();
        noiseBp_.reset();

        if (type == EngineType::pad || type == EngineType::vocoder)
        {
            bright_ = type == EngineType::vocoder;
            base_ = bright_ ? 3600.0f : 900.0f;
            qDb_ = bright_ ? 0.5f : 0.9f;
            lfoRate_ = 0.05f + rng.uniform() * 0.04f;
            lfoPhase_ = 0.0f;

            for (int s = 0; s < kPadSlots; ++s)
            {
                Slot& sl = slots_[s];
                sl.panRate = 0.03f + rng.uniform() * 0.05f;
                sl.panPhase = 0.0f;
                sl.saw1 = Osc { Wave::saw };
                sl.saw2 = Osc { Wave::saw };
                sl.square = Osc { Wave::square };
                sl.sub = Osc { Wave::sine };
                sl.freq.reset (440.0f);                 // OscillatorNode's default frequency
                sl.subGain = (bright_ ? 0.2f : 0.45f) * (s == 0 ? 1.0f : 0.3f);
            }
        }
        else
        {
            bright_ = false;
            base_ = 1500.0f;
            qDb_ = 0.7f;
            pink_.pos = 0.0;
            bpFreq_.reset (300.0f);
        }

        cutTarget_ = base_;
        cutS_.reset (base_);
        lfoDepthS_.reset (200.0f);
    }

    void SynthEngine::setChord (const float* notes, int count, float rootMidi, float glide) noexcept
    {
        if (count <= 0)
            return;

        for (int s = 0; s < kPadSlots; ++s)
            slots_[s].freq.setTarget (mtof (notes[s % count]), glide, rate_);

        bpFreq_.setTarget (mtof (rootMidi + 12.0f), glide, rate_);
    }

    void SynthEngine::setBrightness (float bright, float move) noexcept
    {
        cutTarget_ = std::min (16000.0f, base_ * std::exp2 ((bright - 0.5f) * 3.0f));
        cutS_.setTarget (cutTarget_, 0.1f, rate_);
        lfoDepthS_.setTarget (cutTarget_ * (0.15f + move * 0.45f), 0.1f, rate_);
    }

    SynthEngine::Channels SynthEngine::render (float* outL, float* outR, int n) noexcept
    {
        const float trim = engineTrim (type_);

        if (type_ == EngineType::water)
            return Channels::silent;

        if (type_ == EngineType::noise)
        {
            const float cut = cutS_.advance (n);
            noiseLp_.c = BiquadCoefs::lowpass (cut, qDb_, rate_);
            noiseBp_.c = BiquadCoefs::bandpass (bpFreq_.advance (n), 4.0, rate_);
            for (int i = 0; i < n; ++i)
            {
                const float x = pink_.next (1.0);
                outL[i] = (noiseLp_.process (x) + 0.7f * noiseBp_.process (x)) * trim;
            }
            return Channels::mono;
        }

        // pad / vocoder: the filter's cutoff is its own value plus the slow LFO
        const float cut = cutS_.advance (n);
        const float depth = lfoDepthS_.advance (n);
        const float lfo = SineTable::get().at (lfoPhase_);
        lfoPhase_ = wrap01 (lfoPhase_ + lfoRate_ * (float) n * invRate_);
        const BiquadCoefs coefs = BiquadCoefs::lowpass (std::max (cut + lfo * depth, 1.0f), qDb_, rate_);
        filtL_.c = coefs;
        filtR_.c = coefs;

        for (int i = 0; i < n; ++i)
            outL[i] = outR[i] = 0.0f;

        const float d1 = centsToRatio (-6.0f), d2 = centsToRatio (6.0f);
        const float squareGain = bright_ ? 0.12f : 0.0f;

        for (int s = 0; s < kPadSlots; ++s)
        {
            Slot& sl = slots_[s];
            const float f = sl.freq.advance (n);
            const float inc = f * invRate_;
            const float pan = 0.6f * SineTable::get().at (sl.panPhase);
            sl.panPhase = wrap01 (sl.panPhase + sl.panRate * (float) n * invRate_);
            const PanGains g = PanGains::of (pan);
            const float gl = g.l * 0.22f, gr = g.r * 0.22f;     // slot gain 0.22, then the slot's panner

            for (int i = 0; i < n; ++i)
            {
                float x = 0.3f * sl.saw1.tick (inc * d1) + 0.3f * sl.saw2.tick (inc * d2)
                        + sl.subGain * sl.sub.tick (inc * 0.5f);
                if (bright_)
                    x += squareGain * sl.square.tick (inc);
                outL[i] += x * gl;
                outR[i] += x * gr;
            }
        }

        for (int i = 0; i < n; ++i)
        {
            outL[i] = filtL_.process (outL[i]) * trim;
            outR[i] = filtR_.process (outR[i]) * trim;
        }

        return Channels::stereo;
    }

    // -------------------------------------------------------------------------------- notes

    void NotePool::prepare (double rate, const NoiseTables* tables)
    {
        rate_ = rate;
        invRate_ = (float) (1.0 / rate);
        tables_ = tables;
        for (auto& v : v_)
            v.active = false;
    }

    void NotePool::start (int engine, EngineType type, float midi, int delaySamples, float vel, float cut, float speed, Rng& rng) noexcept
    {
        NoteVoice* v = nullptr;
        for (auto& c : v_)
            if (! c.active) { v = &c; break; }
        if (v == nullptr)
        {
            v = &v_[0];
            for (auto& c : v_)
                if (c.serial < v->serial)
                    v = &c;
        }

        *v = NoteVoice {};
        v->active = true;
        v->engine = engine;
        v->serial = ++serial_;
        v->wait = std::max (0, delaySamples);
        const float trim = engineTrim (type);

        if (type == EngineType::pad || type == EngineType::vocoder)
        {
            const bool bright = type == EngineType::vocoder;
            const float f = mtof (midi);
            const float dec = noteDecay (speed) * (bright ? 0.7f : 1.0f);
            v->kind = NoteVoice::Kind::pluck;
            v->o1.wave = bright ? Wave::square : Wave::saw;
            v->o2.wave = bright ? Wave::saw : Wave::triangle;
            v->inc1 = f * invRate_;
            v->inc2 = f * centsToRatio (7.0f) * invRate_;
            v->qDb = bright ? 4.0f : 1.5f;
            v->cut = std::min (16000.0f, cut * 2.0f + f * 2.0f);
            v->cutEnd = std::max (150.0f, f * 1.1f);
            v->cutBlocks = std::max (1, (int) (dec * (float) rate_ / (float) kSub));
            v->cutMul = std::pow (v->cutEnd / v->cut, 1.0f / (float) v->cutBlocks);
            v->env.start (0.0001f, 0.15f * vel, bright ? 0.004f : 0.025f, 0.0001f, dec, rate_);
            const PanGains p = PanGains::of (rng.bipolar() * 0.8f);
            v->pan = { p.l * trim, p.r * trim };
        }
        else if (type == EngineType::noise)
        {
            const float dec = noteDecay (speed) * 1.2f;
            v->kind = NoteVoice::Kind::wind;
            v->filt.c = BiquadCoefs::bandpass (mtof (midi), 30.0, rate_);
            v->env.start (0.0001f, 18.0f * vel, 0.08f, 0.0001f, dec, rate_);
            const PanGains p = PanGains::of (rng.bipolar() * 0.8f);
            v->pan = { p.l * trim, p.r * trim };
            if (tables_ != nullptr)
            {
                v->noise.data = tables_->pink.data();
                v->noise.length = (int) tables_->pink.size();
                v->noise.pos = std::min ((double) v->noise.length - 1, (double) rng.uniform() * 1.5 * rate_);
            }
        }
        else
        {
            // spawnDrop: sine or triangle, an octave up three times in ten
            v->kind = NoteVoice::Kind::drop;
            v->o1.wave = rng.uniform() < 0.5f ? Wave::sine : Wave::triangle;
            const float f = mtof (midi + (rng.uniform() < 0.3f ? 12.0f : 0.0f));
            v->inc1 = f * invRate_;
            const float dur = 0.4f + rng.uniform() * 0.8f;
            v->env.start (0.0001f, 0.22f * vel, 0.006f, 0.0005f, dur, rate_);
            const PanGains p = PanGains::of (rng.bipolar() * 0.8f);
            v->pan = { p.l * trim, p.r * trim };
        }
    }

    void NotePool::silence (int engine) noexcept
    {
        for (auto& v : v_)
            if (v.engine == engine)
                v.active = false;
    }

    int NotePool::sounding() const noexcept
    {
        int n = 0;
        for (const auto& v : v_)
            n += v.active ? 1 : 0;
        return n;
    }

    void NotePool::render (float* aL, float* aR, float* bL, float* bR, int n) noexcept
    {
        for (auto& v : v_)
        {
            if (! v.active)
                continue;

            if (v.wait >= n)
            {
                v.wait -= n;
                continue;
            }

            const int first = v.wait;
            v.wait = 0;
            float* L = v.engine == 0 ? aL : bL;
            float* R = v.engine == 0 ? aR : bR;

            switch (v.kind)
            {
                case NoteVoice::Kind::pluck:
                {
                    v.filt.c = BiquadCoefs::lowpass (v.cut, v.qDb, rate_);
                    if (v.cutBlocks > 0)
                    {
                        v.cut *= v.cutMul;
                        --v.cutBlocks;
                    }
                    for (int i = first; i < n; ++i)
                    {
                        const float y = v.filt.process (v.o1.tick (v.inc1) + v.o2.tick (v.inc2)) * v.env.next();
                        L[i] += y * v.pan.l;
                        R[i] += y * v.pan.r;
                    }
                    break;
                }
                case NoteVoice::Kind::wind:
                    for (int i = first; i < n; ++i)
                    {
                        const float y = v.filt.process (v.noise.next (1.0)) * v.env.next();
                        L[i] += y * v.pan.l;
                        R[i] += y * v.pan.r;
                    }
                    break;
                case NoteVoice::Kind::drop:
                    for (int i = first; i < n; ++i)
                    {
                        const float y = v.o1.tick (v.inc1) * v.env.next();
                        L[i] += y * v.pan.l;
                        R[i] += y * v.pan.r;
                    }
                    break;
            }

            if (! v.env.active())
                v.active = false;
        }
    }
}
