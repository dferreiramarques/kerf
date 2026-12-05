// Resona for handhelds: the SDL2 host. It opens the window, the sound device, the pads and the
// audio inputs (the same ones Kerf's Record page reads), and runs ResonaApp.
//
//   resona [options]
//
// The app never touches SDL: it draws into a Canvas and reads a Pad (see resona_headless.cpp).
// The audio callback renders ResonaEngine with what the input sent (a lock-free FIFO the UI
// thread fills once a frame); with no input the engine listens to its internal seed.

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

#include "audio_input.h"
#include "canvas.h"
#include "fake_input.h"
#include "idle_inhibit.h"
#include "input.h"
#include "path_util.h"
#include "resona/lcd_out.h"
#include "resona/resona_app.h"
#include "resona/resona_script.h"
#include "resona/stage.h"
#include "resona/version.h"
#include "sdl_audio_input.h"
#include "sdl_input.h"
#include "updater.h"
#include "usb_audio_input.h"

namespace fs = std::filesystem;
using namespace kerf;
using namespace kerf::resona;
using namespace kerf::resona::app;
using kerf::ui::Canvas;
using kerf::ui::Pad;
using kerf::ui::PadTracker;

namespace
{
    std::FILE* gLog = nullptr;
    std::string gProgramName = "resona.aarch64";   // the program's file name, for the updater

    void logLine (const char* fmt, ...)
    {
        char line[512];
        va_list args;
        va_start (args, fmt);
        std::vsnprintf (line, sizeof line, fmt, args);
        va_end (args);
        std::fprintf (stderr, "%s\n", line);
        if (gLog != nullptr)
        {
            std::fprintf (gLog, "%s\n", line);
            std::fflush (gLog);
        }
    }

    void logText (const std::string& line) { logLine ("%s", line.substr (0, 500).c_str()); }

    void fatal (const std::string& message)
    {
        logLine ("ERROR: %s", message.c_str());
        SDL_ShowSimpleMessageBox (SDL_MESSAGEBOX_ERROR, "Resona", message.c_str(), nullptr);
    }

    struct Options
    {
        std::string configPath, statePath, scriptPath, stage;
        int fullscreen = -1, scale = 0;
        long maxFrames = 0;
        bool help = false, version = false, noAudio = false, noInput = false, fakeInput = false;
    };

    void printUsage()
    {
        std::printf ("Resona %s - ambient resynthesis for handhelds\n\n"
                     "usage: resona [options]\n\n"
                     "  --fullscreen, --windowed   override the setting in resona.cfg\n"
                     "  --scale N                  window size = 640x480 times N (1-4)\n"
                     "  --config FILE              settings (default: resona.cfg next to the program)\n"
                     "  --state FILE               the sound (default: resona-state.txt next to the program)\n"
                     "  --script FILE              run a test script instead of waiting for input\n"
                     "  --stage auto|window|off    the picture for an external screen (default: stage in resona.cfg)\n"
                     "  --frames-max N             quit after N frames\n"
                     "  --no-audio                 do not open the sound device\n"
                     "  --no-input                 no microphones: Resona listens to its seed\n"
                     "  --fake-input               pretend audio inputs (as kerf --fake-input)\n"
                     "  --version, --help\n",
                     kResonaVersion);
    }

