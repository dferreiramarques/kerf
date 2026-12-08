#include "resona/resona_app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <iterator>

#include "draw_util.h"
#include "resona/resona_help.h"
#include "resona/version.h"
#include "theme.h"
#include "utf8.h"

namespace kerf::resona::app
{
    using kerf::ui::Btn;
    using kerf::ui::Canvas;
    using kerf::ui::Pad;
    using kerf::ui::rgb;
    using kerf::ui::withAlpha;
    namespace theme = kerf::ui::theme;

    namespace
    {
        // The order of the nodes for D-pad / L1 R1: along the sound, the input last.
        constexpr Node kOrder[kNodes] = { Node::sala, Node::vida, Node::A, Node::B, Node::voz, Node::grao,
                                          Node::espaco, Node::eco, Node::saida, Node::deriva, Node::entrada };

        // The web app's edges (edgeList()).
        constexpr Node kEdges[][2] = {
            { Node::entrada, Node::sala }, { Node::sala, Node::vida }, { Node::sala, Node::grao }, { Node::sala, Node::voz },
            { Node::vida, Node::A }, { Node::vida, Node::B }, { Node::A, Node::voz }, { Node::B, Node::voz },
            { Node::voz, Node::espaco }, { Node::grao, Node::espaco }, { Node::espaco, Node::eco }, { Node::espaco, Node::saida },
            { Node::eco, Node::saida }, { Node::deriva, Node::A }, { Node::deriva, Node::B },
        };

        constexpr const char* kMenu[] = { "continue", "settings", "snapshots", "help", "check for updates", "reset the map", "quit" };
        constexpr int kMenuItems = 7;
        constexpr int kMenuUpdate = 4;

        // the map on the MAP page
        constexpr int kMapX = 8, kMapY = 30, kMapW = 624, kMapH = 334;
        constexpr int kPanelY = 368;

        float deadzone (float v, float dz) noexcept
        {
            const float a = std::fabs (v);
            if (a <= dz)
                return 0.0f;
            return std::copysign (std::min (1.0f, (a - dz) / (1.0f - dz)), v);
        }

        std::string pct (float v) { return std::to_string ((int) std::lround (v * 100.0f)) + "%"; }
        std::string ms (float s) { return std::to_string ((int) std::lround (s * 1000.0f)) + " ms"; }

        int mapX (float x) noexcept { return kMapX + 18 + (int) std::lround (x * (float) (kMapW - 36)); }
        int mapY (float y) noexcept { return kMapY + 14 + (int) std::lround (y * (float) (kMapH - 28)); }

        void fillCircle (Canvas& c, int cx, int cy, int r, uint32_t col)
        {
            for (int dy = -r; dy <= r; ++dy)
            {
                const int w = (int) std::floor (std::sqrt ((double) (r * r - dy * dy)));
                c.hline (cx - w, cy + dy, 2 * w + 1, col);
            }
        }

        void strokeCircle (Canvas& c, int cx, int cy, int r, uint32_t col)
        {
            int x = r, y = 0, err = 1 - r;
            while (x >= y)
            {
                const int pts[8][2] = { { x, y }, { y, x }, { -y, x }, { -x, y }, { -x, -y }, { -y, -x }, { y, -x }, { x, -y } };
                for (const auto& p : pts)
                    c.plot (cx + p[0], cy + p[1], col);
                ++y;
                if (err < 0)
                    err += 2 * y + 1;
                else
                {
                    --x;
                    err += 2 * (y - x) + 1;
                }
            }
        }

        const char* voicingName (Voicing v)
        {
            switch (v)
            {
                case Voicing::fifth: return "fifths";
                case Voicing::triad: return "triad";
                case Voicing::octave: return "wide octaves";
                case Voicing::unison: return "unison";
            }
            return "?";
        }

        const char* engineLabel (EngineType t)
        {
            switch (t)
            {
                case EngineType::pad: return "pad";
                case EngineType::vocoder: return "vocoder";
                case EngineType::water: return "drops";
                case EngineType::noise: return "noise";
            }
            return "?";
        }

        const char* patternName (ArpPattern p)
        {
            switch (p)
            {
                case ArpPattern::up: return "up";
                case ArpPattern::down: return "down";
                case ArpPattern::updown: return "up and down";
                case ArpPattern::random: return "random";
            }
            return "?";
        }

        const char* rowLabel (int row)
        {
            static const char* const labels[kSetupRows] = { "scale", "root", "voicing", "chords", "tempo", "chord every", "engine A", "engine B",
                                                             "arpeggio", "degrees", "octaves", "pattern", "arp volume", "input", "input gain",
                                                             "channels", "sound out", "screens", "aurora hue", "aurora colour", "reset the map" };
            return labels[std::clamp (row, 0, kSetupRows - 1)];
        }

        constexpr const char* kRoman[7] = { "I", "II", "III", "IV", "V", "VI", "VII" };

        // The nodes' names on screen (their ids, nodeInfo().id, stay those of the web app: files and
        // scripts use them).
        const char* nodeLabel (Node n)
        {
            switch (n)
            {
                case Node::entrada: return "input";
                case Node::sala: return "room";
                case Node::vida: return "life";
                case Node::A: return "A";
                case Node::B: return "B";
                case Node::voz: return "voice";
                case Node::grao: return "grain";
                case Node::espaco: return "space";
                case Node::eco: return "echo";
                case Node::saida: return "out";
                case Node::deriva: return "drift";
            }
            return "?";
        }

        template <typename E>
        E cycle (E v, int delta, int count) noexcept
        {
            return (E) ((((int) v + delta) % count + count) % count);
        }

        // What a node shows: its name, its two pad values and what its place on the map means
        // (the web app's pnode labels and formats).
        struct NodeText
        {
            std::string title, x, y, pos;
        };
    }

    // --------------------------------------------------------------------------- lifetime

    ResonaApp::ResonaApp (ResonaEngine& engine, SampleFifo& fifo, Settings& settings, const SoundState& sound,
                          std::filesystem::path stateFile, std::filesystem::path settingsFile)
        : engine_ (engine), settings_ (settings), sound_ (sound),
          stateFile_ (std::move (stateFile)), settingsFile_ (std::move (settingsFile)), listener_ (fifo)
    {
        derived_ = sound_.map.derive (sound_.p);
    }

