#pragma once

// Resona's parameters, as resona.html holds them: P (what the person sets, mostly 0..1, with
// P_DEFAULT as the starting point) and D (what the positions of the nodes mean, recomputed all the
// time). The constants keep the web app's names and values.

#include <array>
#include <cstdint>

namespace kerf::resona
{
    constexpr int kVocoderBands = 8;          // NBANDS: 12 on desktop, 8 on mobile (and here)
    constexpr int kPadSlots = 3;              // PAD_SLOTS on desktop
    constexpr int kFmVoices = 3;              // FM voices on desktop
    constexpr float kVocMakeup = 9.0f;        // VOC_MAKEUP
    constexpr float kWetMakeup = 8.0f;        // WET_MAKEUP
    constexpr float kBandLo = 170.0f, kBandHi = 5600.0f;
    constexpr int kMaxNotes = 16;             // arpeggio / drop / wind notes sounding at once (oldest stolen)
    constexpr int kMaxGrains = 24;            // grains sounding at once (oldest stolen)
    constexpr double kReverbSeconds = 3.2;    // makeIR length (Resona's mobile length)

    enum class EngineType : uint8_t { pad, vocoder, water, noise };
    constexpr int kEngineTypes = 4;

    // ENGINE_TRIM = {pad:1, vocoder:1.2, water:2.6, noise:0.5}
    inline float engineTrim (EngineType t) noexcept
    {
        switch (t)
        {
            case EngineType::pad: return 1.0f;
            case EngineType::vocoder: return 1.2f;
            case EngineType::water: return 2.6f;
            case EngineType::noise: return 0.5f;
        }
        return 1.0f;
    }

    inline const char* engineName (EngineType t) noexcept
    {
        switch (t)
        {
            case EngineType::pad: return "pad";
            case EngineType::vocoder: return "vocoder";
            case EngineType::water: return "gotas";
            case EngineType::noise: return "ruido";
        }
        return "?";
    }

    enum class Scale : uint8_t { major, minor, harmonicMinor, dorian, phrygian, lydian, mixolydian, pentaMajor, pentaMinor, wholeTone };
    constexpr int kScales = 10;

    enum class Voicing : uint8_t { fifth, triad, octave, unison };
    constexpr int kVoicings = 4;

    enum class ArpPattern : uint8_t { up, down, updown, random };
    constexpr int kArpPatterns = 4;

    // P, with P_DEFAULT's values.
    struct Params
    {
        float drywet = 1.0f, volume = 0.8f;
        float lvlA = 0.85f, lvlB = 0.55f, brightA = 0.5f, brightB = 0.5f;
        float react = 0.55f, drone = 0.7f;
        float move = 0.15f, speed = 0.4f;
        float envsens = 0.6f;
        float dvx = 0.5f, dvy = 0.5f;
        float snap = 0.8f;
        float texture = 0.3f, size = 0.25f;
        float reverb = 0.55f, chorus = 0.35f;
        float delay = 0.3f, dtime = 0.37f;
        Scale scale = Scale::minor;
        int root = 2;                                   // D
        Voicing voicing = Voicing::fifth;
        EngineType engA = EngineType::pad, engB = EngineType::water;
        std::array<bool, 7> arpDeg { true, false, true, false, true, false, false };
        int arpOct = 2;
        ArpPattern arpPat = ArpPattern::updown;
        bool arpOn = true;
        float arpVol = 0.5f;
        // the one input (the web app's input node: X = pan, Y = gain)
        float inGx = 0.5f, inGy = 0.5f;
        bool inOn = true;
        // Not in the web app. chordFixed: the chord never moves; the pads sound the ticked degrees
        // of the root's scale (only I: one note). bpm: 0 = free (life's speed sets the pulse and the
        // chords come every 5..18 s), else a sixteenth is 15 / bpm s and the chord changes every
        // chordBars bars of four beats, on the bar line.
        bool chordFixed = false;
        int bpm = 0;
        int chordBars = 4;
    };

    constexpr int kBpmMin = 40, kBpmMax = 240;
    constexpr int kChordBarChoices[] = { 1, 2, 4, 8, 16 };

    // D: what the constellation's geometry means.
    struct Derived
    {
        float charPcm = 0, charFm = 0, charGrain = 0, charNoise = 0;
        int stepsA = 3, stepsB = 6;
        float beatA = 0.5f, beatB = 1.0f;               // seconds between pulses
        float send = 1.0f;                              // input -> listening
        float grainBack = 1.6f;                         // seconds
        float predelay = 0.07f;                         // seconds
        float vocLP = 22.0f;                            // Hz
        float panA = 0.0f, panB = 0.0f;
        float delay = 0.5f;                             // seconds
        float derivaM = 0.0f;                           // drift speed 0..1 (chop rate)
    };

    inline float sizeSec (float v) noexcept { return 0.03f + v * 0.27f; }
    inline float beatUnit (float speed) noexcept { return 0.25f - 0.21f * speed; }
    // The pulse's unit: life's speed, or a sixteenth at the tempo.
    inline float beatUnit (const Params& p) noexcept { return p.bpm > 0 ? 15.0f / (float) p.bpm : beatUnit (p.speed); }
    inline int delaySteps (float v) noexcept
    {
        constexpr int steps[] = { 1, 2, 3, 4, 6, 8 };
        int i = (int) (v * 6.0f);
        return steps[i < 0 ? 0 : (i > 5 ? 5 : i)];
    }
    inline float noteDecay (float speed) noexcept { return 0.6f + (1.0f - speed) * 1.8f; }
}
