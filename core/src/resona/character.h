#pragma once

// The "deriva" character stage (buildCharacter in resona.html): the engines' bus goes through four
// colours mixed by where the deriva node is (a corner each), plus the clean signal:
//  - clean: the bus as it is;
//  - pcm: x4 into the crusher worklet (bit depth 12 - 9 pcm, sample-and-hold 1 + 30 pcm^2);
//  - grain: the bus chopped by a looping envelope of random Hann grains (chopSrc), sped up by the
//    drift speed;
//  - fm: three sine FM voices on the chord (ratios 1, 2, 1.414), panned -0.6, 0, 0.6;
//  - noise: 15-bit LFSR noise clocked at four times the chord root ("8-bit" PCM noise), low-passed.

#include <cstdint>
#include <vector>

#include "dsp.h"
#include "params.h"

namespace kerf::resona
{
    class Character
    {
    public:
        void prepare (double rate, Rng& rng);

        // updateCharacterPitch(): FM voices on the chord's notes an octave up, the noise's clock on
        // the root; with setTargetAtTime(.., glide).
        void setPitch (const float* chordNotes, int count, float chordRoot, float glide) noexcept;

        // applyDerived(): the mix of the colours (D.char), the drift speed (chop rate), and the
        // time `seconds` (the slow wobble of the FM index).
        void setMix (float pcm, float fm, float grain, float noise, float derivaM, double seconds) noexcept;

        // n <= kSub. Writes charOut (stereo) from the engines' bus.
        void process (const float* busL, const float* busR, float* outL, float* outR, int n) noexcept;

    private:
        struct FmVoice
        {
            float car = 0, mod = 0;             // phases
            Smoother carF, modF, index;         // Hz, Hz, modulation depth in Hz
            float ratio = 1, target = 220, ph = 0;
            PanGains pan;
        };

        double rate_ = 48000.0;
        float invRate_ = 1.0f / 48000.0f;

        Smoother clean_, crushG_, bits_, hold_, chopG_, chopRate_, fmG_, noiseG_;

        // pcm crusher state (per channel)
        int crushCount_[2] = { 0, 0 };
        float crushValue_[2] = { 0, 0 };

        std::vector<float> chopEnv_;            // grainEnv(): 3 s of random Hann grains with gaps
        LoopReader chop_;

        FmVoice fm_[kFmVoices];

        std::vector<float> lfsr_;               // pcmNoise(): 2 s
        LoopReader noise_;
        Smoother noiseRate_;
        Biquad noiseLp_;
    };
}