    ResonaApp::~ResonaApp()
    {
        listener_.end();
    }

    void ResonaApp::setInputHub (kerf::ui::InputHub* hub)
    {
        listener_.attach (hub);
        if (hub != nullptr)
            listener_.begin (settings_.input, settings_.channels, engine_.sampleRate());
        publish (true);
    }

    Node ResonaApp::nodeAt (int index) noexcept { return kOrder[((index % kNodes) + kNodes) % kNodes]; }

    int ResonaApp::indexOf (Node n) noexcept
    {
        for (int i = 0; i < kNodes; ++i)
            if (kOrder[i] == n)
                return i;
        return 0;
    }

    bool ResonaApp::animating() const noexcept
    {
        return drifting_ || toastLeft_ > 0.0f || quitHeld_ > 0.0f || updateJob_.valid();
    }

    void ResonaApp::say (std::string text, float seconds)
    {
        toast_ = std::move (text);
        toastLeft_ = seconds;
    }

    void ResonaApp::soundChanged()
    {
        saveIn_ = 1.0f;
    }

    void ResonaApp::saveNow()
    {
        if (! stateFile_.empty())
            sound_.save (stateFile_);
        if (! settingsFile_.empty())
        {
            if (listener_.available())
            {
                const std::string id = listener_.sourceId();
                if (! id.empty())
                    settings_.input = id;
                settings_.channels = listener_.chosenChannels();
            }
            settings_.save (settingsFile_);
        }
        saveIn_ = -1.0f;
    }

    // The newest P and D go to the audio thread when they differ from what it has.
    void ResonaApp::publish (bool force)
    {
        derived_ = sound_.map.derive (sound_.p);
        EngineState s;
        s.p = sound_.p;
        s.d = derived_;
        s.inputPresent = listener_.present();
        s.inputTrim = std::pow (10.0f, (float) settings_.inputGainDb / 20.0f);
        if (force || ! everSent_ || std::memcmp (&s, &sent_, sizeof s) != 0)
        {
            engine_.setState (s);
            sent_ = s;
            everSent_ = true;
        }
    }

    // ------------------------------------------------------------------------------ update

    void ResonaApp::update (const Pad& pad, float dt)
    {
        usingKeyboard_ = pad.usingKeyboard;
        if (pad.quit)
            quit_ = true;

        // Select + Start held for a second quits, from anywhere (as in Kerf).
        if (pad.down[(int) Btn::Select] && pad.down[(int) Btn::Start])
        {
            quitHeld_ += dt;
            if (quitHeld_ >= 1.0f)
                quit_ = true;
        }
        else
        {
            quitHeld_ = 0.0f;
        }

        for (auto cmd : pad.commands)
            if (cmd == kerf::ui::KeyCommand::help)
            {
                helpOpen_ = ! helpOpen_;
                menuOpen_ = false;
                snapOpen_ = false;
            }

        const bool chord = pad.down[(int) Btn::Select] && pad.down[(int) Btn::Start];

        if (helpOpen_)
            updateHelp (pad);
        else if (snapOpen_)
            updateSnapshots (pad);
        else if (menuOpen_)
            updateMenu (pad);
        else if (! chord && pad.released[(int) Btn::Start] && ! pad.down[(int) Btn::Select] && pad.held[(int) Btn::Start] < 0.6f)
        {
            menuOpen_ = true;
            menuRow_ = 0;
        }
        else if (! chord && pad.released[(int) Btn::Select] && ! pad.down[(int) Btn::Start] && pad.held[(int) Btn::Select] < 0.6f)
            page_ = page_ == Page::nodes ? Page::setup : Page::nodes;
        else if (page_ == Page::nodes)
            updateNodes (pad, dt);
        else
            updateSetup (pad);

        // The drift moves the ghost; the map's D follows it, as the web app's frame loop does.
        sound_.map.step (sound_.p, dt);
        const auto live = sound_.map.derivaLive(), home = sound_.map.position (Node::deriva);
        drifting_ = derivaVec (sound_.p).m > 0.0f || std::hypot (live[0] - home[0], live[1] - home[1]) > 0.002f;

        listener_.update (dt);
        publish (false);
        pollUpdate();

        if (toastLeft_ > 0.0f)
        {
            toastLeft_ -= dt;
            if (toastLeft_ <= 0.0f)
                toast_.clear();
        }
        if (saveIn_ >= 0.0f)
        {
            saveIn_ -= dt;
            if (saveIn_ < 0.0f)
                saveNow();
        }
    }

    void ResonaApp::updateNodes (const Pad& pad, float dt)
    {
        int index = indexOf (selected_);
        if (pad.repeated[(int) Btn::Up] || pad.repeated[(int) Btn::L1])
            selected_ = nodeAt (index - 1);
        if (pad.repeated[(int) Btn::Down] || pad.repeated[(int) Btn::R1])
            selected_ = nodeAt (index + 1);

        float mod = 1.0f;
        if (pad.down[(int) Btn::L2]) mod *= 0.2f;
        if (pad.down[(int) Btn::R2]) mod *= 3.0f;
        const float dz = settings_.deadzone;
        const float lx = deadzone (pad.lx, dz), ly = deadzone (pad.ly, dz);
        const float rx = deadzone (pad.rx, dz), ry = deadzone (pad.ry, dz);

        // left stick: the XY pad (up = more)
        if (lx != 0.0f || ly != 0.0f)
        {
            auto xy = nodeParams (sound_.p, selected_);
            const float rate = settings_.stickSpeed * mod * dt;
            *xy[0] = std::clamp (*xy[0] + lx * rate, 0.0f, 1.0f);
            *xy[1] = std::clamp (*xy[1] - ly * rate, 0.0f, 1.0f);
            soundChanged();
        }

        // right stick: the node on the map
        if (rx != 0.0f || ry != 0.0f)
        {
            const auto p = sound_.map.position (selected_);
            const float rate = 0.3f * mod * dt;
            sound_.map.setPosition (selected_, p[0] + rx * rate, p[1] + ry * rate);
            soundChanged();
        }

        if (pad.pressed[(int) Btn::A])
        {
            Params& p = sound_.p;
            if (selected_ == Node::A || selected_ == Node::B)
            {
                EngineType& t = selected_ == Node::A ? p.engA : p.engB;
                t = cycle (t, 1, kEngineTypes);
                say (std::string (selected_ == Node::A ? "engine A: " : "engine B: ") + engineLabel (t));
                soundChanged();
            }
            else if (selected_ == Node::entrada)
            {
                p.inOn = ! p.inOn;
                say (p.inOn ? "input on" : "input off");
                soundChanged();
            }
        }
        if (pad.pressed[(int) Btn::X])
        {
            sound_.map.resetPosition (selected_);
            say (std::string (nodeLabel (selected_)) + " back in its place");
            soundChanged();
        }
        if (pad.pressed[(int) Btn::Y])
        {
            sound_.p.arpOn = ! sound_.p.arpOn;
            say (sound_.p.arpOn ? "arpeggio on" : "arpeggio off");
            soundChanged();
        }
    }

