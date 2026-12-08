#pragma once

// Resona's two small text files, next to the program:
//  - resona.cfg: settings (sound device, pad, display, the input), "key = value" like kerf.cfg;
//  - resona-state.txt: the sound itself (every value of P, the engines, the harmony and where each
//    node is on the map), saved a moment after it changes and read back at start.
// Unknown lines are ignored and every value is range-checked on load, so a damaged or hand-edited
// file never breaks start-up.

#include <filesystem>
#include <string>

#include "config.h"
#include "resona/constellation.h"
#include "resona/params.h"

namespace kerf::resona::app
{
    // Where the stage (the picture for an external screen, stage.h) may go.
    enum class StageSetting { automatic, window, off, dual };   // resona.cfg: stage = auto | window | off | dual

    struct Settings
    {
        // sound
        int audioBuffer = 512;       // frames per audio callback
        int audioRate = 48000;       // Resona's rate; the device may give another, the engine follows
        // where the sound goes: "auto" (a USB output if there is one, else the first that is not
        // HDMI, else the system's), "default" (the system's choice, HDMI too), or an output's name
        std::string audioOut = "auto";

        // controls (the same meaning as in kerf.cfg)
        bool swapAB = false, swapXY = false;
        float stickSpeed = 0.5f;     // a fully pushed stick moves a pad value by this much per second
        float deadzone = 0.15f;
        int joyAxis[4] = { 0, 1, 2, 3 };
        int joyButton[kerf::ui::kBtnCount] = { -1, -1, -1, -1, 0, 1, 2, 3, 4, 5, 8, 9, 7, 6 };

        // display
        bool fullscreen = false;
        int windowScale = 2;
        bool powerSave = true;
        StageSetting stage = StageSetting::automatic;
        int stageHue = 0;            // HDMI stage: the colours turned round the colour wheel, degrees (-180..180)
        int stageSaturation = 100;   // HDMI stage: colour strength, percent (0 = grey .. 200)
        int panelSeconds = 4;        // HDMI only: the controls' panel hides after this long untouched (0 = never)

        // the input (as the Record page of Kerf names it)
        bool usbAudio = true;        // read USB microphones the system has no driver for (Linux)
        std::string input;           // the input used last
        std::string channels;        // the channels taken from it ("1+2  stereo", "mix 1+2", ...)
        int inputGainDb = 0;         // the input's gain before everything, dB (-12 .. +30)

        void sanitize();
        std::string serialize() const;
        static Settings parse (const std::string& text);
        static Settings load (const std::filesystem::path& file);
        bool save (const std::filesystem::path& file) const;

        // What Kerf's pad reader (SdlInput) needs.
        kerf::ui::Config padConfig() const;
    };

    // The sound: P and the node positions.
    struct SoundState
    {
        Params p;
        Constellation map;

        std::string serialize() const;
        static SoundState parse (const std::string& text);
        static SoundState load (const std::filesystem::path& file);
        bool save (const std::filesystem::path& file) const;
    };

    // One of P's values by the web app's name ("drywet", "lvlA", ... and arpOn, inOn, scale, root,
    // voicing, engA, engB, arpOct, arpPat as numbers). False for an unknown name.
    bool paramByName (const Params& p, const std::string& name, float& out);

    // Writes `text` next to `file` and renames it over it (a dead battery leaves the old file).
    bool saveText (const std::filesystem::path& file, const std::string& text);
    std::string loadText (const std::filesystem::path& file);
}
