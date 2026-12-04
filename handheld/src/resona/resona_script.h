#pragma once

// Drives Resona from a small text script, as Kerf's ScriptRunner drives Kerf: one command per line,
// '#' starts a comment. Used by resona_headless (screenshots, end-to-end tests) and by
// `resona --script` to reproduce a problem. Commands:
//
//   frames <n>  |  wait <secs>          let time pass (60 frames per second)
//   press <button> [frames]             tap a button (default 4 frames)
//   hold <button> | release <button>
//   stick l|r <x> <y> [frames]          push a stick (default 30 frames), then centre it
//   stickset l|r <x> <y>                set a stick and leave it there (centre it with 0 0)
//   command help                        the keyboard's F1
//   keyboard | gamepad                  pretend the last input came from that device
//   shot <file.png>                     save a screenshot of the frame being drawn
//   stageshot <file.png>                save the stage (the external screen's picture), as drawn
//   expect stage on|off                 is the stage shown (an external screen, or resona_headless --stage)?
//   expect page nodes|setup             the page
//   expect node <id>                    the selected node (sala, vida, A, B, voz, grao, espaco, eco, saida, deriva, entrada)
//   expect row <n>                      the selected row of the setup page (from 1)
//   expect menu|help open|closed
//   expect toast <text>                 the message on screen contains the text
//   expect param <name> <value> [tol]   one of P's values (resona_settings.h: paramByName)
//   expect pos <node> <x> <y> [tol]     where a node is on the map (0..1)
//   expect moved <node> yes|no          is the node away from its default place?
//   expect listening yes|no             is an input running (no: the seed is listened to)
//   expect input <text>                 the open input's name contains the text
//   expect channels <text>              the channels listened to
//   expect sound yes|no                 did the last second of output carry sound (peak > -60 dBFS)?
//   expect notes some|none              has the arpeggio played any note since the start?
//   print params|state                  write values to stdout
//
// Every command that takes time blocks the script until it is over; use hold/release for chords.

#include <functional>
#include <string>
#include <vector>

#include "canvas.h"
#include "input.h"
#include "resona/resona_app.h"

namespace kerf::resona::app
{
    class ResonaScript
    {
    public:
        // `outputPeak`: the peak of the output over the last second (the host measures it).
        ResonaScript (ResonaApp& app, std::function<float()> outputPeak);

        bool parse (const std::string& text, std::string& error);
        bool finished() const noexcept { return index_ >= commands_.size() && frameCountdown_ <= 0; }
        int failures() const noexcept { return failures_; }

        void beforeFrame (kerf::ui::PadTracker& tracker);
        void afterFrame (const kerf::ui::Canvas& canvas);

        // The stage's picture, when there is one (nullptr: no stage now).
        void setStage (std::function<const kerf::ui::Canvas*()> stage) { stage_ = std::move (stage); }

    private:
        struct Command
        {
            std::string name;
            std::vector<std::string> args;
            int line = 0;
        };

        void execute (const Command& c, kerf::ui::PadTracker& tracker);
        void expect (const Command& c);
        void finishPending (kerf::ui::PadTracker& tracker);
        void fail (const Command& c, const std::string& why);
        int frameArg (const Command& c, size_t i, int fallback) const;

        ResonaApp& app_;
        std::function<float()> outputPeak_;
        std::vector<Command> commands_;
        size_t index_ = 0;
        float sticks_[4] = {};
        int frameCountdown_ = 0;
        int failures_ = 0;
        std::string pendingShot_, pendingStageShot_;
        std::function<const kerf::ui::Canvas*()> stage_;
        enum class Pending { none, button, stickL, stickR } pending_ = Pending::none;
        kerf::ui::Btn pendingButton_ = kerf::ui::Btn::A;
    };

    // The node of a script's name (the web app's ids, without accents): false if there is none.
    bool nodeFromName (const std::string& name, Node& out);
}
