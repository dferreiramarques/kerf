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
#include "resona/resona_app.h"
#include "resona/resona_script.h"
#include "resona/version.h"
#include "sdl_audio_input.h"
#include "sdl_input.h"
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
        std::string configPath, statePath, scriptPath;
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

    bool openVideo (Video& v, bool fullscreen, int scale)
    {
        SDL_Rect usable;
        if (! fullscreen && SDL_GetDisplayUsableBounds (0, &usable) == 0 && usable.w > 0)
            scale = std::min (scale, std::max (1, std::min ((usable.w - 40) / kScreenW, (usable.h - 60) / kScreenH)));
        Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        v.window = SDL_CreateWindow ("Resona", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, kScreenW * scale, kScreenH * scale, flags);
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

        if (! opt.noAudio)
        {
            if (SDL_InitSubSystem (SDL_INIT_AUDIO) != 0)
                logLine ("audio: cannot start the audio system: %s", SDL_GetError());
            else
            {
                SDL_AudioSpec want, have;
                SDL_zero (want);
                SDL_zero (have);
                want.freq = settings.audioRate;
                want.format = AUDIO_F32SYS;
                want.channels = 2;
                want.samples = (Uint16) settings.audioBuffer;
                want.callback = audioCallback;
                want.userdata = &link;
                audio.id = SDL_OpenAudioDevice (nullptr, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
                if (audio.id == 0)
                    logLine ("audio: cannot open the sound device: %s", SDL_GetError());
                else
                {
                    audio.rate = have.freq;
                    audio.frames = have.samples;
                    link.ticksPerFrame = (double) SDL_GetPerformanceFrequency() / (double) have.freq;
                    logLine ("audio: driver %s, %d Hz, %d frames per block", SDL_GetCurrentAudioDriver() != nullptr ? SDL_GetCurrentAudioDriver() : "?",
                             have.freq, (int) have.samples);
                }
            }
        }

        EngineState initial;
        initial.p = sound.p;
        initial.d = sound.map.derive (sound.p);
        engine->prepare ((double) audio.rate, (uint32_t) SDL_GetPerformanceCounter() | 1u, initial);
        link.input.assign ((size_t) std::max (audio.frames, 256), 0.0f);
        // the cushion between the UI thread (30 frames a second while listening) and the callback
        link.prefill = std::max (2 * audio.frames, audio.rate / 20);
        if (audio.id != 0)
            SDL_PauseAudioDevice (audio.id, 0);

        Video video;
        bool isFullscreen = settings.fullscreen;
        if (! openVideo (video, isFullscreen, isFullscreen ? 1 : settings.windowScale))
            return 1;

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
        app.setInputHub (inputs.empty() ? nullptr : &inputs);

        float lastPeak = 0.0f;
        std::unique_ptr<ResonaScript> runner;
        if (! scriptText.empty())
        {
            runner = std::make_unique<ResonaScript> (app, [&] { return lastPeak; });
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
        double nextStats = 10.0, started = (double) last / (double) freq;

        while (! app.wantsQuit())
        {
            const Uint64 frameStart = SDL_GetPerformanceCounter();
            SDL_Event e;
            while (SDL_PollEvent (&e))
            {
                if (e.type == SDL_WINDOWEVENT || e.type == SDL_RENDER_TARGETS_RESET || e.type == SDL_RENDER_DEVICE_RESET)
                    mustPresent = true;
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
            lastPeak = engine->status().outPeak.load (std::memory_order_relaxed);
            app.draw (canvas);
            if (runner)
                runner->afterFrame (canvas);

            const size_t pixels = (size_t) kScreenW * (size_t) kScreenH;
            bool present = true;
            if (powerSave)
            {
                if (! mustPresent && shown.size() == pixels && std::memcmp (shown.data(), canvas.pixels(), pixels * sizeof (uint32_t)) == 0)
                    present = false;
                else
                    shown.assign (canvas.pixels(), canvas.pixels() + pixels);
            }
            if (present)
            {
                SDL_UpdateTexture (video.texture, nullptr, canvas.pixels(), canvas.pitchBytes());
                SDL_RenderClear (video.renderer);
                SDL_RenderCopy (video.renderer, video.texture, nullptr, nullptr);
                SDL_RenderPresent (video.renderer);
                mustPresent = false;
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
                logLine ("t=%.0f s: audio %.1f %% of a core (worst block %.0f %%), %u chords, %u notes, %d voices, %d grains, peak %.2f, input %s, fifo dropped %llu starved %llu",
                         t, cpu, worst / 10.0, (unsigned) st.chords.load(), (unsigned) (st.notes[0].load() + st.notes[1].load()), st.voices.load(), st.grains.load(),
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