    void ResonaApp::updateSetup (const Pad& pad)
    {
        if (pad.repeated[(int) Btn::Up])
            setupRow_ = (setupRow_ + kSetupRows - 1) % kSetupRows;
        if (pad.repeated[(int) Btn::Down])
            setupRow_ = (setupRow_ + 1) % kSetupRows;
        if (pad.repeated[(int) Btn::Left])
            changeSetup (setupRow_, -1);
        if (pad.repeated[(int) Btn::Right])
            changeSetup (setupRow_, 1);
        if (pad.pressed[(int) Btn::L1])
            listener_.chooseSource (-1);
        if (pad.pressed[(int) Btn::R1])
            listener_.chooseSource (1);
        if (pad.pressed[(int) Btn::A])
            pressSetup (setupRow_);
        if (pad.pressed[(int) Btn::B])
            page_ = Page::nodes;
        if (pad.pressed[(int) Btn::Y])
        {
            sound_.p.arpOn = ! sound_.p.arpOn;
            soundChanged();
        }
    }

    void ResonaApp::changeSetup (int row, int delta)
    {
        Params& p = sound_.p;
        switch ((SetupRow) row)
        {
            case SetupRow::scale: p.scale = cycle (p.scale, delta, kScales); break;
            case SetupRow::root: p.root = ((p.root + delta) % 12 + 12) % 12; break;
            case SetupRow::voicing: p.voicing = cycle (p.voicing, delta, kVoicings); break;
            case SetupRow::chords: p.chordFixed = ! p.chordFixed; break;
            case SetupRow::tempo:
                // free, then 40 .. 240 BPM (left from 40 goes back to free)
                if (p.bpm <= 0)
                    p.bpm = delta > 0 ? 120 : 0;
                else
                    p.bpm = p.bpm + delta < kBpmMin ? 0 : std::min (kBpmMax, p.bpm + delta);
                break;
            case SetupRow::chordBars:
            {
                constexpr int n = (int) std::size (kChordBarChoices);
                int at = 2;
                for (int i = 0; i < n; ++i)
                    if (kChordBarChoices[i] == p.chordBars)
                        at = i;
                p.chordBars = kChordBarChoices[std::clamp (at + delta, 0, n - 1)];
                break;
            }
            case SetupRow::inputGain:
                settings_.inputGainDb = std::clamp (settings_.inputGainDb + delta, -12, 30);
                break;
            case SetupRow::engA: p.engA = cycle (p.engA, delta, kEngineTypes); break;
            case SetupRow::engB: p.engB = cycle (p.engB, delta, kEngineTypes); break;
            case SetupRow::arpOn: p.arpOn = ! p.arpOn; break;
            case SetupRow::arpDeg: degreeCursor_ = std::clamp (degreeCursor_ + delta, 0, 6); return;
            case SetupRow::arpOct: p.arpOct = std::clamp (p.arpOct + delta, 1, 3); break;
            case SetupRow::arpPat: p.arpPat = cycle (p.arpPat, delta, kArpPatterns); break;
            case SetupRow::arpVol: p.arpVol = std::clamp (std::round ((p.arpVol + 0.05f * (float) delta) * 20.0f) / 20.0f, 0.0f, 1.0f); break;
            case SetupRow::input: listener_.chooseSource (delta); return;
            case SetupRow::channels: listener_.chooseChannels (delta); soundChanged(); return;
            case SetupRow::audioOut:
            {
                // auto, the system's default, then each output by name
                std::vector<std::string> choices { "auto", "default" };
                choices.insert (choices.end(), audioOutputs_.begin(), audioOutputs_.end());
                int at = 0;
                for (int i = 0; i < (int) choices.size(); ++i)
                    if (choices[(size_t) i] == settings_.audioOut)
                        at = i;
                const int n = (int) choices.size();
                settings_.audioOut = choices[(size_t) (((at + delta) % n + n) % n)];
                audioOutChanged_ = true;
                break;
            }
            case SetupRow::screens:
                // with HDMI on: the TV with the controls in a panel, or the controls on the
                // handheld's own screen (stage = dual, lcd_out.h). Read when Resona starts.
                settings_.stage = settings_.stage == StageSetting::dual ? StageSetting::automatic : StageSetting::dual;
                say ("restart Resona for this", 3.0f);
                break;
            case SetupRow::stageHue:
                settings_.stageHue = std::clamp (settings_.stageHue + 10 * delta, -180, 180);
                break;
            case SetupRow::stageSat:
                settings_.stageSaturation = std::clamp (settings_.stageSaturation + 10 * delta, 0, 200);
                break;
            case SetupRow::resetMap:
            case SetupRow::count: return;
        }
        soundChanged();
    }

    void ResonaApp::pressSetup (int row)
    {
        Params& p = sound_.p;
        switch ((SetupRow) row)
        {
            case SetupRow::arpOn: p.arpOn = ! p.arpOn; break;
            case SetupRow::arpDeg:
            {
                auto deg = p.arpDeg;
                deg[(size_t) degreeCursor_] = ! deg[(size_t) degreeCursor_];
                if (std::none_of (deg.begin(), deg.end(), [] (bool x) { return x; }))
                {
                    say ("the arpeggio needs a degree");
                    return;
                }
                p.arpDeg = deg;
                break;
            }
            case SetupRow::input: listener_.reopen(); return;
            case SetupRow::resetMap:
                sound_.map.resetLayout();
                say ("the map is reset");
                break;
            default:
                changeSetup (row, 1);
                return;
        }
        soundChanged();
    }

