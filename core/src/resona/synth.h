#pragma once

// Resona's two synthesis engines (A and B) and their notes, after makeEngine() and spawnDrop() in
// resona.html:
//  - pad: per slot two saws (-6 / +6 cents) and a sine an octave down, each slot slowly panned,
//    through a low-pass that a slow LFO moves;
//  - vocoder: the same with a square added, brighter; it is the carrier of the vocoder;
//  - water: nothing held; its notes are drops (sine or triangle pings);
//  - noise: pink noise through a low-pass, plus a band-pass on the chord's root.
// Notes (arpeggio pulses) are plucked two-oscillator voices (pad, vocoder), drops (water) or
// resonant noise pings (noise). They share one pool of kMaxNotes voices; the oldest is stolen.
//
// All rendering is in blocks of at most kSub samples: parameters and filter coefficients move once
// per block (the web app's k-rate), oscillators and envelopes every sample.

#include <cstdint>
#include <vector>

#include "dsp.h"
#include "params.h"

namespace kerf::resona
{
    constexpr int kSub = 32;                    // samples per control block

    // The looping noise buffers both engines read (pinkNoise() and pcmNoise() of the web app).
    struct NoiseTables
    {
        std::vector<float> pink;                // 2 s of pink noise
        void prepare (double rate, uint32_t seed);
    };

    class SynthEngine
    {
    public:
        void prepare (double rate, const NoiseTables* tables);

        // makeEngine(type) + setEngine(): starts the engine afresh. `rng` gives the LFO rates and
        // the noise offset, as Math.random() does in the web app.
        void setType (EngineType type, Rng& rng);
        EngineType type() const noexcept { return type_; }

        // eng.update(notes, root, glide): the held chord (MIDI notes) glides there with time
        // constant `glide` seconds.
        void setChord (const float* notes, int count, float rootMidi, float glide) noexcept;

        // applyAll(): brightness -> cut (and the LFO depth, which depends on `move`).
        void setBrightness (float bright, float move) noexcept;
        float cut() const noexcept { return cutTarget_; }

        // The engine's held sound for n <= kSub samples, replacing outL / outR. `stereo` says
        // whether the output is stereo (pad, vocoder), mono (noise: outL only) or silent (water).
        enum class Channels : uint8_t { silent, mono, stereo };
        Channels render (float* outL, float* outR, int n) noexcept;

    private:
        struct Slot
        {
            Osc saw1, saw2, square, sub;
            Smoother freq;
            float panPhase = 0.0f, panRate = 0.05f;
            float subGain = 0.45f;
        };

        double rate_ = 48000.0;
        float invRate_ = 1.0f / 48000.0f;
        const NoiseTables* tables_ = nullptr;
        EngineType type_ = EngineType::pad;
        bool bright_ = false;
        float base_ = 900.0f;
        float cutTarget_ = 900.0f;

        Slot slots_[kPadSlots];
        Biquad filtL_, filtR_;
        float qDb_ = 0.9f;
        Smoother cutS_, lfoDepthS_;
        float lfoPhase_ = 0.0f, lfoRate_ = 0.07f;

        // noise engine
        LoopReader pink_;
        Biquad noiseLp_, noiseBp_;
        Smoother bpFreq_;
    };

    // One arpeggio note.
    struct NoteVoice
    {
        enum class Kind : uint8_t { pluck, wind, drop };

        bool active = false;
        Kind kind = Kind::pluck;
        int engine = 0;                         // 0 = A, 1 = B
        uint64_t serial = 0;                    // for stealing the oldest
        int wait = 0;                           // samples until it starts
        Osc o1, o2;
        float inc1 = 0, inc2 = 0;
        Biquad filt;                            // pluck: moving low-pass; wind: band-pass
        float cut = 0, cutMul = 1, cutEnd = 0;  // pluck: exponential ramp of the cutoff, per block
        int cutBlocks = 0;
        float qDb = 1.5f;
        ExpEnvelope env;
        LoopReader noise;
        PanGains pan;
    };

    class NotePool
    {
    public:
        void prepare (double rate, const NoiseTables* tables);

        // eng.note(midi, when, vel) for an engine of `type`; `delaySamples` from the start of the
        // next render(). `cut` is the engine's cut (pluck), `speed` P.speed (note length).
        void start (int engine, EngineType type, float midi, int delaySamples, float vel, float cut, float speed, Rng& rng) noexcept;

        // eng.dispose() disconnects the notes of an engine: they stop at once.
        void silence (int engine) noexcept;

        int sounding() const noexcept;

        // Adds the notes of engine A to aL / aR and those of B to bL / bR (n <= kSub).
        void render (float* aL, float* aR, float* bL, float* bR, int n) noexcept;

    private:
        double rate_ = 48000.0;
        float invRate_ = 1.0f / 48000.0f;
        const NoiseTables* tables_ = nullptr;
        NoteVoice v_[kMaxNotes];
        uint64_t serial_ = 0;
    };
}
