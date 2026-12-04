// resona_headless: runs Resona without a window or a sound card, driven by a script (resona_script.h).
// It draws the screen into a Canvas (screenshots) and renders the sound into a buffer (optionally a
// WAV file) at a fixed 60 frames per second, so the program can be tested and looked at anywhere.
//
//   resona_headless --script test.txt [--audio-out out.wav] [--fake-input] [--seed N]
//                   [--state resona-state.txt] [--frames-max N] [--stage WxH] [--snapshots DIR]
//
// --fake-input pretends Kerf's four test inputs (a USB microphone that sings a tone, a silent
// receiver, a 12-channel mixer and a broken one). Without it there is no input and Resona listens
// to its seed. Nothing is saved: the settings and the state are the defaults unless --state names
// a state file to start from (it is read, never written). --stage draws the external screen's
// picture too, for a screen of that size (e.g. 1920x1080), so scripts can use stageshot.
// --snapshots gives the snapshots a folder (they are written there; without it they cannot be saved).

#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "audio_buffer.h"
#include "audio_input.h"
#include "canvas.h"
#include "fake_input.h"
#include "input.h"
#include "path_util.h"
#include "resona/resona_app.h"
#include "resona/resona_script.h"
#include "resona/stage.h"
#include "sample.h"

using namespace kerf::resona;
using namespace kerf::resona::app;
using kerf::ui::Canvas;
using kerf::ui::PadTracker;

int main (int argc, char** argv)
{
    std::string scriptPath, audioOut, statePath, snapshotDir;
    int stageW = 0, stageH = 0;
    bool fakeInput = false;
    uint32_t seed = 1;
    long maxFrames = 60 * 600;
    const double rate = 48000.0;

    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--script") scriptPath = next();
        else if (a == "--audio-out") audioOut = next();
        else if (a == "--fake-input") fakeInput = true;
        else if (a == "--seed") seed = (uint32_t) std::strtoul (next().c_str(), nullptr, 10);
        else if (a == "--state") statePath = next();
        else if (a == "--snapshots") snapshotDir = next();
        else if (a == "--frames-max") maxFrames = std::atol (next().c_str());
        else if (a == "--stage")
        {
            const std::string v = next();
            const auto x = v.find ('x');
            stageW = std::atoi (v.substr (0, x).c_str());
            stageH = x == std::string::npos ? 0 : std::atoi (v.substr (x + 1).c_str());
        }
        else { std::fprintf (stderr, "unknown option %s\n", a.c_str()); return 2; }
    }

    if (scriptPath.empty())
    {
        std::fprintf (stderr, "usage: resona_headless --script file [--audio-out out.wav] [--fake-input] [--seed N] [--state file] [--frames-max N] [--stage WxH] [--snapshots DIR]\n");
        return 2;
    }

    std::ifstream in (kerf::pathFromUtf8 (scriptPath));
    if (! in)
    {
        std::fprintf (stderr, "cannot read %s\n", scriptPath.c_str());
        return 2;
    }
    std::stringstream ss;
    ss << in.rdbuf();

    Settings settings;            // defaults: tests never touch the user's files
    SoundState sound = statePath.empty() ? SoundState {} : SoundState::load (kerf::pathFromUtf8 (statePath));

    auto engine = std::make_unique<ResonaEngine>();
    EngineState initial;
    initial.p = sound.p;
    initial.d = sound.map.derive (sound.p);
    engine->prepare (rate, seed, initial);

    SampleFifo fifo;
    kerf::ui::InputHub inputs;     // made before the app, which closes its input when it goes
    if (fakeInput)
        inputs.add (std::make_unique<kerf::ui::FakeInput> (kerf::ui::demoInputs()));

    ResonaApp app (*engine, fifo, settings, sound, {}, {});
    app.setInputHub (fakeInput ? &inputs : nullptr);
    if (! snapshotDir.empty())
        app.setSnapshotFolder (kerf::pathFromUtf8 (snapshotDir));

    std::deque<float> peaks;       // the output's peak in each of the last 60 frames
    ResonaScript runner (app, [&] {
        float p = 0;
        for (float x : peaks) p = std::max (p, x);
        return p;
    });
    std::string error;
    if (! runner.parse (ss.str(), error))
    {
        std::fprintf (stderr, "script error: %s\n", error.c_str());
        return 2;
    }

    std::unique_ptr<StageRenderer> stage;
    if (stageW > 0 && stageH > 0)
    {
        stage = std::make_unique<StageRenderer> (seed);
        stage->setShape (stageW, stageH);
    }
    runner.setStage ([&]() -> const Canvas* { return stage ? &stage->picture() : nullptr; });

    Canvas canvas (kScreenW, kScreenH);
    PadTracker tracker;
    const float dt = 1.0f / 60.0f;
    double frameAccum = 0.0;
    std::vector<float> block, input, captured;

    for (long frame = 0; frame < maxFrames; ++frame)
    {
        runner.beforeFrame (tracker);
        const auto pad = tracker.frame (dt);
        app.update (pad, dt);

        // the audio thread's share of this frame: 1/60 s of sound, with what the input sent
        frameAccum += rate / 60.0;
        const int n = (int) frameAccum;
        frameAccum -= n;
        block.assign ((size_t) n * 2, 0.0f);
        input.assign ((size_t) n, 0.0f);
        fifo.readPrimed (input.data(), n, 2048);
        engine->render (block.data(), n, input.data());
        float peak = 0;
        for (float x : block) peak = std::max (peak, std::fabs (x));
        peaks.push_back (peak);
        if (peaks.size() > 60)
            peaks.pop_front();
        if (! audioOut.empty())
            captured.insert (captured.end(), block.begin(), block.end());

        app.draw (canvas);
        if (stage)
            stage->frame (stageViewOf (app), dt);
        runner.afterFrame (canvas);
        if (runner.finished() || app.wantsQuit())
            break;
    }

    if (! audioOut.empty())
    {
        kerf::AudioBuffer buf (2, (int) (captured.size() / 2));
        for (int i = 0; i < buf.numFrames(); ++i)
        {
            buf.set (0, i, captured[(size_t) i * 2]);
            buf.set (1, i, captured[(size_t) i * 2 + 1]);
        }
        std::ofstream out (kerf::pathFromUtf8 (audioOut), std::ios::binary);
        const auto wav = kerf::encodeWav16 (buf, rate);
        out.write (wav.data(), (std::streamsize) wav.size());
    }

    if (runner.failures() > 0)
    {
        std::fprintf (stderr, "%d script check(s) failed\n", runner.failures());
        return 1;
    }
    return 0;
}