    void ResonaApp::updateMenu (const Pad& pad)
    {
        if (pad.repeated[(int) Btn::Up])
            menuRow_ = (menuRow_ + kMenuItems - 1) % kMenuItems;
        if (pad.repeated[(int) Btn::Down])
            menuRow_ = (menuRow_ + 1) % kMenuItems;
        if (pad.pressed[(int) Btn::B] || (pad.released[(int) Btn::Start] && ! pad.down[(int) Btn::Select]))
        {
            menuOpen_ = false;
            return;
        }
        if (pad.pressed[(int) Btn::A] && menuRow_ == kMenuUpdate)
        {
            startUpdate();       // the menu stays: its item tells how it goes
            return;
        }
        if (pad.pressed[(int) Btn::A])
        {
            menuOpen_ = false;
            switch (menuRow_)
            {
                case 1: page_ = Page::setup; break;
                case 2: openSnapshots(); break;
                case 3: helpOpen_ = true; helpPage_ = usingKeyboard_ ? 1 : 0; break;
                case 5: sound_.map.resetLayout(); say ("the map is reset"); soundChanged(); break;
                case 6: quit_ = true; break;
                default: break;
            }
        }
    }

    // -------------------------------------------------------------------------- snapshots

    void ResonaApp::setAudioOutputs (std::vector<std::string> names, std::string playing)
    {
        audioOutputs_ = std::move (names);
        audioPlaying_ = std::move (playing);
    }

    std::filesystem::path ResonaApp::snapshotFile (int slot) const
    {
        if (snapshotFolder_.empty() || slot < 0 || slot >= kSnapshots)
            return {};
        return snapshotFolder_ / ("snapshot-" + std::to_string (slot + 1) + ".txt");
    }

    std::string ResonaApp::snapshotLabel (int slot) const
    {
        const auto file = snapshotFile (slot);
        std::error_code ec;
        if (file.empty() || ! std::filesystem::is_regular_file (file, ec))
            return {};
        const SoundState s = SoundState::load (file);
        std::string t = std::string (noteName (s.p.root)) + " " + scaleName (s.p.scale) + " \xC2\xB7 "
                        + engineLabel (s.p.engA) + " + " + engineLabel (s.p.engB);
        if (s.p.arpOn)
            t += " \xC2\xB7 arp";
        return t;
    }

    bool ResonaApp::saveSnapshot (int slot)
    {
        const auto file = snapshotFile (slot);
        if (file.empty())
            return false;
        std::error_code ec;
        std::filesystem::create_directories (snapshotFolder_, ec);
        return sound_.save (file);
    }

    bool ResonaApp::loadSnapshot (int slot)
    {
        const auto file = snapshotFile (slot);
        std::error_code ec;
        if (file.empty() || ! std::filesystem::is_regular_file (file, ec))
            return false;
        sound_ = SoundState::load (file);
        publish (true);
        soundChanged();          // and it becomes the sound Resona starts with next time
        return true;
    }

    void ResonaApp::openSnapshots()
    {
        if (snapshotFolder_.empty())
        {
            say ("Snapshots are not kept here", 3.0f);
            return;
        }
        for (int i = 0; i < kSnapshots; ++i)
            snapLabels_[i] = snapshotLabel (i);
        snapOpen_ = true;
    }

    void ResonaApp::updateSnapshots (const Pad& pad)
    {
        if (pad.repeated[(int) Btn::Up])
            snapRow_ = (snapRow_ + kSnapshots - 1) % kSnapshots;
        if (pad.repeated[(int) Btn::Down])
            snapRow_ = (snapRow_ + 1) % kSnapshots;
        const std::string n = std::to_string (snapRow_ + 1);

        if (pad.pressed[(int) Btn::X])
        {
            if (saveSnapshot (snapRow_))
            {
                snapLabels_[snapRow_] = snapshotLabel (snapRow_);
                say ("Saved in snapshot " + n);
            }
            else
            {
                say ("Could not save snapshot " + n, 3.0f);
            }
        }
        else if (pad.pressed[(int) Btn::A])
        {
            if (snapLabels_[snapRow_].empty())
                say ("Snapshot " + n + " is empty: X saves here");
            else if (loadSnapshot (snapRow_))
            {
                say ("Snapshot " + n + " loaded");
                snapOpen_ = false;
            }
            else
                say ("Could not read snapshot " + n, 3.0f);
        }
        else if (pad.pressed[(int) Btn::B] || (pad.released[(int) Btn::Start] && ! pad.down[(int) Btn::Select]))
        {
            snapOpen_ = false;
        }
    }

    void ResonaApp::drawSnapshots (Canvas& c)
    {
        const int w = 520, rowH = 28, h = 64 + kSnapshots * rowH, x = (kScreenW - w) / 2, y = (kScreenH - h) / 2;
        c.fillRect (0, 0, kScreenW, kScreenH, withAlpha (theme::bg, 170));
        kerf::ui::drawPanel (c, x, y, w, h, theme::panel, theme::brand);
        c.drawText (x + 14, y + 12, "SNAPSHOTS", theme::brandHi, 1);
        for (int i = 0; i < kSnapshots; ++i)
        {
            const int ry = y + 32 + i * rowH;
            const bool sel = i == snapRow_;
            if (sel)
                c.fillRect (x + 6, ry - 4, w - 12, rowH - 2, theme::panelHi);
            c.drawText (x + 18, ry, std::to_string (i + 1), sel ? theme::brandHi : theme::textDim, 2);
            const bool empty = snapLabels_[i].empty();
            c.drawText (x + 52, ry + 4, empty ? std::string ("empty") : kerf::ui::elide (snapLabels_[i], 54),
                        empty ? theme::textFaint : (sel ? theme::text : theme::textDim), 1);
        }
        c.drawText (x + 14, y + h - 18,
                    usingKeyboard_ ? "Space: load   1: save here   Esc: back" : "A: load   X: save here   B: back",
                    theme::textFaint, 1);
    }

