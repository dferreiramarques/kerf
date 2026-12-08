#pragma once

// The whole of Resona's sound, as resona.html's audio graph plus its timers, for a host that calls
// render() from its audio callback and setState() from its UI thread.
//
// Threading:
//  - prepare(): before audio starts (allocates: buffers, the impulse, the noise tables).
//  - render(): the audio thread only. No allocation, no locks, no virtual calls.
//  - setState(): the UI thread only. P and D go through a lock-free mailbox; the audio thread picks
//    up the newest at the start of each block and reacts as the web app does to a change (engine
//    type -> new engine, scale / root / voicing / arpeggio -> a new chord with a 0.6 s glide, the
//    rest -> setTargetAtTime).
//  - status(): any thread (atomics written by the audio thread).
//
// The web app's timers run inside render(), at block rate, with their events placed on the exact
// sample: lifeStep every 250 ms (chords), the beat clock of each engine (arpeggio notes), the grain
// scheduler every 40 ms, the room analysis every 1024 samples. The graph always runs in blocks of
// kSub (32) samples, so the output is late by 32 samples and, with a fixed seed, the same for the
// same input whatever the host's buffer size. The output is clamped to +-1 after the limiter.

#include <array>
#include <atomic>
#include <cstdint>

#include "character.h"
#include "constellation.h"
#include "grains.h"
#include "harmony.h"
#include "params.h"
#include "pitch.h"
#include "seed.h"
#include "space.h"
#include "synth.h"
#include "vocoder.h"

namespace kerf::resona
{
    // A single-writer, single-reader "latest value" box (a triple buffer).
    template <typename T>
    class Mailbox
    {
    public:
        void write (const T& v) noexcept
        {
            buf_[w_] = v;
            w_ = state_.exchange (w_ | kDirty, std::memory_order_acq_rel) & 3;
        }

        // True if a newer value was taken.
        bool read (T& out) noexcept
        {
            if ((state_.load (std::memory_order_acquire) & kDirty) == 0)
                return false;
            r_ = state_.exchange (r_, std::memory_order_acq_rel) & 3;
            out = buf_[r_];
            return true;
        }

    private:
        static constexpr int kDirty = 4;
        T buf_[3] {};
        std::atomic<int> state_ { 1 };
        int w_ = 0;   // writer's
        int r_ = 2;   // reader's
    };

    struct EngineState
    {
        Params p;
        Derived d;
        float inputTrim = 1.0f;             // the input's gain before everything (resona.cfg input_gain)
        bool inputPresent = false;          // false: the internal seed is listened to instead
    };

    // What the screen shows; written by the audio thread.
    struct EngineStatus
    {
        std::atomic<float> outPeak { 0 }, inLevel { 0 }, roomEnv { 0 }, reduction { 0 };
        std::atomic<int> chordDegree { 0 }, chordRootMidi { 50 };
        std::atomic<bool> followsRoom { false };
        std::atomic<uint32_t> beats[2] { { 0 }, { 0 } };      // pulses fired (A, B)
        std::atomic<uint32_t> notes[2] { { 0 }, { 0 } };      // of which sounded
        std::atomic<uint32_t> chords { 0 };                   // chord changes
        std::atomic<int> grains { 0 }, voices { 0 };
        std::atomic<double> seconds { 0 };
    };

    class ResonaEngine
    {
    public:
        static constexpr int kMaxBlock = 4096;

        // ---- before audio starts
        // reverbThread: the reverb's long stages run on a thread of their own (the program does
        // this; tests and tools may leave it off: the sound is the same, to the bit)
        void prepare (double sampleRate, uint32_t seed, const EngineState& initial, bool reverbThread = false);

        // ---- UI thread
        void setState (const EngineState& s) noexcept { mailbox_.write (s); }

        // ---- audio thread
        // Writes `frames` of interleaved stereo. `input`: `frames` mono samples from the microphone,
        // or nullptr (silence; the seed is used when the state says no input is present).
        void render (float* interleavedStereo, int frames, const float* input) noexcept;

        // ---- any thread
        const EngineStatus& status() const noexcept { return status_; }

        double sampleRate() const noexcept { return rate_; }
        // Seconds the reverb's thread worked since the last call (0 without one).
        double takeReverbThreadSeconds() noexcept { return space_.takeReverbThreadSeconds(); }

    private:
        struct Beat
        {
            double next = 0.0, last = -1.0;
            int idx = 0, dir = 1;
        };

        void renderBlock (float* outL, float* outR, const float* input, int n) noexcept;
        void control (int n) noexcept;
        void takeState (bool first) noexcept;
        void applyAll (bool instant) noexcept;
        void applyDerived (bool instant) noexcept;
        void applyChord (float glide) noexcept;
        void setEngine (int which, EngineType type) noexcept;
        void lifeStep (double now) noexcept;
        double chordTimeAfter (double now) noexcept;     // when the next chord comes (free or on the bar)
        void beats (double now, double end) noexcept;
        void fireBeat (int which, Beat& b, double when, double now) noexcept;
        void grainTick (double now) noexcept;

        double rate_ = 48000.0;
        float invRate_ = 1.0f / 48000.0f;
        uint64_t samples_ = 0;
        Rng rng_;

        Mailbox<EngineState> mailbox_;
        EngineState st_;

        NoiseTables tables_;
        SynthEngine eng_[2];
        NotePool notes_;
        Vocoder vocoder_;
        Character character_;
        RoomAnalysis room_;
        GrainPool grains_;
        Seed seed_;
        Space space_;
        Compressor comp_, limiter_;
        Chord chord_;

        // harmony and timers
        double chordStart_ = 0, nextChordAt_ = 0, nextLife_ = 0, nextGrainTick_ = 0, nextGrain_ = 0, nextDerived_ = 0;
        Beat beat_[2];
        float curRatio_ = 1.0f;

        // gains (AudioParams)
        Smoother inGain_, inPan_, send_, modGate_, wetPre_;
        Smoother gA_, gB_, panA_, panB_, arpBus_, padGain_, vocGain_, texture_;
        Smoother dry_, wet_, master_;
        Biquad modHp_;

        // work buffers, one control block long
        float inBuf_[kSub], ana_[kSub], mod_[kSub];
        float aL_[kSub], aR_[kSub], bL_[kSub], bR_[kSub], busL_[kSub], busR_[kSub];
        float nAL_[kSub], nAR_[kSub], nBL_[kSub], nBR_[kSub];
        float charL_[kSub], charR_[kSub], vocL_[kSub], vocR_[kSub], grL_[kSub], grR_[kSub];
        float preL_[kSub], preR_[kSub], wetL_[kSub], wetR_[kSub];

        // the host's frames go through these, so blocks are always kSub long
        float qIn_[kSub] = {}, qL_[kSub] = {}, qR_[kSub] = {};
        int qPos_ = 0;

        EngineStatus status_;
        uint32_t beatsCount_[2] = {}, notesCount_[2] = {}, chordsCount_ = 0;
    };
}
