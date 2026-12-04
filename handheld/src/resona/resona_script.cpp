#include "resona/resona_script.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace kerf::resona::app
{
    using kerf::ui::Btn;
    using kerf::ui::PadTracker;

    namespace
    {
        const char* const kNodeNames[kNodes] = { "entrada", "sala", "vida", "A", "B", "voz", "grao", "espaco", "eco", "saida", "deriva" };

        std::string num (double v)
        {
            char b[32];
            std::snprintf (b, sizeof b, "%.3f", v);
            return b;
        }
    }

    bool nodeFromName (const std::string& name, Node& out)
    {
        for (int i = 0; i < kNodes; ++i)
            if (name == kNodeNames[i] || name == nodeInfo ((Node) i).id)
            {
                out = (Node) i;
                return true;
            }
        return false;
    }

    ResonaScript::ResonaScript (ResonaApp& app, std::function<float()> outputPeak)
        : app_ (app), outputPeak_ (std::move (outputPeak)) {}

    bool ResonaScript::parse (const std::string& text, std::string& error)
    {
        commands_.clear();
        index_ = 0;
        std::istringstream in (text);
        std::string line;
        int lineNo = 0;
        while (std::getline (in, line))
        {
            ++lineNo;
            const auto hash = line.find ('#');
            if (hash != std::string::npos)
                line.erase (hash);
            if (! line.empty() && line.back() == '\r')
                line.pop_back();
            std::istringstream words (line);
            Command c;
            c.line = lineNo;
            if (! (words >> c.name))
                continue;
            std::string w;
            while (words >> w)
                c.args.push_back (w);

            static const char* const known[] = { "frames", "wait", "press", "hold", "release", "stick", "stickset", "command",
                                                  "keyboard", "gamepad", "shot", "stageshot", "expect", "print" };
            if (std::none_of (std::begin (known), std::end (known), [&] (const char* k) { return c.name == k; }))
            {
                error = "line " + std::to_string (lineNo) + ": unknown command '" + c.name + "'";
                return false;
            }
            commands_.push_back (std::move (c));
        }
        return true;
    }

    int ResonaScript::frameArg (const Command& c, size_t i, int fallback) const
    {
        return i < c.args.size() ? std::max (1, std::atoi (c.args[i].c_str())) : fallback;
    }

    void ResonaScript::fail (const Command& c, const std::string& why)
    {
        ++failures_;
        std::fprintf (stderr, "script line %d: FAILED %s %s: %s\n", c.line, c.name.c_str(), c.args.empty() ? "" : c.args[0].c_str(), why.c_str());
    }

    void ResonaScript::finishPending (PadTracker& tracker)
    {
        switch (pending_)
        {
            case Pending::button:
                // The release gets a frame of its own: the app sees it before the next command
                // (an expectation, or a second press of the same button).
                tracker.setButton (pendingButton_, false, PadTracker::Source::script);
                pending_ = Pending::none;
                frameCountdown_ = 1;
                return;
            case Pending::stickL:
            case Pending::stickR:
            {
                const int k = pending_ == Pending::stickL ? 0 : 2;
                sticks_[k] = sticks_[k + 1] = 0.0f;
                tracker.setSticks (sticks_[0], sticks_[1], sticks_[2], sticks_[3], PadTracker::Source::script);
                break;
            }
            case Pending::none: break;
        }
        pending_ = Pending::none;
    }

    void ResonaScript::beforeFrame (PadTracker& tracker)
    {
        if (frameCountdown_ > 0)
        {
            if (--frameCountdown_ > 0)
                return;
            finishPending (tracker);
        }
        while (index_ < commands_.size() && frameCountdown_ == 0)
            execute (commands_[index_++], tracker);
    }

    void ResonaScript::afterFrame (const kerf::ui::Canvas& canvas)
    {
        if (! pendingShot_.empty())
        {
            if (! canvas.savePng (pendingShot_))
                std::fprintf (stderr, "could not write screenshot %s\n", pendingShot_.c_str());
            pendingShot_.clear();
        }
        if (! pendingStageShot_.empty())
        {
            const kerf::ui::Canvas* stage = stage_ ? stage_() : nullptr;
            if (stage == nullptr)
                std::fprintf (stderr, "stageshot %s: there is no stage\n", pendingStageShot_.c_str());
            else if (! stage->savePng (pendingStageShot_))
                std::fprintf (stderr, "could not write screenshot %s\n", pendingStageShot_.c_str());
            pendingStageShot_.clear();
        }
    }

    void ResonaScript::execute (const Command& c, PadTracker& tracker)
    {
        const auto arg = [&] (size_t i) { return i < c.args.size() ? c.args[i] : std::string(); };

        if (c.name == "frames")
            frameCountdown_ = frameArg (c, 0, 1);
        else if (c.name == "wait")
            frameCountdown_ = std::max (1, (int) std::lround (std::atof (arg (0).c_str()) * 60.0));
        else if (c.name == "press" || c.name == "hold" || c.name == "release")
        {
            Btn b;
            if (! kerf::ui::btnFromName (arg (0), b))
            {
                fail (c, "unknown button");
                return;
            }
            tracker.setButton (b, c.name != "release", PadTracker::Source::script);
            if (c.name == "press")
            {
                pending_ = Pending::button;
                pendingButton_ = b;
                frameCountdown_ = frameArg (c, 1, 4);
            }
        }
        else if (c.name == "stick" || c.name == "stickset")
        {
            const bool left = arg (0) == "l" || arg (0) == "L";
            sticks_[left ? 0 : 2] = (float) std::atof (arg (1).c_str());
            sticks_[left ? 1 : 3] = (float) std::atof (arg (2).c_str());
            tracker.setSticks (sticks_[0], sticks_[1], sticks_[2], sticks_[3], PadTracker::Source::script);
            if (c.name == "stick")
            {
                pending_ = left ? Pending::stickL : Pending::stickR;
                frameCountdown_ = frameArg (c, 3, 30);
            }
        }
        else if (c.name == "command")
        {
            if (arg (0) == "help")
                tracker.command (kerf::ui::KeyCommand::help);
            else
                fail (c, "unknown command");
        }
        else if (c.name == "keyboard")
        {
            tracker.setKeyAxis (0, 0);
            tracker.pianoKey (-1, false);
        }
        else if (c.name == "gamepad")
        {
            tracker.setSticks (0.5f, 0, 0, 0, PadTracker::Source::gamepad);
            tracker.setSticks (0, 0, 0, 0, PadTracker::Source::gamepad);
        }
        else if (c.name == "shot")
        {
            pendingShot_ = arg (0);
            frameCountdown_ = 1;
        }
        else if (c.name == "stageshot")
        {
            pendingStageShot_ = arg (0);
            frameCountdown_ = 1;
        }
        else if (c.name == "expect")
            expect (c);
        else if (c.name == "print")
        {
            const Params& p = app_.params();
            if (arg (0) == "params")
            {
                static const char* const names[] = { "drywet", "volume", "lvlA", "lvlB", "brightA", "brightB", "react", "drone", "move", "speed",
                                                      "envsens", "dvx", "dvy", "snap", "texture", "size", "reverb", "chorus", "delay", "dtime",
                                                      "arpVol", "inGx", "inGy", "arpOn", "inOn", "scale", "root", "engA", "engB" };
                for (const char* n : names)
                {
                    float v = 0;
                    paramByName (p, n, v);
                    std::printf ("%s=%s ", n, num (v).c_str());
                }
                std::printf ("\n");
            }
            else
            {
                const auto& st = app_.engine().status();
                std::printf ("page=%s node=%s listening=%s seconds=%.2f chords=%u notes=%u grains=%d voices=%d\n",
                             app_.page() == Page::nodes ? "nodes" : "setup", kNodeNames[(int) app_.selected()],
                             app_.listening() ? "yes" : "no", st.seconds.load(), (unsigned) st.chords.load(),
                             (unsigned) (st.notes[0].load() + st.notes[1].load()), st.grains.load(), st.voices.load());
            }
        }
    }

    void ResonaScript::expect (const Command& c)
    {
        const auto arg = [&] (size_t i) { return i < c.args.size() ? c.args[i] : std::string(); };
        const std::string what = arg (0), want = arg (1);
        const auto yes = [&] (const std::string& s) { return s == "yes" || s == "open" || s == "on" || s == "some"; };

        if (what == "page")
        {
            const std::string got = app_.page() == Page::nodes ? "nodes" : "setup";
            if (got != want)
                fail (c, "the page is " + got + ", wanted " + want);
        }
        else if (what == "node")
        {
            Node n;
            if (! nodeFromName (want, n))
                fail (c, "unknown node " + want);
            else if (n != app_.selected())
                fail (c, std::string ("the selected node is ") + kNodeNames[(int) app_.selected()]);
        }
        else if (what == "row")
        {
            if (app_.setupRow() + 1 != std::atoi (want.c_str()))
                fail (c, "the row is " + std::to_string (app_.setupRow() + 1));
        }
        else if (what == "menu" || what == "help")
        {
            const bool open = what == "menu" ? app_.menuOpen() : app_.helpOpen();
            if (open != yes (want))
                fail (c, what + (open ? " is open" : " is closed"));
        }
        else if (what == "toast")
        {
            std::string text;
            for (size_t i = 1; i < c.args.size(); ++i)
                text += (i > 1 ? " " : "") + c.args[i];
            if (app_.toast().find (text) == std::string::npos)
                fail (c, "the message is '" + app_.toast() + "'");
        }
        else if (what == "param")
        {
            float got = 0;
            const float tol = c.args.size() > 3 ? (float) std::atof (arg (3).c_str()) : 0.001f;
            if (! paramByName (app_.params(), want, got))
                fail (c, "unknown parameter");
            else if (std::fabs (got - (float) std::atof (arg (2).c_str())) > tol)
                fail (c, want + " is " + num (got) + ", wanted " + arg (2));
        }
        else if (what == "pos" || what == "moved")
        {
            Node n;
            if (! nodeFromName (want, n))
            {
                fail (c, "unknown node " + want);
                return;
            }
            const auto p = app_.map().position (n);
            if (what == "pos")
            {
                const float tol = c.args.size() > 4 ? (float) std::atof (arg (4).c_str()) : 0.01f;
                if (std::fabs (p[0] - (float) std::atof (arg (2).c_str())) > tol || std::fabs (p[1] - (float) std::atof (arg (3).c_str())) > tol)
                    fail (c, "the node is at " + num (p[0]) + " " + num (p[1]));
            }
            else
            {
                const bool moved = std::fabs (p[0] - nodeInfo (n).defX) > 0.002f || std::fabs (p[1] - nodeInfo (n).defY) > 0.002f;
                if (moved != yes (arg (2)))
                    fail (c, moved ? "the node has moved" : "the node is in its place");
            }
        }
        else if (what == "stage")
        {
            const bool shown = stage_ && stage_() != nullptr;
            if (shown != yes (want))
                fail (c, shown ? "the stage is shown" : "there is no stage");
        }
        else if (what == "listening")
        {
            if (app_.listening() != yes (want))
                fail (c, app_.listening() ? "an input is running" : "no input is running (the seed is listened to)");
        }
        else if (what == "input" || what == "channels")
        {
            std::string text;
            for (size_t i = 1; i < c.args.size(); ++i)
                text += (i > 1 ? " " : "") + c.args[i];
            const std::string got = what == "input" ? app_.listener().sourceName() : app_.listener().channelsLabel();
            if (got.find (text) == std::string::npos)
                fail (c, what + " is '" + got + "'");
        }
        else if (what == "sound")
        {
            const float peak = outputPeak_ ? outputPeak_() : 0.0f;
            if ((peak > 0.001f) != yes (want))
                fail (c, "the output's peak is " + num (peak));
        }
        else if (what == "notes")
        {
            const auto& st = app_.engine().status();
            const unsigned n = st.notes[0].load() + st.notes[1].load();
            if ((n > 0) != yes (want))
                fail (c, std::to_string (n) + " notes have played");
        }
        else
        {
            fail (c, "unknown expectation");
        }
    }
}