    // ---------------------------------------------------------------------------- updates

    std::string ResonaApp::updateLabel() const
    {
        switch (updateState_)
        {
            case UpdateState::idle:       return kMenu[kMenuUpdate];
            case UpdateState::checking:   return "checking...";
            case UpdateState::available:  return "get Resona " + updateVersion_;
            case UpdateState::installing: return "installing...";
            case UpdateState::upToDate:   return "up to date";
            case UpdateState::offline:    return "offline";
            case UpdateState::failed:     return "update failed";
            case UpdateState::installed:  return "restart for " + updateVersion_;
        }
        return kMenu[kMenuUpdate];
    }

    void ResonaApp::startUpdate()
    {
        if (! updater_)
        {
            say ("Updates are for the handheld package", 3.0f);
            return;
        }
        if (updateJob_.valid())
            return;      // one at a time
        if (updateState_ == UpdateState::installed)
        {
            say ("Quit and start Resona again to use " + updateVersion_, 3.5f);
            return;
        }

        const bool install = updateState_ == UpdateState::available;
        if (install)
            saveNow();   // the sound and the settings are kept before files are replaced
        updateState_ = install ? UpdateState::installing : UpdateState::checking;
        updateJob_ = std::async (std::launch::async, [fn = updater_, install] { return fn (install); });
    }

    void ResonaApp::pollUpdate()
    {
        if (! updateJob_.valid() || updateJob_.wait_for (std::chrono::seconds (0)) != std::future_status::ready)
            return;

        kerf::ui::UpdateResult r = updateJob_.get();
        if (logger_)
            for (const auto& line : r.lines)
                logger_ (line);
        updateVersion_ = r.version;

        using Kind = kerf::ui::UpdateResult::Kind;
        switch (r.kind)
        {
            case Kind::upToDate:
                updateState_ = UpdateState::upToDate;
                say ("Resona " + r.version + " is up to date", 3.0f);
                break;
            case Kind::available:
                updateState_ = UpdateState::available;
                say ("Resona " + r.version + " is out: press A again to get it", 4.0f);
                break;
            case Kind::installed:
                updateState_ = UpdateState::installed;
                say ("Resona " + r.version + " is in place: quit and start it again", 5.0f);
                break;
            case Kind::offline:
                updateState_ = UpdateState::offline;
                say ("No connection to GitHub", 3.0f);
                break;
            case Kind::failed:
                updateState_ = UpdateState::failed;
                say ("Update failed (see resona-log.txt)", 3.5f);
                break;
        }
    }

    void ResonaApp::waitForUpdate()
    {
        if (updateJob_.valid())
            updateJob_.wait();
        pollUpdate();
    }

    void ResonaApp::updateHelp (const Pad& pad)
    {
        if (pad.repeated[(int) Btn::Left] || pad.repeated[(int) Btn::Right])
            helpPage_ = 1 - helpPage_;
        if (pad.pressed[(int) Btn::B] || pad.pressed[(int) Btn::A] || (pad.released[(int) Btn::Start] && ! pad.down[(int) Btn::Select]))
            helpOpen_ = false;
    }

    // ------------------------------------------------------------------------------- draw

    void ResonaApp::draw (Canvas& c)
    {
        c.clear (theme::bg);
        drawHeader (c);
        if (page_ == Page::nodes)
        {
            drawMap (c);
            drawNodePanel (c);
        }
        else
        {
            drawSetup (c);
        }
        drawToast (c);
        if (menuOpen_)
            drawMenu (c);
        if (snapOpen_)
            drawSnapshots (c);
        if (helpOpen_)
            drawHelp (c);
        if (quitHeld_ > 0.0f)
        {
            const int w = (int) std::lround (std::min (1.0f, quitHeld_) * 200.0f);
            kerf::ui::drawPanel (c, 210, 220, 220, 40, theme::panelHi, theme::danger);
            c.drawText (222, 228, "quitting...", theme::text, 1);
            c.fillRect (220, 244, w, 8, theme::danger);
        }
    }

    void ResonaApp::drawHeader (Canvas& c)
    {
        c.fillRect (0, 0, kScreenW, 26, theme::panel);
        c.hline (0, 26, kScreenW, theme::border);
        c.drawText (8, 9, "RESONA", theme::brandHi, 1);

        const auto& st = engine_.status();
        const int rootPc = ((st.chordRootMidi.load (std::memory_order_relaxed) % 12) + 12) % 12;
        char label[16];
        chordLabel (sound_.p.scale, st.chordDegree.load (std::memory_order_relaxed), label, sizeof label);
        int x = c.drawText (66, 5, noteName (rootPc), theme::text, 2) + 10;
        const bool follows = st.followsRoom.load (std::memory_order_relaxed);
        std::string sub = sound_.p.chordFixed
            ? std::string ("fixed \xC2\xB7 ") + noteName (sound_.p.root) + " " + scaleName (sound_.p.scale)
            : std::string ("degree ") + label + " \xC2\xB7 " + noteName (sound_.p.root) + " " + scaleName (sound_.p.scale)
                  + " \xC2\xB7 " + (follows ? "follows the room" : "a life of its own");
        if (sound_.p.bpm > 0)
            sub += " \xC2\xB7 " + std::to_string (sound_.p.bpm) + " BPM";
        c.drawText (x, 9, sub, theme::textDim, 1);

        kerf::ui::drawPill (c, 482, 5, 34, 16, "MAP", page_ == Page::nodes);
        kerf::ui::drawPill (c, 520, 5, 90, 16, "SETTINGS", page_ == Page::setup);
        c.drawText (616, 9, usingKeyboard_ ? "3" : "", theme::textFaint, 1);
    }

