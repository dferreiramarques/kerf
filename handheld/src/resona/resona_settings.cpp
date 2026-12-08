#include "resona/resona_settings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace kerf::resona::app
{
    using kerf::ui::Btn;
    using kerf::ui::kBtnCount;

    namespace
    {
        std::string trim (const std::string& s)
        {
            size_t a = 0, b = s.size();
            while (a < b && std::isspace ((unsigned char) s[a])) ++a;
            while (b > a && std::isspace ((unsigned char) s[b - 1])) --b;
            return s.substr (a, b - a);
        }

        bool parseInt (const std::string& v, int& out)
        {
            char* end = nullptr;
            const long n = std::strtol (v.c_str(), &end, 10);
            if (end == v.c_str() || *end != '\0') return false;
            out = (int) std::clamp<long> (n, -1000000, 1000000);
            return true;
        }

        bool parseFloat (const std::string& v, float& out)
        {
            char* end = nullptr;
            const double d = std::strtod (v.c_str(), &end);
            if (end == v.c_str() || *end != '\0' || ! std::isfinite (d)) return false;
            out = (float) d;
            return true;
        }

        bool parseBool (const std::string& v, bool& out)
        {
            if (v == "1" || v == "true" || v == "yes" || v == "on") { out = true; return true; }
            if (v == "0" || v == "false" || v == "no" || v == "off") { out = false; return true; }
            return false;
        }

        // Calls fn(key, value) for each "key = value" line; `keepHash` keys keep a '#' in their value.
        template <typename Fn>
        void eachLine (const std::string& text, std::initializer_list<const char*> keepHash, Fn fn)
        {
            std::istringstream in (text);
            std::string line;
            while (std::getline (in, line))
            {
                const auto eq = line.find ('=');
                if (eq == std::string::npos || trim (line).rfind ('#', 0) == 0)
                    continue;
                const std::string key = trim (line.substr (0, eq));
                std::string value = line.substr (eq + 1);
                if (std::none_of (keepHash.begin(), keepHash.end(), [&] (const char* k) { return key == k; }))
                {
                    const auto hash = value.find ('#');
                    if (hash != std::string::npos)
                        value.erase (hash);
                }
                fn (key, trim (value));
            }
        }

        void cleanName (std::string& name)
        {
            name.erase (std::remove_if (name.begin(), name.end(), [] (unsigned char ch) { return ch < 0x20; }), name.end());
            if (name.size() > 200)
                name.resize (200);
        }

        // The pad values of P, by the names the web app gives them.
        struct FloatKey { const char* name; float Params::* field; };
        const FloatKey kFloats[] = {
            { "drywet", &Params::drywet }, { "volume", &Params::volume }, { "lvlA", &Params::lvlA }, { "lvlB", &Params::lvlB },
            { "brightA", &Params::brightA }, { "brightB", &Params::brightB }, { "react", &Params::react }, { "drone", &Params::drone },
            { "move", &Params::move }, { "speed", &Params::speed }, { "envsens", &Params::envsens }, { "dvx", &Params::dvx },
            { "dvy", &Params::dvy }, { "snap", &Params::snap }, { "texture", &Params::texture }, { "size", &Params::size },
            { "reverb", &Params::reverb }, { "chorus", &Params::chorus }, { "delay", &Params::delay }, { "dtime", &Params::dtime },
            { "arpVol", &Params::arpVol }, { "inGx", &Params::inGx }, { "inGy", &Params::inGy },
        };

        // node ids without accents, as the web app's ids are
        const char* const kNodeKeys[kNodes] = { "entrada", "sala", "vida", "A", "B", "voz", "grao", "espaco", "eco", "saida", "deriva" };
    }

    // ------------------------------------------------------------------------------ settings

    void Settings::sanitize()
    {
        audioBuffer = std::clamp (audioBuffer, 64, 4096);
        audioRate = (audioRate == 44100 || audioRate == 32000) ? audioRate : 48000;
        stickSpeed = std::clamp (stickSpeed, 0.1f, 2.0f);
        deadzone = std::clamp (deadzone, 0.05f, 0.6f);
        windowScale = std::clamp (windowScale, 1, 4);
        panelSeconds = std::clamp (panelSeconds, 0, 600);
        stageHue = std::clamp (stageHue, -180, 180);
        stageSaturation = std::clamp (stageSaturation, 0, 200);
        inputGainDb = std::clamp (inputGainDb, -12, 30);
        cleanName (input);
        cleanName (channels);
        for (auto& a : joyAxis) a = std::clamp (a, 0, 31);
        for (auto& b : joyButton) b = std::clamp (b, -1, 63);
    }

    std::string Settings::serialize() const
    {
        std::ostringstream o;
        o << "# Resona settings. Edit while the program is closed. The sound itself is in resona-state.txt.\n";
        o << "audio_buffer = " << audioBuffer << "   # frames per audio block\n";
        o << "audio_rate = " << audioRate << "   # 48000, 44100 or 32000\n";
        o << "audio_out = " << audioOut << "\n";
        o << "usb_audio = " << (usbAudio ? 1 : 0) << "   # 1 = read USB microphones that the system has no driver for\n";
        o << "input = " << input << "\n";
        o << "input_channels = " << channels << "\n";
        o << "swap_ab = " << (swapAB ? 1 : 0) << "\n";
        o << "swap_xy = " << (swapXY ? 1 : 0) << "\n";
        o << "stick_speed = " << stickSpeed << "   # pad values per second at full stick\n";
        o << "deadzone = " << deadzone << "\n";
        o << "fullscreen = " << (fullscreen ? 1 : 0) << "\n";
        o << "window_scale = " << windowScale << "\n";
        o << "power_save = " << (powerSave ? 1 : 0) << "   # 1 = fewer frames when nothing moves on screen (saves battery)\n";
        o << "stage = " << (stage == StageSetting::off ? "off" : (stage == StageSetting::window ? "window" : (stage == StageSetting::dual ? "dual" : "auto")))
          << "   # the picture for an external screen (HDMI): auto, dual (muOS: the controls on the handheld's screen, a try), window (a second window on a PC) or off\n";
        o << "stage_hue = " << stageHue << "   # HDMI stage: turn its colours round the colour wheel, degrees (-180 .. 180)\n";
        o << "stage_saturation = " << stageSaturation << "   # HDMI stage: colour strength in percent (0 grey, 100 as made, 200)\n";
        o << "input_gain = " << inputGainDb << "   # the input's gain before everything, dB (-12 .. 30)\n";
        o << "panel_seconds = " << panelSeconds << "   # HDMI only: hide the controls on the big screen after this many quiet seconds (0 = never)\n";
        o << "joy_axis_lx = " << joyAxis[0] << "\n";
        o << "joy_axis_ly = " << joyAxis[1] << "\n";
        o << "joy_axis_rx = " << joyAxis[2] << "\n";
        o << "joy_axis_ry = " << joyAxis[3] << "\n";
        for (int i = 0; i < kBtnCount; ++i)
            o << "joy_btn_" << kerf::ui::btnName ((Btn) i) << " = " << joyButton[i] << "\n";
        return o.str();
    }

    Settings Settings::parse (const std::string& text)
    {
        Settings s;
        eachLine (text, { "input", "input_channels", "audio_out" }, [&] (const std::string& key, const std::string& value) {
            int i; float f; bool b;
            if (key == "audio_buffer" && parseInt (value, i)) s.audioBuffer = i;
            else if (key == "audio_rate" && parseInt (value, i)) s.audioRate = i;
            else if (key == "usb_audio" && parseBool (value, b)) s.usbAudio = b;
            else if (key == "input") s.input = value;
            else if (key == "audio_out") s.audioOut = value.empty() ? std::string ("auto") : value;
            else if (key == "input_channels") s.channels = value;
            else if (key == "swap_ab" && parseBool (value, b)) s.swapAB = b;
            else if (key == "swap_xy" && parseBool (value, b)) s.swapXY = b;
            else if (key == "stick_speed" && parseFloat (value, f)) s.stickSpeed = f;
            else if (key == "deadzone" && parseFloat (value, f)) s.deadzone = f;
            else if (key == "fullscreen" && parseBool (value, b)) s.fullscreen = b;
            else if (key == "window_scale" && parseInt (value, i)) s.windowScale = i;
            else if (key == "power_save" && parseBool (value, b)) s.powerSave = b;
            else if (key == "stage") s.stage = value == "off" ? StageSetting::off : (value == "window" ? StageSetting::window : (value == "dual" ? StageSetting::dual : StageSetting::automatic));
            else if (key == "panel_seconds" && parseInt (value, i)) s.panelSeconds = i;
            else if (key == "stage_hue" && parseInt (value, i)) s.stageHue = i;
            else if (key == "stage_saturation" && parseInt (value, i)) s.stageSaturation = i;
            else if (key == "input_gain" && parseInt (value, i)) s.inputGainDb = i;
            else if (key == "joy_axis_lx" && parseInt (value, i)) s.joyAxis[0] = i;
            else if (key == "joy_axis_ly" && parseInt (value, i)) s.joyAxis[1] = i;
            else if (key == "joy_axis_rx" && parseInt (value, i)) s.joyAxis[2] = i;
            else if (key == "joy_axis_ry" && parseInt (value, i)) s.joyAxis[3] = i;
            else if (key.rfind ("joy_btn_", 0) == 0 && parseInt (value, i))
            {
                Btn which;
                if (kerf::ui::btnFromName (key.substr (8), which))
                    s.joyButton[(int) which] = i;
            }
        });
        s.sanitize();
        return s;
    }

    Settings Settings::load (const std::filesystem::path& file) { return parse (loadText (file)); }
    bool Settings::save (const std::filesystem::path& file) const { return saveText (file, serialize()); }

    kerf::ui::Config Settings::padConfig() const
    {
        kerf::ui::Config c;
        c.swapAB = swapAB;
        c.swapXY = swapXY;
        c.stickSpeed = stickSpeed;
        c.deadzone = deadzone;
        c.fullscreen = fullscreen;
        c.windowScale = windowScale;
        c.powerSave = powerSave;
        c.usbAudio = usbAudio;
        std::copy (std::begin (joyAxis), std::end (joyAxis), std::begin (c.joyAxis));
        std::copy (std::begin (joyButton), std::end (joyButton), std::begin (c.joyButton));
        return c;
    }

    // ---------------------------------------------------------------------------------- sound

    std::string SoundState::serialize() const
    {
        std::ostringstream o;
        o << "# Resona's sound, saved by the program (P of the web app and the map).\n";
        for (const auto& f : kFloats)
            o << f.name << " = " << p.*f.field << "\n";
        o << "scale = " << (int) p.scale << "\n";
        o << "root = " << p.root << "\n";
        o << "voicing = " << (int) p.voicing << "\n";
        o << "engA = " << (int) p.engA << "\n";
        o << "engB = " << (int) p.engB << "\n";
        o << "arpDeg = ";
        for (bool on : p.arpDeg)
            o << (on ? '1' : '0');
        o << "\n";
        o << "arpOct = " << p.arpOct << "\n";
        o << "arpPat = " << (int) p.arpPat << "\n";
        o << "arpOn = " << (p.arpOn ? 1 : 0) << "\n";
        o << "inOn = " << (p.inOn ? 1 : 0) << "\n";
        o << "chordFixed = " << (p.chordFixed ? 1 : 0) << "\n";
        o << "bpm = " << p.bpm << "\n";
        o << "chordBars = " << p.chordBars << "\n";
        for (int n = 0; n < kNodes; ++n)
        {
            const auto pos = map.position ((Node) n);
            o << "pos_" << kNodeKeys[n] << " = " << pos[0] << " " << pos[1] << "\n";
        }
        return o.str();
    }

    SoundState SoundState::parse (const std::string& text)
    {
        SoundState s;
        eachLine (text, {}, [&] (const std::string& key, const std::string& value) {
            int i; float f; bool b;
            for (const auto& k : kFloats)
                if (key == k.name && parseFloat (value, f))
                {
                    s.p.*k.field = std::clamp (f, 0.0f, 1.0f);
                    return;
                }
            if (key == "scale" && parseInt (value, i)) s.p.scale = (Scale) std::clamp (i, 0, (int) Scale::wholeTone);
            else if (key == "root" && parseInt (value, i)) s.p.root = ((i % 12) + 12) % 12;
            else if (key == "voicing" && parseInt (value, i)) s.p.voicing = (Voicing) std::clamp (i, 0, (int) Voicing::unison);
            else if (key == "engA" && parseInt (value, i)) s.p.engA = (EngineType) std::clamp (i, 0, (int) EngineType::noise);
            else if (key == "engB" && parseInt (value, i)) s.p.engB = (EngineType) std::clamp (i, 0, (int) EngineType::noise);
            else if (key == "arpOct" && parseInt (value, i)) s.p.arpOct = std::clamp (i, 1, 3);
            else if (key == "arpPat" && parseInt (value, i)) s.p.arpPat = (ArpPattern) std::clamp (i, 0, (int) ArpPattern::random);
            else if (key == "arpOn" && parseBool (value, b)) s.p.arpOn = b;
            else if (key == "inOn" && parseBool (value, b)) s.p.inOn = b;
            else if (key == "chordFixed" && parseBool (value, b)) s.p.chordFixed = b;
            else if (key == "bpm" && parseInt (value, i)) s.p.bpm = i <= 0 ? 0 : std::clamp (i, kBpmMin, kBpmMax);
            else if (key == "chordBars" && parseInt (value, i))
            {
                for (int c : kChordBarChoices)
                    if (c == i)
                        s.p.chordBars = i;
            }
            else if (key == "arpDeg" && value.size() == s.p.arpDeg.size())
            {
                std::array<bool, 7> deg {};
                for (size_t k = 0; k < deg.size(); ++k)
                    deg[k] = value[k] == '1';
                if (std::any_of (deg.begin(), deg.end(), [] (bool x) { return x; }))   // at least one degree
                    s.p.arpDeg = deg;
            }
            else if (key.rfind ("pos_", 0) == 0)
            {
                for (int n = 0; n < kNodes; ++n)
                    if (key.substr (4) == kNodeKeys[n])
                    {
                        std::istringstream xy (value);
                        float x, y;
                        if (xy >> x >> y && std::isfinite (x) && std::isfinite (y))
                            s.map.setPosition ((Node) n, x, y);
                    }
            }
        });
        return s;
    }

    SoundState SoundState::load (const std::filesystem::path& file) { return parse (loadText (file)); }
    bool SoundState::save (const std::filesystem::path& file) const { return saveText (file, serialize()); }

    bool paramByName (const Params& p, const std::string& name, float& out)
    {
        for (const auto& k : kFloats)
            if (name == k.name)
            {
                out = p.*k.field;
                return true;
            }
        if (name == "arpOn") out = p.arpOn ? 1.0f : 0.0f;
        else if (name == "inOn") out = p.inOn ? 1.0f : 0.0f;
        else if (name == "scale") out = (float) (int) p.scale;
        else if (name == "root") out = (float) p.root;
        else if (name == "voicing") out = (float) (int) p.voicing;
        else if (name == "engA") out = (float) (int) p.engA;
        else if (name == "engB") out = (float) (int) p.engB;
        else if (name == "arpOct") out = (float) p.arpOct;
        else if (name == "arpPat") out = (float) (int) p.arpPat;
        else if (name == "chordFixed") out = p.chordFixed ? 1.0f : 0.0f;
        else if (name == "bpm") out = (float) p.bpm;
        else if (name == "chordBars") out = (float) p.chordBars;
        else return false;
        return true;
    }

    // ---------------------------------------------------------------------------------- files

    std::string loadText (const std::filesystem::path& file)
    {
        std::ifstream in (file, std::ios::binary);
        if (! in)
            return {};
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    bool saveText (const std::filesystem::path& file, const std::string& text)
    {
        std::filesystem::path part = file;
        part += ".tmp";
        {
            std::ofstream out (part, std::ios::binary | std::ios::trunc);
            if (! out)
                return false;
            out << text;
            out.flush();
            if (! out)
            {
                out.close();
                std::error_code ec;
                std::filesystem::remove (part, ec);
                return false;
            }
        }
        std::error_code ec;
        std::filesystem::rename (part, file, ec);
        if (ec)
        {
            std::filesystem::remove (part, ec);
            return false;
        }
        return true;
    }
}