    bool parseArgs (int argc, char** argv, Options& o, std::string& error)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::string a = argv[i];
            auto value = [&] (std::string& dst) -> bool {
                if (i + 1 >= argc) { error = "missing value after " + a; return false; }
                dst = argv[++i];
                return true;
            };
            std::string v;
            if (a == "--fullscreen") o.fullscreen = 1;
            else if (a == "--windowed") o.fullscreen = 0;
            else if (a == "--scale") { if (! value (v)) return false; o.scale = std::atoi (v.c_str()); }
            else if (a == "--config") { if (! value (o.configPath)) return false; }
            else if (a == "--state") { if (! value (o.statePath)) return false; }
            else if (a == "--script") { if (! value (o.scriptPath)) return false; }
            else if (a == "--stage") { if (! value (o.stage)) return false; }
            else if (a == "--frames-max") { if (! value (v)) return false; o.maxFrames = std::atol (v.c_str()); }
            else if (a == "--no-audio") o.noAudio = true;
            else if (a == "--no-input") o.noInput = true;
            else if (a == "--fake-input") o.fakeInput = true;
            else if (a == "--help" || a == "-h") o.help = true;
            else if (a == "--version") o.version = true;
            else { error = "unknown option " + a; return false; }
        }
        return true;
    }

    // ------------------------------------------------------------------------------- audio

    struct AudioLink
    {
        ResonaEngine* engine = nullptr;
        SampleFifo* fifo = nullptr;
        std::vector<float> input;       // sized before the device starts
        int prefill = 2048;
        // what the callback costs, for the log: performance-counter ticks spent and frames made,
        // and the worst callback as a share of the time its audio lasts (in 1/1000)
        std::atomic<uint64_t> busyTicks { 0 }, frames { 0 };
        std::atomic<int> worstPermille { 0 };
        double ticksPerFrame = 0.0;     // performance-counter ticks per audio frame
    };

    void SDLCALL audioCallback (void* userdata, Uint8* stream, int length)
    {
        auto* link = static_cast<AudioLink*> (userdata);
        const Uint64 began = SDL_GetPerformanceCounter();
        float* out = reinterpret_cast<float*> (stream);
        int frames = length / (int) (2 * sizeof (float));
        const int total = frames;
        // SDL keeps to the size it was opened with; a longer request is rendered in pieces.
        while (frames > 0)
        {
            const int n = std::min (frames, (int) link->input.size());
            link->fifo->readPrimed (link->input.data(), n, link->prefill);
            link->engine->render (out, n, link->input.data());     // flushes denormals itself
            out += 2 * n;
            frames -= n;
        }
        const Uint64 spent = SDL_GetPerformanceCounter() - began;
        link->busyTicks.fetch_add (spent, std::memory_order_relaxed);
        link->frames.fetch_add ((uint64_t) total, std::memory_order_relaxed);
        if (total > 0 && link->ticksPerFrame > 0.0)
        {
            const int permille = (int) (1000.0 * (double) spent / (link->ticksPerFrame * total));
            if (permille > link->worstPermille.load (std::memory_order_relaxed))
                link->worstPermille.store (permille, std::memory_order_relaxed);
        }
    }

    // The sound outputs SDL lists (on muOS: ALSA's), by name.
    std::vector<std::string> audioOutputs()
    {
        std::vector<std::string> names;
        const int n = SDL_GetNumAudioDevices (0);
        for (int i = 0; i < n; ++i)
            if (const char* name = SDL_GetAudioDeviceName (i, 0))
                names.emplace_back (name);
        return names;
    }

    bool containsWord (std::string text, const char* word)
    {
        for (auto& ch : text)
            ch = (char) std::tolower ((unsigned char) ch);
        return text.find (word) != std::string::npos;
    }

    // Which output `want` (resona.cfg's audio_out) means: "" for the system's default. "auto" takes a
    // USB output if there is one, else the first that does not say HDMI (muOS's HDMI sound is
    // distorted on the RG35XX H), else the default.
    std::string pickOutput (const std::string& want, const std::vector<std::string>& outs)
    {
        if (want == "default")
            return {};
        if (want != "auto")
        {
            for (const auto& o : outs)
                if (o == want)
                    return o;
            return {};      // not there now (unplugged): the default
        }
        for (const auto& o : outs)
            if (containsWord (o, "usb") && ! containsWord (o, "hdmi"))
                return o;
        for (const auto& o : outs)
            if (! containsWord (o, "hdmi"))
                return o;
        return {};
    }

    struct AudioDevice
    {
        SDL_AudioDeviceID id = 0;
        int rate = 48000, frames = 512;
        ~AudioDevice() { if (id != 0) SDL_CloseAudioDevice (id); }
    };

    // ------------------------------------------------------------------------------- video

    struct Video
    {
        SDL_Window* window = nullptr;
        SDL_Renderer* renderer = nullptr;
        SDL_Texture* texture = nullptr;
        ~Video()
        {
            if (texture != nullptr) SDL_DestroyTexture (texture);
            if (renderer != nullptr) SDL_DestroyRenderer (renderer);
            if (window != nullptr) SDL_DestroyWindow (window);
        }
    };

    // `display`: the screen the controls go on (the handheld's own when another one is plugged in).
    bool openVideo (Video& v, bool fullscreen, int scale, int display)
    {
        SDL_Rect usable;
        if (! fullscreen && SDL_GetDisplayUsableBounds (display, &usable) == 0 && usable.w > 0)
            scale = std::min (scale, std::max (1, std::min ((usable.w - 40) / kScreenW, (usable.h - 60) / kScreenH)));
        Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        v.window = SDL_CreateWindow ("Resona", (int) SDL_WINDOWPOS_CENTERED_DISPLAY (display), (int) SDL_WINDOWPOS_CENTERED_DISPLAY (display),
                                     kScreenW * scale, kScreenH * scale, flags);
        if (v.window == nullptr)
        {
            fatal (std::string ("Could not open a window: ") + SDL_GetError());
            return false;
        }
        SDL_SetHint (SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
        for (Uint32 f : { (Uint32) (SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC), (Uint32) SDL_RENDERER_ACCELERATED, (Uint32) SDL_RENDERER_SOFTWARE })
            if ((v.renderer = SDL_CreateRenderer (v.window, -1, f)) != nullptr)
                break;
        if (v.renderer == nullptr)
        {
            fatal (std::string ("Could not create a renderer: ") + SDL_GetError());
            return false;
        }
        SDL_RenderSetLogicalSize (v.renderer, kScreenW, kScreenH);
        SDL_RenderSetIntegerScale (v.renderer, SDL_TRUE);
        v.texture = SDL_CreateTexture (v.renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, kScreenW, kScreenH);
        if (v.texture == nullptr)
        {
            fatal (std::string ("Could not create the screen texture: ") + SDL_GetError());
            return false;
        }
        SDL_ShowCursor (fullscreen ? SDL_DISABLE : SDL_ENABLE);
        return true;
    }

    // ------------------------------------------------------------------------------- the stage
    //
    // The picture for an external screen (stage.h). planStage() says where it goes; StageHost opens
    // and closes what that needs: a window of its own on the other screen (or, on a PC asked for
    // it, a second window), or, when the big screen is the only one (HDMI took the place of the
    // handheld's), the stage over the whole of it with the controls in a panel on top. Screens
    // coming and going are noticed (SDL's display events, and a look every two seconds).
    // Only SDL 2.0.5 functions are used, as in the rest of the program: the firmware's SDL may be old.

    std::vector<ScreenSize> screens()
    {
        std::vector<ScreenSize> out;
        const int n = SDL_GetNumVideoDisplays();
        for (int i = 0; i < n; ++i)
        {
            SDL_DisplayMode m;
            if (SDL_GetDesktopDisplayMode (i, &m) == 0)
                out.push_back ({ m.w, m.h });
        }
        return out;
    }

    std::string describe (const std::vector<ScreenSize>& list)
    {
        std::string t;
        for (const auto& d : list)
            t += (t.empty() ? "" : " + ") + std::to_string (d.w) + "x" + std::to_string (d.h);
        return t.empty() ? std::string ("none") : t;
    }

    struct StageHost
    {
        StagePlan plan;
        SDL_Window* window = nullptr;          // its own window (otherScreen, window)
        SDL_Renderer* renderer = nullptr;      // that window's, or the controls' one (inset)
        SDL_Texture* texture = nullptr;        // the background (sky, smoke, glows)
        SDL_Texture* lights = nullptr;         // the sharp lights, added on top
        StageRenderer art { (uint32_t) SDL_GetTicks() | 1u };
        int outW = 0, outH = 0;
        double sinceDraw = 1.0;
        bool closedByHand = false;             // its window was closed: not again until the screens change

        ~StageHost() { close(); }

        bool shown() const noexcept { return plan.mode != StageMode::none && texture != nullptr; }

        void close()
        {
            if (texture != nullptr) SDL_DestroyTexture (texture);
            if (lights != nullptr) SDL_DestroyTexture (lights);
            if (window != nullptr)
            {
                if (renderer != nullptr) SDL_DestroyRenderer (renderer);
                SDL_DestroyWindow (window);
            }
            texture = nullptr;
            lights = nullptr;
            renderer = nullptr;
            window = nullptr;
            plan = {};
            outW = outH = 0;
        }

        // the texture follows the size of what it is drawn on
        bool fitTexture()
        {
            int w = 0, h = 0;
            if (renderer == nullptr || SDL_GetRendererOutputSize (renderer, &w, &h) != 0 || w <= 0 || h <= 0)
                return false;
            if (texture != nullptr && w == outW && h == outH)
                return true;
            outW = w;
            outH = h;
            art.setShape (w, h);
            if (texture != nullptr)
                SDL_DestroyTexture (texture);
            if (lights != nullptr)
                SDL_DestroyTexture (lights);
            SDL_SetHint (SDL_HINT_RENDER_SCALE_QUALITY, "linear");      // the stage is soft: scaled smoothly
            texture = SDL_CreateTexture (renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, art.background().width(), art.background().height());
            lights = SDL_CreateTexture (renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, art.lights().width(), art.lights().height());
            SDL_SetHint (SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
            if (lights != nullptr)
                SDL_SetTextureBlendMode (lights, SDL_BLENDMODE_ADD);   // black adds nothing
            sinceDraw = 1.0;
            return texture != nullptr && lights != nullptr;
        }
    };

    void controlsOnDisplay (Video& video, int display, bool fullscreen)
    {
        if (SDL_GetWindowDisplayIndex (video.window) == display)
            return;
        // a fullscreen window keeps to its screen: out of fullscreen, moved, back in
        if (fullscreen)
            SDL_SetWindowFullscreen (video.window, 0);
        SDL_SetWindowPosition (video.window, (int) SDL_WINDOWPOS_CENTERED_DISPLAY (display), (int) SDL_WINDOWPOS_CENTERED_DISPLAY (display));
        if (fullscreen)
            SDL_SetWindowFullscreen (video.window, SDL_WINDOW_FULLSCREEN_DESKTOP);
    }

    // Puts things where `plan` says. The controls' renderer is put back as it was first.
    void applyStage (StageHost& stage, Video& video, const StagePlan& plan, bool fullscreen)
    {
        stage.close();
        SDL_RenderSetLogicalSize (video.renderer, kScreenW, kScreenH);
        SDL_RenderSetIntegerScale (video.renderer, SDL_TRUE);
        SDL_SetTextureBlendMode (video.texture, SDL_BLENDMODE_NONE);
        SDL_SetTextureAlphaMod (video.texture, 255);

        if (plan.mode == StageMode::otherScreen || plan.mode == StageMode::window)
        {
            if (plan.mode == StageMode::otherScreen)
                controlsOnDisplay (video, plan.controlsDisplay, fullscreen);
            const bool full = plan.mode == StageMode::otherScreen;
            const int at = full ? (int) SDL_WINDOWPOS_CENTERED_DISPLAY (plan.stageDisplay) : (int) SDL_WINDOWPOS_UNDEFINED;
            stage.window = SDL_CreateWindow ("Resona \xE2\x80\x94 stage", at, at, 960, 540,
                                             SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | (full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
            if (stage.window == nullptr)
            {
                logLine ("stage: cannot open its window: %s", SDL_GetError());
                return;
            }
            for (Uint32 f : { (Uint32) (SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC), (Uint32) SDL_RENDERER_ACCELERATED, (Uint32) SDL_RENDERER_SOFTWARE })
                if ((stage.renderer = SDL_CreateRenderer (stage.window, -1, f)) != nullptr)
                    break;
            if (full)
                SDL_ShowCursor (SDL_DISABLE);
            SDL_RaiseWindow (video.window);     // the controls keep the keyboard
        }
        else if (plan.mode == StageMode::inset)
        {
            stage.renderer = video.renderer;
            SDL_RenderSetLogicalSize (video.renderer, 0, 0);
            SDL_RenderSetIntegerScale (video.renderer, SDL_FALSE);
            SDL_SetTextureBlendMode (video.texture, SDL_BLENDMODE_BLEND);
        }
        else
            return;

        stage.plan = plan;
        if (! stage.fitTexture())
        {
            logLine ("stage: cannot draw on the other screen: %s", SDL_GetError());
            stage.close();
            applyStage (stage, video, {}, fullscreen);
            return;
        }
        logLine ("stage: %s, drawn %dx%d (lights) on %dx%d, shown %dx%d", plan.mode == StageMode::otherScreen ? "on the other screen" : (plan.mode == StageMode::window ? "in a second window" : "full screen, the controls in a panel on it"),
                 stage.art.lights().width(), stage.art.lights().height(), stage.art.background().width(), stage.art.background().height(), stage.outW, stage.outH);
    }

    // ------------------------------------------------------------------------- power save
    //
    // As in Kerf (power_save = 1, the default): 60 frames a second while something moves (a button,
    // a stick, the drift, a message), 30 while an input is open (its sound is read once a frame),
    // 15 after two quiet seconds; a frame whose pixels did not change is not sent to the screen;
    // between quiet frames the input is looked at every 10 ms, so a press is answered at once.

    constexpr double kActiveFps = 60.0, kListeningFps = 30.0, kQuietFps = 15.0, kQuietAfterSeconds = 2.0;

    bool wakeEventQueued (float deadzone)
    {
        SDL_Event events[32];
        SDL_PumpEvents();
        const int n = SDL_PeepEvents (events, 32, SDL_PEEKEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT);
        if (n >= 32)
            return true;
        const int still = (int) (deadzone * 32767.0f);
        for (int i = 0; i < n; ++i)
        {
            const SDL_Event& e = events[i];
            if (e.type == SDL_CONTROLLERAXISMOTION) { if (std::abs ((int) e.caxis.value) > still) return true; }
            else if (e.type == SDL_JOYAXISMOTION) { if (std::abs ((int) e.jaxis.value) > still) return true; }
            else if (e.type != SDL_MOUSEMOTION) return true;
        }
        return false;
    }

    bool padBusy (const Pad& pad, float deadzone)
    {
        if (pad.anyInput || ! pad.commands.empty())
            return true;
        for (int i = 0; i < kerf::ui::kBtnCount; ++i)
            if (pad.down[i])
                return true;
        for (float v : { pad.lx, pad.ly, pad.rx, pad.ry })
            if (std::fabs (v) > deadzone)
                return true;
        return false;
    }

    int runHost (const Options& opt, Settings& settings, const fs::path& configFile, const fs::path& stateFile, const std::string& scriptText)
    {
        if (SDL_InitSubSystem (SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0)
            logLine ("input: game pads are not available: %s", SDL_GetError());
        const fs::path baseDir = configFile.parent_path();
        std::error_code ec;
        if (fs::exists (baseDir / "gamecontrollerdb.txt", ec))
            logLine ("input: gamecontrollerdb.txt: %d mapping(s) added",
                     SDL_GameControllerAddMappingsFromFile (pathToUtf8 (baseDir / "gamecontrollerdb.txt").c_str()));

        // The sound as it was left (scripts start from the defaults).
        SoundState sound = scriptText.empty() ? SoundState::load (stateFile) : SoundState {};

        // ---- audio: the device first, so the engine is prepared at the rate it gives
        auto engine = std::make_unique<ResonaEngine>();
        SampleFifo fifo;
        AudioLink link;
        link.engine = engine.get();
        link.fifo = &fifo;
        AudioDevice audio;
        audio.rate = settings.audioRate;
        audio.frames = settings.audioBuffer;
        std::string audioOutName;           // the output playing ("" = the system's default)

        if (! opt.noAudio)
        {
            if (SDL_InitSubSystem (SDL_INIT_AUDIO) != 0)
                logLine ("audio: cannot start the audio system: %s", SDL_GetError());
            else
            {
                const auto outs = audioOutputs();
                std::string listed;
                for (size_t i = 0; i < outs.size(); ++i)
                    listed += (i > 0 ? " | " : "") + outs[i];
                logLine ("audio: outputs: %s", listed.empty() ? "(none listed)" : listed.c_str());
                audioOutName = pickOutput (settings.audioOut, outs);

                SDL_AudioSpec want, have;
                SDL_zero (want);
                SDL_zero (have);
                want.freq = settings.audioRate;
                want.format = AUDIO_F32SYS;
                want.channels = 2;
                want.samples = (Uint16) settings.audioBuffer;
                want.callback = audioCallback;
                want.userdata = &link;
                audio.id = SDL_OpenAudioDevice (audioOutName.empty() ? nullptr : audioOutName.c_str(), 0, &want, &have,
                                                SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
                if (audio.id == 0 && ! audioOutName.empty())
                {
                    logLine ("audio: cannot open %s (%s): the system's default instead", audioOutName.c_str(), SDL_GetError());
                    audioOutName.clear();
                    audio.id = SDL_OpenAudioDevice (nullptr, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
                }
                if (audio.id == 0)
                    logLine ("audio: cannot open the sound device: %s", SDL_GetError());
                else
                {
                    audio.rate = have.freq;
                    audio.frames = have.samples;
                    link.ticksPerFrame = (double) SDL_GetPerformanceFrequency() / (double) have.freq;
                    logLine ("audio: driver %s, to %s, %d Hz, %d frames per block", SDL_GetCurrentAudioDriver() != nullptr ? SDL_GetCurrentAudioDriver() : "?",
                             audioOutName.empty() ? "the system's default" : audioOutName.c_str(), have.freq, (int) have.samples);
                }
            }
        }

        EngineState initial;
        initial.p = sound.p;
        initial.d = sound.map.derive (sound.p);
        // the reverb's long stages go to a thread of their own, on another core (see convolver.h)
        engine->prepare ((double) audio.rate, (uint32_t) SDL_GetPerformanceCounter() | 1u, initial, true);
        link.input.assign ((size_t) std::max (audio.frames, 256), 0.0f);
        // the cushion between the UI thread (30 frames a second while listening) and the callback
        link.prefill = std::max (2 * audio.frames, audio.rate / 20);
        if (audio.id != 0)
            SDL_PauseAudioDevice (audio.id, 0);

        Video video;
        bool isFullscreen = settings.fullscreen;
        // The screens there are: with a second one (HDMI) the controls go on the handheld's own.
        std::vector<ScreenSize> knownScreens = screens();
        StagePlan plan = planStage (settings.stage, knownScreens, isFullscreen);
        logLine ("screens: %s", describe (knownScreens).c_str());
        // stage = dual (muOS with HDMI on): the controls on the handheld's own screen, the TV only
        // the stage. Set up before SDL opens its window (lcd_out.h).
        LcdOut lcd;
        if (settings.stage == StageSetting::dual && plan.mode == StageMode::inset && scriptText.empty())
            lcd.open (kScreenW, kScreenH, [] (const std::string& line) { logText (line); });
        if (! openVideo (video, isFullscreen, isFullscreen ? 1 : settings.windowScale, plan.mode == StageMode::otherScreen ? plan.controlsDisplay : 0))
            return 1;
        StageHost stage;
        applyStage (stage, video, plan, isFullscreen);

        PadTracker tracker;
        const kerf::ui::Config padCfg = settings.padConfig();
        kerf::ui::SdlInput input (tracker, padCfg);
        input.openExisting();
        if (input.hasPad())
            tracker.preferDevice (PadTracker::Source::gamepad);
        logLine ("input: %d pad(s) found", (int) SDL_NumJoysticks());

        // What Resona can listen to: the inputs of Kerf's Record page.
        kerf::ui::InputHub inputs;
        inputs.setLogger ([] (const std::string& line) { logText (line); });
        if (opt.fakeInput)
            inputs.add (std::make_unique<kerf::ui::FakeInput> (kerf::ui::demoInputs()));
        else if (! opt.noInput)
        {
            if (settings.usbAudio)
                if (auto usb = kerf::ui::makeUsbAudioInput())
                    inputs.add (std::move (usb));
            if (! opt.noAudio)
                inputs.add (kerf::ui::makeSdlAudioInput());
        }

        ResonaApp app (*engine, fifo, settings, sound, scriptText.empty() ? stateFile : fs::path(), scriptText.empty() ? configFile : fs::path());
        app.setLogger ([] (const std::string& line) { logText (line); });
        app.setSnapshotFolder (baseDir / "snapshots");
        if (audio.id != 0)
            app.setAudioOutputs (audioOutputs(), audioOutName.empty() ? std::string ("default") : audioOutName);
        // Start menu > check for updates runs the package's update.sh (only where there is one: the
        // handheld package). Resona.sh says where it is, so the updater can replace it too.
        if (scriptText.empty())
        {
            const char* launcher = std::getenv ("RESONA_LAUNCHER");
            app.setUpdater (kerf::ui::scriptUpdater (baseDir, gProgramName, launcher != nullptr ? launcher : ""));
        }
        app.setInputHub (inputs.empty() ? nullptr : &inputs);

        float lastPeak = 0.0f;
        std::unique_ptr<ResonaScript> runner;
        if (! scriptText.empty())
        {
            runner = std::make_unique<ResonaScript> (app, [&] { return lastPeak; });
            runner->setStage ([&]() -> const Canvas* { return stage.shown() ? &stage.art.picture() : nullptr; });
            std::string err;
            if (! runner->parse (scriptText, err))
            {
                fatal ("Script error: " + err);
                return 2;
            }
        }

        // Resona sounds as long as it runs: muOS must not mute or sleep meanwhile.
        kerf::ui::IdleInhibit idle;
        if (idle.supported() && idle.set (true))
            logLine ("muOS idle (dim, mute, sleep) held off while Resona runs");

        Canvas canvas (kScreenW, kScreenH);
        const Uint64 freq = SDL_GetPerformanceFrequency();
        Uint64 last = SDL_GetPerformanceCounter();
        long frame = 0;
        const bool powerSave = settings.powerSave && ! runner;
        std::vector<uint32_t> shown;
        bool mustPresent = true;
        double quietSince = (double) last / (double) freq;
        double fps = kActiveFps;
        double nextStats = 10.0, started = (double) last / (double) freq, lastStatsAt = 0.0;
        bool replan = false;
        double nextScreenLook = 2.0;
        double lastTouch = started;              // for the controls' panel on a big screen
        Uint64 stageTicks = 0;                   // time spent drawing the stage (for the log)
        int shownAlpha = -1;                     // the panel's opacity on screen now

        while (! app.wantsQuit())
        {
            const Uint64 frameStart = SDL_GetPerformanceCounter();
            SDL_Event e;
            while (SDL_PollEvent (&e))
            {
                if (e.type == SDL_WINDOWEVENT || e.type == SDL_RENDER_TARGETS_RESET || e.type == SDL_RENDER_DEVICE_RESET)
                    mustPresent = true;
                if (e.type == SDL_DISPLAYEVENT)
                    replan = true;
                if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE)
                {
                    // closing the stage's window closes the stage; closing the controls quits
                    if (stage.window != nullptr && e.window.windowID == SDL_GetWindowID (stage.window))
                    {
                        applyStage (stage, video, {}, isFullscreen);
                        stage.closedByHand = true;
                        logLine ("stage: its window was closed");
                    }
                    else
                        tracker.requestQuit();
                    continue;
                }
                if (e.type == SDL_KEYDOWN && e.key.repeat == 0)
                {
                    const bool altEnter = (e.key.keysym.mod & KMOD_ALT) != 0 && e.key.keysym.scancode == SDL_SCANCODE_RETURN;
                    if (e.key.keysym.scancode == SDL_SCANCODE_F11 || altEnter)
                    {
                        isFullscreen = ! isFullscreen;
                        settings.fullscreen = isFullscreen;
                        SDL_SetWindowFullscreen (video.window, isFullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                        SDL_ShowCursor (isFullscreen ? SDL_DISABLE : SDL_ENABLE);
                        mustPresent = true;
                        replan = true;
                        continue;
                    }
                }
                input.handleEvent (e);
            }

            if (runner)
                runner->beforeFrame (tracker);
            const Uint64 now = SDL_GetPerformanceCounter();
            const float dt = runner ? 1.0f / 60.0f : (float) std::min (0.25, (double) (now - last) / (double) freq);
            last = now;

            const Pad pad = tracker.frame (dt);
            app.update (pad, dt);

            // SETTINGS > sound out: the sound goes on from another output, at the same rate (SDL
            // converts if the output wants another), so the engine is not touched.
            if (app.takeAudioOutChange() && audio.id != 0)
            {
                const auto outs = audioOutputs();
                const std::string name = pickOutput (app.settings().audioOut, outs);
                SDL_AudioSpec want, have;
                SDL_zero (want);
                SDL_zero (have);
                want.freq = audio.rate;
                want.format = AUDIO_F32SYS;
                want.channels = 2;
                want.samples = (Uint16) audio.frames;
                want.callback = audioCallback;
                want.userdata = &link;
                SDL_CloseAudioDevice (audio.id);
                audio.id = SDL_OpenAudioDevice (name.empty() ? nullptr : name.c_str(), 0, &want, &have, 0);
                if (audio.id == 0 && ! name.empty())
                    audio.id = SDL_OpenAudioDevice (nullptr, 0, &want, &have, 0);
                audioOutName = audio.id != 0 && ! name.empty() ? name : std::string();
                if (audio.id != 0)
                    SDL_PauseAudioDevice (audio.id, 0);
                logLine ("audio: now to %s (%s)", audioOutName.empty() ? "the system's default" : audioOutName.c_str(),
                         audio.id != 0 ? "playing" : SDL_GetError());
                app.setAudioOutputs (outs, audioOutName.empty() ? std::string ("default") : audioOutName);
            }
            lastPeak = engine->status().outPeak.load (std::memory_order_relaxed);
            app.draw (canvas);
            if (runner)
                runner->afterFrame (canvas);

            // The screens: looked at when SDL says they changed, after F11, and every two seconds.
            const double clock = (double) SDL_GetPerformanceCounter() / (double) freq - started;
            if (clock >= nextScreenLook)
            {
                nextScreenLook = clock + 2.0;
                replan = true;
            }
            if (replan)
            {
                replan = false;
                const auto nowScreens = screens();
                if (nowScreens != knownScreens)
                {
                    logLine ("screens: %s", describe (nowScreens).c_str());
                    knownScreens = nowScreens;
                    stage.closedByHand = false;
                }
                StagePlan want = planStage (settings.stage, knownScreens, isFullscreen);
                if (stage.closedByHand)
                    want = {};
                if (want.mode != stage.plan.mode || want.controlsDisplay != stage.plan.controlsDisplay || want.stageDisplay != stage.plan.stageDisplay)
                {
                    applyStage (stage, video, want, isFullscreen);
                    mustPresent = true;
                    if (lcd.active() && want.mode != StageMode::inset)
                    {
                        lcd.close();
                        logLine ("two screens: off (the screens changed)");
                    }
                }
                else if (stage.shown())
                    stage.fitTexture();                 // its window may have changed size
            }

            // The stage: 30 frames a second while it is shown.
            bool stageFrame = false;
            if (stage.shown())
            {
                stage.sinceDraw += dt;
                if (stage.sinceDraw >= 1.0 / 30.0 - 0.002)
                {
                    const Uint64 t0 = SDL_GetPerformanceCounter();
                    stage.art.frame (stageViewOf (app), (float) std::min (stage.sinceDraw, 0.1));
                    stage.sinceDraw = 0.0;
                    SDL_UpdateTexture (stage.texture, nullptr, stage.art.background().pixels(), stage.art.background().pitchBytes());
                    SDL_UpdateTexture (stage.lights, nullptr, stage.art.lights().pixels(), stage.art.lights().pitchBytes());
                    stageTicks += SDL_GetPerformanceCounter() - t0;
                    stageFrame = true;
                }
            }

            // On a big screen alone, the controls are a panel over the stage: shown while they are
            // used (and on the setup page, the menu or the help), faded out a while after.
            const double nowSecs = (double) SDL_GetPerformanceCounter() / (double) freq;
            if (padBusy (pad, settings.deadzone) || app.page() != Page::nodes || app.menuOpen() || app.helpOpen())
                lastTouch = nowSecs;
            // (with the controls on the handheld's screen, the TV shows only the stage)
            const int alpha = stage.plan.mode == StageMode::inset ? (lcd.active() ? 0 : panelAlpha (nowSecs - lastTouch, settings.panelSeconds)) : 255;

            const size_t pixels = (size_t) kScreenW * (size_t) kScreenH;
            bool present = true;
            if (powerSave)
            {
                if (! mustPresent && shown.size() == pixels && std::memcmp (shown.data(), canvas.pixels(), pixels * sizeof (uint32_t)) == 0)
                    present = false;
                else
                    shown.assign (canvas.pixels(), canvas.pixels() + pixels);
            }
            if (stage.plan.mode == StageMode::inset && stage.shown())
            {
                // one screen: the stage under the panel, sent whenever either changed
                if (present && lcd.active())
                    lcd.show (canvas.pixels(), canvas.pitchBytes() / 4);
                else if (present)
                    SDL_UpdateTexture (video.texture, nullptr, canvas.pixels(), canvas.pitchBytes());
                if (present || stageFrame || alpha != shownAlpha)
                {
                    SDL_SetRenderDrawColor (video.renderer, 0, 0, 0, 255);
                    SDL_RenderClear (video.renderer);
                    SDL_RenderCopy (video.renderer, stage.texture, nullptr, nullptr);
                    SDL_RenderCopy (video.renderer, stage.lights, nullptr, nullptr);
                    if (alpha > 0)
                    {
                        const PanelRect r = insetPanel (stage.outW, stage.outH);
                        const SDL_Rect dst { r.x, r.y, r.w, r.h };
                        SDL_SetTextureAlphaMod (video.texture, (Uint8) alpha);
                        SDL_RenderCopy (video.renderer, video.texture, nullptr, &dst);
                    }
                    SDL_RenderPresent (video.renderer);
                    mustPresent = false;
                    shownAlpha = alpha;
                }
            }
            else
            {
                if (present)
                {
                    SDL_UpdateTexture (video.texture, nullptr, canvas.pixels(), canvas.pitchBytes());
                    SDL_RenderClear (video.renderer);
                    SDL_RenderCopy (video.renderer, video.texture, nullptr, nullptr);
                    SDL_RenderPresent (video.renderer);
                    mustPresent = false;
                }
                if (stageFrame && stage.window != nullptr)
                {
                    SDL_SetRenderDrawColor (stage.renderer, 0, 0, 0, 255);
                    SDL_RenderClear (stage.renderer);
                    SDL_RenderCopy (stage.renderer, stage.texture, nullptr, nullptr);
                    SDL_RenderCopy (stage.renderer, stage.lights, nullptr, nullptr);
                    SDL_RenderPresent (stage.renderer);
                }
            }

            ++frame;
            if ((opt.maxFrames > 0 && frame >= opt.maxFrames) || (runner && runner->finished()))
                break;

            // a line in the log every minute: what the engine does and whether the input keeps up
            const double t = (double) SDL_GetPerformanceCounter() / (double) freq - started;
            if (t >= nextStats)
            {
                nextStats += 60.0;
                const auto& st = engine->status();
                // the audio's share of one core over the last minute, and its worst callback
                const uint64_t busy = link.busyTicks.exchange (0), made = link.frames.exchange (0);
                const int worst = link.worstPermille.exchange (0);
                const double cpu = made > 0 && link.ticksPerFrame > 0.0 ? 100.0 * (double) busy / (link.ticksPerFrame * (double) made) : 0.0;
                const double reverbCpu = t > lastStatsAt ? 100.0 * engine->takeReverbThreadSeconds() / (t - lastStatsAt) : 0.0;
                if (stageTicks > 0)
                    logLine ("t=%.0f s: stage %.1f %% of a core (%s)", t, 100.0 * (double) stageTicks / (double) freq / (t - lastStatsAt),
                             describe (knownScreens).c_str());
                stageTicks = 0;
                lastStatsAt = t;
                logLine ("t=%.0f s: audio %.1f %% of a core (worst block %.0f %%), reverb thread %.1f %%, %u chords, %u notes, %d voices, %d grains, peak %.2f, input %s, fifo dropped %llu starved %llu",
                         t, cpu, worst / 10.0, reverbCpu, (unsigned) st.chords.load(), (unsigned) (st.notes[0].load() + st.notes[1].load()), st.voices.load(), st.grains.load(),
                         st.outPeak.load(), app.listening() ? "yes" : "seed", (unsigned long long) fifo.dropped(), (unsigned long long) fifo.starved());
            }

            if (powerSave)
            {
                const double secs = (double) SDL_GetPerformanceCounter() / (double) freq;
                if (padBusy (pad, settings.deadzone) || app.animating())
                    quietSince = secs;
                if (secs - quietSince < kQuietAfterSeconds)
                    fps = kActiveFps;
                else
                    fps = app.listening() ? kListeningFps : kQuietFps;
                if (stage.shown())
                    fps = std::max (fps, 30.0);         // the stage moves by itself
            }

            const double target = 1.0 / fps;
            const double spent = (double) (SDL_GetPerformanceCounter() - frameStart) / (double) freq;
            if (fps >= kActiveFps)
            {
                if (spent < target - 0.0015)
                    SDL_Delay ((Uint32) ((target - spent) * 1000.0));
            }
            else
            {
                for (;;)
                {
                    const double left = target - (double) (SDL_GetPerformanceCounter() - frameStart) / (double) freq;
                    if (left < 0.0015)
                        break;
                    SDL_Delay ((Uint32) std::min (10.0, left * 1000.0));
                    if (wakeEventQueued (settings.deadzone))
                    {
                        quietSince = (double) SDL_GetPerformanceCounter() / (double) freq;
                        break;
                    }
                }
            }
        }

        idle.set (false);
        int exitCode = 0;
        if (runner && runner->failures() > 0)
        {
            logLine ("%d script check(s) failed", runner->failures());
            exitCode = 1;
        }
        if (! runner)
            app.saveNow();
        // Leaving: the app (closes the input), the inputs, the pads, the window, then the sound
        // device (its callback stops) and last the engine and the FIFO it reads.
        if (audio.id != 0)
            SDL_PauseAudioDevice (audio.id, 1);
        return exitCode;
    }
}

int main (int argc, char** argv)
{
    Options opt;
    std::string error;
    if (! parseArgs (argc, argv, opt, error))
    {
        std::fprintf (stderr, "%s\n\n", error.c_str());
        printUsage();
        return 2;
    }
    if (opt.help) { printUsage(); return 0; }
    if (opt.version) { std::printf ("Resona %s\n", kResonaVersion); return 0; }
    if (argc > 0 && argv[0] != nullptr && argv[0][0] != 0)
        gProgramName = fs::path (argv[0]).filename().string();

    fs::path baseDir = fs::current_path();
    if (char* base = SDL_GetBasePath())
    {
        baseDir = pathFromUtf8 (base);
        SDL_free (base);
    }

#if defined(_WIN32)
    gLog = _wfopen ((baseDir / "resona-log.txt").c_str(), L"w");
#else
    gLog = std::fopen ((baseDir / "resona-log.txt").c_str(), "w");
#endif
    SDL_version linked;
    SDL_GetVersion (&linked);
    logLine ("Resona %s, SDL %d.%d.%d", kResonaVersion, (int) linked.major, (int) linked.minor, (int) linked.patch);

    std::string scriptText;
    if (! opt.scriptPath.empty())
    {
        std::ifstream in (pathFromUtf8 (opt.scriptPath));
        if (! in)
        {
            fatal ("Cannot read the script " + opt.scriptPath);
            return 2;
        }
        std::stringstream ss;
        ss << in.rdbuf();
        scriptText = ss.str();
    }

    const fs::path configFile = opt.configPath.empty() ? baseDir / "resona.cfg" : pathFromUtf8 (opt.configPath);
    const fs::path stateFile = opt.statePath.empty() ? baseDir / "resona-state.txt" : pathFromUtf8 (opt.statePath);
    Settings settings = Settings::load (configFile);
    if (opt.fullscreen >= 0) settings.fullscreen = opt.fullscreen == 1;
    if (opt.scale > 0) settings.windowScale = std::clamp (opt.scale, 1, 4);

    if (! opt.stage.empty())
        settings.stage = opt.stage == "off" ? StageSetting::off : (opt.stage == "window" ? StageSetting::window : (opt.stage == "dual" ? StageSetting::dual : StageSetting::automatic));

    // two fullscreen windows (controls, stage): neither may hide itself when the other takes the focus
    SDL_SetHint (SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    if (SDL_Init (SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0)
    {
        fatal (std::string ("Could not start SDL: ") + SDL_GetError());
        return 1;
    }
    const int code = runHost (opt, settings, configFile, stateFile, scriptText);
    SDL_Quit();
    if (gLog != nullptr)
        std::fclose (gLog);
    return code;
}