    void ResonaApp::drawMap (Canvas& c)
    {
        c.fillRect (kMapX, kMapY, kMapW, kMapH, rgb (16, 17, 29));
        c.strokeRect (kMapX, kMapY, kMapW, kMapH, theme::border);

        // the character's corners (the drift takes the sound towards one of them)
        c.drawText (kMapX + 4, kMapY + 4, "pcm", theme::textFaint, 1);
        c.drawText (kMapX + kMapW - 4 - Canvas::textWidth ("fm", 1), kMapY + 4, "fm", theme::textFaint, 1);
        c.drawText (kMapX + 4, kMapY + kMapH - 12, "grain", theme::textFaint, 1);
        c.drawText (kMapX + kMapW - 4 - Canvas::textWidth ("noise", 1), kMapY + kMapH - 12, "noise", theme::textFaint, 1);

        const Constellation& m = sound_.map;
        for (const auto& e : kEdges)
        {
            const auto a = m.position (e[0]), b = m.position (e[1]);
            const bool lit = e[0] == selected_ || e[1] == selected_;
            c.line (mapX (a[0]), mapY (a[1]), mapX (b[0]), mapY (b[1]), lit ? theme::waveDim : theme::border);
        }

        for (int i = 0; i < kNodes; ++i)
        {
            const Node n = (Node) i;
            const auto p = m.position (n);
            const int x = mapX (p[0]), y = mapY (p[1]);
            const bool sel = n == selected_;
            const bool off = n == Node::entrada && ! sound_.p.inOn;
            uint32_t fill = n == Node::entrada ? theme::ok : (n == Node::deriva ? theme::startCol : theme::brand);
            if (off)
                fill = theme::textFaint;
            if (sel)
            {
                strokeCircle (c, x, y, 11, theme::brandHi);
                strokeCircle (c, x, y, 12, theme::brandHi);
            }
            fillCircle (c, x, y, 6, fill);
            std::string name = nodeLabel (n);
            if (n == Node::A || n == Node::B)
                name += std::string (" \xC2\xB7 ") + engineLabel (n == Node::A ? sound_.p.engA : sound_.p.engB);
            const int tw = Canvas::textWidth (name, 1);
            const int tx = std::clamp (x - tw / 2, kMapX + 2, kMapX + kMapW - tw - 2);
            const int ty = y + 10 + 4 <= kMapY + kMapH - 10 ? y + 12 : y - 22;
            c.drawText (tx, ty, name, sel ? theme::text : theme::textDim, 1);
        }

        // the drift's ghost (over the nodes: it may pass right over one)
        if (drifting_)
        {
            const auto home = m.position (Node::deriva), live = m.derivaLive();
            const int gx = mapX (live[0]), gy = mapY (live[1]);
            c.line (mapX (home[0]), mapY (home[1]), gx, gy, withAlpha (theme::startCol, 110));
            strokeCircle (c, gx, gy, 7, theme::startCol);
            fillCircle (c, gx, gy, 3, theme::startCol);
        }
    }

    void ResonaApp::drawNodePanel (Canvas& c)
    {
        const Params& p = sound_.p;
        const Derived& d = derived_;
        const Node n = selected_;
        NodeText t;
        auto xy = nodeParams (const_cast<Params&> (p), n);
        const float vx = *xy[0], vy = *xy[1];

        switch (n)
        {
            case Node::sala: t = { "room", "follow " + pct (vx), "breathe " + pct (vy), "the centre of listening" }; break;
            case Node::vida:
            {
                static const char* const sp[4] = { "slow", "medium", "fast", "rapid" };
                t = { "life", std::string ("speed ") + sp[std::min (3, (int) std::floor (vx * 4.0f))], "arpeggio " + pct (vy),
                      "pulse " + ms (beatUnit (p.speed)) };
                break;
            }
            case Node::A: t = { std::string ("A \xC2\xB7 ") + engineLabel (p.engA), "brightness " + pct (vx), "level " + pct (vy),
                                std::to_string (d.stepsA) + " pulses \xC2\xB7 " + ms (d.beatA) }; break;
            case Node::B: t = { std::string ("B \xC2\xB7 ") + engineLabel (p.engB), "brightness " + pct (vx), "level " + pct (vy),
                                std::to_string (d.stepsB) + " pulses \xC2\xB7 " + ms (d.beatB) }; break;
            case Node::voz: t = { "voice", "vocoder " + pct (vx), "drone " + pct (vy), "articulation " + pct ((d.vocLP - 5.0f) / 40.0f) }; break;
            case Node::grao:
            {
                char mem[32];
                std::snprintf (mem, sizeof mem, "memory %.1f s", d.grainBack);
                t = { "grain", "size " + ms (sizeSec (vx)), "texture " + pct (vy), mem };
                break;
            }
            case Node::espaco: t = { "space", "chorus " + pct (vx), "reverb " + pct (vy), "pre-delay " + ms (d.predelay) }; break;
            case Node::eco: t = { "echo", "time \xC3\x97" + std::to_string (delaySteps (vx)) + " pulse", "mix " + pct (vy), ms (d.delay) }; break;
            case Node::saida: t = { "out", "raw-synth " + pct (vx), "volume " + pct (vy), "" }; break;
            case Node::deriva:
            {
                const DerivaVec v = derivaVec (p);
                static const char* const dir[8] = { "E", "NE", "N", "NW", "W", "SW", "S", "SE" };
                std::string where = "still";
                if (v.m > 0.0f)
                {
                    const float a = std::atan2 (-v.dy, v.dx);
                    where = dir[((int) std::lround (a / (kPi / 4.0f)) + 8) % 8];
                }
                std::string chars;
                const std::pair<const char*, float> cs[4] = { { "pcm", d.charPcm }, { "fm", d.charFm }, { "grain", d.charGrain }, { "noise", d.charNoise } };
                std::pair<const char*, float> sorted[4] = { cs[0], cs[1], cs[2], cs[3] };
                std::sort (std::begin (sorted), std::end (sorted), [] (const auto& a, const auto& b) { return a.second > b.second; });
                for (const auto& s : sorted)
                    if (s.second > 0.05f)
                        chars += (chars.empty() ? "" : " \xC2\xB7 ") + std::string (s.first) + " " + pct (s.second);
                t = { "drift", "direction " + where, "speed " + pct (v.m), chars.empty() ? "clean" : chars };
                break;
            }
            case Node::entrada:
            {
                const int pan = (int) std::lround ((vx * 2.0f - 1.0f) * 100.0f);
                const std::string ps = pan == 0 ? "C" : (pan < 0 ? "L" + std::to_string (-pan) : "R" + std::to_string (pan));
                const float g = std::pow (vy * 2.0f, 2.0f);
                char gs[24];
                if (g < 0.001f)
                    std::snprintf (gs, sizeof gs, "-inf dB");
                else
                    std::snprintf (gs, sizeof gs, "%s%.0f dB", g >= 1.0f ? "+" : "", 20.0 * std::log10 (g));
                t = { "input", "pan " + ps, std::string ("gain ") + gs, p.inOn ? "send " + pct (d.send) : "off" };
                break;
            }
        }

        const int y0 = kPanelY;
        kerf::ui::drawPanel (c, 0, y0, kScreenW, kScreenH - y0, theme::panel, theme::border);

        // the XY pad
        const int px = 10, py = y0 + 8, ps = 92;
        c.fillRect (px, py, ps, ps, theme::bg);
        c.strokeRect (px, py, ps, ps, theme::border);
        c.hline (px + 1, py + ps / 2, ps - 2, theme::panelHi);
        c.vline (px + ps / 2, py + 1, ps - 2, theme::panelHi);
        const int dx = px + 2 + (int) std::lround (vx * (float) (ps - 5)), dy = py + 2 + (int) std::lround ((1.0f - vy) * (float) (ps - 5));
        if (n == Node::deriva)
            c.line (px + ps / 2, py + ps / 2, dx, dy, theme::startCol);
        fillCircle (c, dx, dy, 3, theme::startCol);

        const int tx = px + ps + 14;
        c.drawText (tx, y0 + 8, t.title, theme::text, 2);
        c.drawText (tx, y0 + 32, "X  " + t.x, theme::startCol, 1);
        c.drawText (tx, y0 + 46, "Y  " + t.y, theme::startCol, 1);
        if (! t.pos.empty())
            c.drawText (tx, y0 + 62, t.pos, theme::endCol, 1);

        // the input and the output, on the right
        const auto& st = engine_.status();
        const int rx = 452;
        std::string in = listener_.present() ? listener_.sourceName() : "the seed";
        in = kerf::ui::elide (in, 16);
        c.drawText (rx, y0 + 10, "hears: " + in, sound_.p.inOn ? theme::textDim : theme::textFaint, 1);
        auto meter = [&] (int y, const char* name, float v, uint32_t col) {
            c.drawText (rx, y, name, theme::textFaint, 1);
            const int segs = std::clamp ((int) std::lround (std::sqrt (std::clamp (v, 0.0f, 1.0f)) * 12.0f), 0, 12);
            for (int s = 0; s < 12; ++s)
                c.fillRect (rx + 32 + s * 11, y, 9, 8, s < segs ? col : theme::panelHi);
        };
        meter (y0 + 26, "in", st.inLevel.load (std::memory_order_relaxed), theme::ok);
        meter (y0 + 40, "out", st.outPeak.load (std::memory_order_relaxed), theme::brandHi);
        c.drawText (rx, y0 + 56, std::string ("arpeggio ") + (p.arpOn ? "on" : "off"), p.arpOn ? theme::textDim : theme::textFaint, 1);

        const char* hint = usingKeyboard_
            ? "ZXCV: XY  NM,.: move  Space: action  1: reset  2: arpeggio  F1"
            : "L: XY  R: move  A: action  X: reset  Y: arpeggio  START: menu";
        c.drawText (tx, kScreenH - 14, hint, theme::textFaint, 1);
    }

    std::string ResonaApp::setupValue (int row) const
    {
        const Params& p = sound_.p;
        switch ((SetupRow) row)
        {
            case SetupRow::scale: return scaleName (p.scale);
            case SetupRow::root: return noteName (p.root);
            case SetupRow::voicing: return p.chordFixed ? std::string ("(degrees)") : std::string (voicingName (p.voicing));
            case SetupRow::chords: return p.chordFixed ? "fixed" : "wander";
            case SetupRow::tempo: return p.bpm > 0 ? std::to_string (p.bpm) + " BPM" : std::string ("free");
            case SetupRow::chordBars:
                if (p.chordFixed)
                    return "never (fixed)";
                if (p.bpm <= 0)
                    return "5-18 s (free)";
                return std::to_string (p.chordBars) + (p.chordBars == 1 ? " bar" : " bars");
            case SetupRow::inputGain:
                return (settings_.inputGainDb > 0 ? "+" : "") + std::to_string (settings_.inputGainDb) + " dB";
            case SetupRow::engA: return engineLabel (p.engA);
            case SetupRow::engB: return engineLabel (p.engB);
            case SetupRow::arpOn: return p.arpOn ? "on" : "off";
            case SetupRow::arpDeg: return {};
            case SetupRow::arpOct: return std::to_string (p.arpOct);
            case SetupRow::arpPat: return patternName (p.arpPat);
            case SetupRow::arpVol: return pct (p.arpVol);
            case SetupRow::input:
            {
                if (! listener_.available())
                    return "none";
                const std::string name = listener_.sourceName();
                return name.empty() ? std::string ("none") : name;
            }
            case SetupRow::channels:
            {
                const std::string l = listener_.channelsLabel();
                return l.empty() ? std::string ("-") : l;
            }
            case SetupRow::stageHue:
                return settings_.stageHue == 0 ? std::string ("as made")
                                               : (settings_.stageHue > 0 ? "+" : "") + std::to_string (settings_.stageHue) + "\xC2\xB0";
            case SetupRow::stageSat: return std::to_string (settings_.stageSaturation) + "%";
            case SetupRow::screens:
                return settings_.stage == StageSetting::dual ? std::string ("TV + handheld") : std::string ("TV only");
            case SetupRow::audioOut:
                if (settings_.audioOut == "auto")
                    return audioPlaying_.empty() ? std::string ("auto (not HDMI)") : "auto: " + audioPlaying_;
                if (settings_.audioOut == "default")
                    return "system default";
                return settings_.audioOut;
            case SetupRow::resetMap: return "A";
            case SetupRow::count: break;
        }
        return {};
    }

    void ResonaApp::drawSetup (Canvas& c)
    {
        const int rowH = 24, y0 = 32;
        if (setupRow_ < setupTop_)
            setupTop_ = setupRow_;
        if (setupRow_ >= setupTop_ + kSetupVisible)
            setupTop_ = setupRow_ - kSetupVisible + 1;
        setupTop_ = std::clamp (setupTop_, 0, std::max (0, kSetupRows - kSetupVisible));
        for (int r = setupTop_; r < std::min (kSetupRows, setupTop_ + kSetupVisible); ++r)
        {
            const int y = y0 + (r - setupTop_) * rowH;
            const bool sel = r == setupRow_;
            if (sel)
                c.fillRect (4, y - 3, kScreenW - 8, rowH - 2, theme::panelHi);
            c.drawText (14, y, rowLabel (r), sel ? theme::text : theme::textDim, 2);

            if (r == (int) SetupRow::arpDeg)
            {
                for (int k = 0; k < 7; ++k)
                {
                    const int bx = 330 + k * 42;
                    const bool on = sound_.p.arpDeg[(size_t) k];
                    c.fillRect (bx, y - 2, 38, 19, on ? theme::brand : theme::bg);
                    c.strokeRect (bx, y - 2, 38, 19, sel && k == degreeCursor_ ? theme::startCol : theme::border);
                    const int w = Canvas::textWidth (kRoman[k], 1);
                    c.drawText (bx + (38 - w) / 2, y + 4, kRoman[k], on ? rgb (255, 255, 255) : theme::textDim, 1);
                }
                continue;
            }

            std::string v = setupValue (r);
            v = kerf::ui::elide (v, 18);
            const int vw = Canvas::textWidth (v, 2);
            const int vx = 600 - vw;
            c.drawText (vx, y, v, sel ? theme::text : theme::textDim, 2);
            if (sel && r != (int) SetupRow::resetMap)
            {
                kerf::ui::arrowLeft (c, vx - 14, y + 3, theme::brandHi);
                kerf::ui::arrowRight (c, 610, y + 3, theme::brandHi);
            }
        }

        // more rows above or below: a small arrow at the right edge
        if (setupTop_ > 0)
            c.fillTriangle (624, y0 + 8, 634, y0 + 8, 629, y0 + 2, theme::textDim);
        if (setupTop_ + kSetupVisible < kSetupRows)
            c.fillTriangle (624, y0 + (kSetupVisible - 1) * rowH + 6, 634, y0 + (kSetupVisible - 1) * rowH + 6, 629, y0 + (kSetupVisible - 1) * rowH + 12, theme::textDim);

        const int yb = y0 + kSetupVisible * rowH + 4;
        c.hline (0, yb, kScreenW, theme::border);
        c.drawText (14, yb + 8, listener_.available() ? listener_.statusText() : "No audio inputs: Resona listens to its seed.",
                    theme::textDim, 1);
        c.drawText (14, yb + 24,
                    usingKeyboard_ ? "Arrows: row / change   Space: toggle   Q/R: input   Esc: back   Tab: menu"
                                   : "D-PAD: row / change   A: toggle   L1/R1: input   B: back   START: menu",
                    theme::textFaint, 1);
        char ver[48];
        std::snprintf (ver, sizeof ver, "Resona %s", kResonaVersion);
        c.drawText (kScreenW - 8 - Canvas::textWidth (ver, 1), yb + 8, ver, theme::textFaint, 1);
    }

    void ResonaApp::drawToast (Canvas& c)
    {
        if (toast_.empty())
            return;
        const int w = Canvas::textWidth (toast_, 1) + 24;
        const int x = (kScreenW - w) / 2, y = 40;
        kerf::ui::drawPanel (c, x, y, w, 22, theme::panelHi, theme::brand);
        c.drawText (x + 12, y + 7, toast_, theme::text, 1);
    }

    void ResonaApp::drawMenu (Canvas& c)
    {
        const int w = 300, h = 40 + kMenuItems * 30, x = (kScreenW - w) / 2, y = (kScreenH - h) / 2;
        c.fillRect (0, 0, kScreenW, kScreenH, withAlpha (theme::bg, 170));
        kerf::ui::drawPanel (c, x, y, w, h, theme::panel, theme::brand);
        char title[48];
        std::snprintf (title, sizeof title, "RESONA %s", kResonaVersion);
        c.drawText (x + 14, y + 12, title, theme::brandHi, 1);
        for (int i = 0; i < kMenuItems; ++i)
        {
            const int ry = y + 34 + i * 30;
            if (i == menuRow_)
                c.fillRect (x + 6, ry - 4, w - 12, 26, theme::panelHi);
            c.drawText (x + 18, ry, i == kMenuUpdate ? updateLabel() : std::string (kMenu[i]), i == menuRow_ ? theme::text : theme::textDim, 2);
        }
    }

    void ResonaApp::drawHelp (Canvas& c)
    {
        const auto& page = resonaHelpPage (helpPage_);
        c.fillRect (0, 0, kScreenW, kScreenH, theme::bg);
        c.drawText (12, 8, page.title, theme::brandHi, 2);
        char pg[16];
        std::snprintf (pg, sizeof pg, "%d/%d", helpPage_ + 1, kResonaHelpPages);
        c.drawText (kScreenW - 12 - Canvas::textWidth (pg, 1), 12, pg, theme::textFaint, 1);
        for (int i = 0; i < page.rowCount; ++i)
        {
            const auto& row = page.rows[i];
            uint32_t col = theme::text;
            switch (row.tone)
            {
                case kerf::ui::HelpTone::start: col = theme::startCol; break;
                case kerf::ui::HelpTone::end: col = theme::endCol; break;
                case kerf::ui::HelpTone::dim: col = theme::textDim; break;
                case kerf::ui::HelpTone::page: col = theme::brandHi; break;
                case kerf::ui::HelpTone::normal: break;
            }
            const int y = 36 + i * 27;
            c.drawText (8, y, row.keys, col, 2);
            c.drawText (8 + 16 * (kerf::ui::kHelpKeyChars + 1), y, row.what, row.tone == kerf::ui::HelpTone::dim ? theme::textDim : theme::text, 2);
        }
        c.drawText (8, kScreenH - 14, page.note, theme::textDim, 1);
    }
}
