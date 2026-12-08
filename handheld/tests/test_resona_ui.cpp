// Tests for Resona's interface (handheld/src/resona): its settings and state files, the FIFO that
// carries the input to the audio thread, the input it listens to (Kerf's InputHub with pretend
// inputs), the app's controls on both pages, the menu and the help, and that the help fits.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "canvas.h"
#include "fake_input.h"
#include "input.h"
#include "minitest.h"
#include "resona/resona_app.h"
#include "resona/resona_help.h"
#include "resona/resona_script.h"
#include "resona/resona_settings.h"
#include "resona/stage.h"
#include "theme.h"

using namespace kerf::resona;
using namespace kerf::resona::app;
using kerf::ui::Btn;
using kerf::ui::Pad;
using kerf::ui::PadTracker;
namespace fs = std::filesystem;

namespace
{
    constexpr float kDt = 1.0f / 60.0f;

    fs::path tempFile (const char* name)
    {
        const auto t = std::chrono::steady_clock::now().time_since_epoch().count();
        return fs::temp_directory_path() / ("resona-test-" + std::to_string (t) + "-" + name);
    }

    // An app with a prepared engine and no files, as the headless runner makes it.
    struct Rig
    {
        std::unique_ptr<ResonaEngine> engine = std::make_unique<ResonaEngine>();
        SampleFifo fifo;
        Settings settings;
        kerf::ui::InputHub hub;
        std::unique_ptr<ResonaApp> app;
        PadTracker tracker;
        std::vector<float> out = std::vector<float> (1600);

        explicit Rig (bool fakeInput = false)
        {
            SoundState s;
            EngineState e;
            e.p = s.p;
            e.d = s.map.derive (s.p);
            engine->prepare (48000.0, 1, e);
            if (fakeInput)
                hub.add (std::make_unique<kerf::ui::FakeInput> (kerf::ui::demoInputs()));
            app = std::make_unique<ResonaApp> (*engine, fifo, settings, s, fs::path(), fs::path());
            app->setInputHub (fakeInput ? &hub : nullptr);
        }

        ~Rig() { app.reset(); }

        void frames (int n)
        {
            for (int i = 0; i < n; ++i)
            {
                app->update (tracker.frame (kDt), kDt);
                std::vector<float> in (800);
                fifo.readPrimed (in.data(), 800, 2048);
                engine->render (out.data(), 800, in.data());
            }
        }

        void press (Btn b)
        {
            tracker.setButton (b, true, PadTracker::Source::script);
            frames (2);
            tracker.setButton (b, false, PadTracker::Source::script);
            frames (2);
        }

        void stick (bool left, float x, float y, int n)
        {
            tracker.setSticks (left ? x : 0, left ? y : 0, left ? 0 : x, left ? 0 : y, PadTracker::Source::script);
            frames (n);
            tracker.setSticks (0, 0, 0, 0, PadTracker::Source::script);
            frames (1);
        }
    };
}

// ------------------------------------------------------------------------------------- files

KTEST (ResonaSettings, RoundTripAndRangeChecks)
{
    Settings s;
    s.audioBuffer = 256;
    s.audioRate = 44100;
    s.swapAB = true;
    s.input = "usb:0644:805f@1-1.2#2";
    s.channels = "mix 1+2";
    s.joyButton[(int) Btn::A] = 7;
    const Settings r = Settings::parse (s.serialize());
    EXPECT_EQ (r.audioBuffer, 256);
    EXPECT_EQ (r.audioRate, 44100);
    EXPECT (r.swapAB);
    EXPECT_TEXT (r.input, s.input);          // a '#' in an input's name is kept
    EXPECT_TEXT (r.channels, "mix 1+2");
    EXPECT_EQ (r.joyButton[(int) Btn::A], 7);

    const Settings bad = Settings::parse ("audio_buffer = 99999\naudio_rate = 12345\ndeadzone = 3\nnonsense\nwindow_scale = -4\n");
    EXPECT_EQ (bad.audioBuffer, 4096);
    EXPECT_EQ (bad.audioRate, 48000);
    EXPECT_NEAR (bad.deadzone, 0.6f, 1e-6f);
    EXPECT_EQ (bad.windowScale, 1);
}

KTEST (ResonaSettings, SoundRoundTripKeepsParamsAndTheMap)
{
    SoundState s;
    s.p.drywet = 0.25f;
    s.p.lvlB = 0.9f;
    s.p.scale = Scale::dorian;
    s.p.root = 9;
    s.p.engA = EngineType::noise;
    s.p.arpDeg = { false, true, false, false, true, false, true };
    s.p.arpOn = false;
    s.map.setPosition (Node::A, 0.1f, 0.9f);
    const SoundState r = SoundState::parse (s.serialize());
    EXPECT_NEAR (r.p.drywet, 0.25f, 1e-6f);
    EXPECT_NEAR (r.p.lvlB, 0.9f, 1e-6f);
    EXPECT (r.p.scale == Scale::dorian);
    EXPECT_EQ (r.p.root, 9);
    EXPECT (r.p.engA == EngineType::noise);
    EXPECT (r.p.arpDeg == s.p.arpDeg);
    EXPECT (! r.p.arpOn);
    EXPECT_NEAR (r.map.position (Node::A)[0], 0.1f, 1e-6f);
    EXPECT_NEAR (r.map.position (Node::A)[1], 0.9f, 1e-6f);

    // out of range, or no degree at all: clamped / ignored
    const SoundState bad = SoundState::parse ("volume = 7\nscale = 99\nroot = -1\narpDeg = 0000000\npos_sala = 3 -2\n");
    EXPECT_NEAR (bad.p.volume, 1.0f, 1e-6f);
    EXPECT (bad.p.scale == Scale::wholeTone);
    EXPECT_EQ (bad.p.root, 11);
    EXPECT (bad.p.arpDeg == Params {}.arpDeg);
    EXPECT_NEAR (bad.map.position (Node::sala)[0], 1.0f, 1e-6f);
    EXPECT_NEAR (bad.map.position (Node::sala)[1], 0.0f, 1e-6f);
}

KTEST (ResonaSettings, FilesAreWrittenAndReadBack)
{
    const fs::path f = tempFile ("state.txt");
    SoundState s;
    s.p.texture = 0.77f;
    EXPECT (s.save (f));
    EXPECT_NEAR (SoundState::load (f).p.texture, 0.77f, 1e-6f);
    EXPECT (! fs::exists (fs::path (f.string() + ".tmp")));
    std::error_code ec;
    fs::remove (f, ec);
    // a missing file gives the defaults
    EXPECT_NEAR (SoundState::load (f).p.texture, Params {}.texture, 1e-6f);
}

// -------------------------------------------------------------------------------------- fifo

KTEST (ResonaFifo, KeepsOrderDropsWhenFullAndWaitsForItsCushion)
{
    SampleFifo f (100);
    std::vector<float> x (150), y (150);
    for (int i = 0; i < 150; ++i)
        x[(size_t) i] = (float) i;
    EXPECT_EQ (f.write (x.data(), 60), 60);
    EXPECT_EQ (f.read (y.data(), 40), 40);
    EXPECT_EQ (y[39], 39.0f);
    EXPECT_EQ (f.write (x.data() + 60, 90), 80);          // 20 left + 80 = full
    EXPECT_EQ (f.dropped(), 10u);
    EXPECT_EQ (f.read (y.data(), 150), 100);
    EXPECT_EQ (y[0], 40.0f);
    EXPECT_EQ (y[99], 139.0f);
    EXPECT_EQ (y[100], 0.0f);                              // starved: silence
    EXPECT (f.starved() > 0);

    SampleFifo g (1000);
    EXPECT_EQ (g.write (x.data(), 50), 50);
    EXPECT_EQ (g.readPrimed (y.data(), 10, 100), 0);       // not yet 100 waiting
    EXPECT_EQ (g.write (x.data(), 50), 50);
    EXPECT_EQ (g.readPrimed (y.data(), 10, 100), 10);
}

// ---------------------------------------------------------------------------------- listener

KTEST (ResonaListener, ListensToThePretendMicrophoneAtTheEngineRate)
{
    SampleFifo fifo (1 << 16);
    kerf::ui::InputHub hub;
    hub.add (std::make_unique<kerf::ui::FakeInput> (kerf::ui::demoInputs()));
    Listener l (fifo);
    l.attach (&hub);
    l.begin ("fake:mixer", "4", 48000.0);       // the 12-channel mixer at 44.1 kHz, channel 4
    std::vector<float> sink (4096);
    int got = 0;
    for (int i = 0; i < 60; ++i)
    {
        l.update (1.0 / 60.0);
        while (fifo.available() > 0)
            got += fifo.read (sink.data(), std::min (4096, fifo.available()));
    }
    EXPECT (l.present());
    EXPECT_TEXT (l.sourceName(), "Pretend 12-channel mixer");
    EXPECT_TEXT (l.channelsLabel(), "4");
    EXPECT_NEAR ((double) got, 48000.0, 48000.0 * 0.03);   // a second at 44.1 kHz, resampled to 48 kHz
    EXPECT (l.level() > 0.2f);                             // channel 4: amplitude 0.26

    // no pair is listened to as stereo: each pair is its mix
    for (int k = 0; k < 40; ++k)
    {
        l.chooseChannels (1);
        const std::string c = l.channelsLabel();
        EXPECT (c.find ('+') == std::string::npos || c.rfind ("mix ", 0) == 0);
    }
    l.end();
}

KTEST (ResonaListener, NoInputMeansTheSeed)
{
    SampleFifo fifo;
    Listener l (fifo);
    l.begin ("", "", 48000.0);
    l.update (0.1);
    EXPECT (! l.present());
    EXPECT_TEXT (l.statusText(), "No input: Resona listens to its seed");
}

// --------------------------------------------------------------------------------------- app

KTEST (ResonaApp, PickANodeAndMoveItsPadAndItsPlace)
{
    Rig r;
    EXPECT (r.app->selected() == Node::sala);
    r.press (Btn::Down);
    EXPECT (r.app->selected() == Node::vida);
    r.press (Btn::R1);
    EXPECT (r.app->selected() == Node::A);
    r.press (Btn::L1);
    r.press (Btn::Up);
    r.press (Btn::Up);
    EXPECT (r.app->selected() == Node::entrada);      // wraps round
    r.press (Btn::Down);
    r.press (Btn::Down);
    r.press (Btn::Down);
    EXPECT (r.app->selected() == Node::A);

    // left stick: brightA (X) and lvlA (Y, up = more)
    const float b0 = r.app->params().brightA, l0 = r.app->params().lvlA;
    r.stick (true, 1.0f, 0.0f, 30);
    EXPECT (r.app->params().brightA > b0 + 0.2f);
    r.stick (true, 0.0f, 1.0f, 30);
    EXPECT (r.app->params().lvlA < l0 - 0.2f);

    // a stick inside the dead zone moves nothing
    const float b1 = r.app->params().brightA;
    r.stick (true, 0.1f, 0.0f, 30);
    EXPECT_NEAR (r.app->params().brightA, b1, 1e-6f);

    // right stick: the node's place; X puts it back
    const auto p0 = r.app->map().position (Node::A);
    r.stick (false, -1.0f, 0.0f, 30);
    EXPECT (r.app->map().position (Node::A)[0] < p0[0] - 0.05f);
    r.press (Btn::X);
    EXPECT_NEAR (r.app->map().position (Node::A)[0], p0[0], 1e-6f);

    // the distance vida-A is A's beat: moving A away slows it
    const float beat0 = r.app->derived().beatA;
    r.stick (false, 1.0f, 1.0f, 40);
    EXPECT (r.app->derived().beatA > beat0);
}

KTEST (ResonaApp, ButtonsDoWhatTheHelpSays)
{
    Rig r;
    r.press (Btn::Down);
    r.press (Btn::Down);                       // A
    EXPECT (r.app->params().engA == EngineType::pad);
    r.press (Btn::A);
    EXPECT (r.app->params().engA == EngineType::vocoder);
    EXPECT (r.app->toast().find ("vocoder") != std::string::npos);
    EXPECT (r.app->params().arpOn);
    r.press (Btn::Y);
    EXPECT (! r.app->params().arpOn);

    // entrada: A switches the input
    for (int i = 0; i < 8; ++i)
        r.press (Btn::Down);
    EXPECT (r.app->selected() == Node::entrada);
    r.press (Btn::A);
    EXPECT (! r.app->params().inOn);

    // Select: the setup page; there the D-pad changes the rows
    r.press (Btn::Select);
    EXPECT (r.app->page() == Page::setup);
    r.press (Btn::Right);                      // scale: minor -> harm. minor
    EXPECT (r.app->params().scale == Scale::harmonicMinor);
    r.press (Btn::Down);
    r.press (Btn::Left);                       // root: D -> C#
    EXPECT_EQ (r.app->params().root, 1);
    for (int i = 0; i < (int) SetupRow::arpDeg - (int) SetupRow::root; ++i)
        r.press (Btn::Down);                   // degrees
    EXPECT_EQ (r.app->setupRow(), (int) SetupRow::arpDeg);
    r.press (Btn::Right);
    r.press (Btn::A);                          // II on
    EXPECT (r.app->params().arpDeg[1]);
    r.press (Btn::B);
    EXPECT (r.app->page() == Page::nodes);
}

KTEST (ResonaApp, MenuHelpAndQuit)
{
    Rig r;
    r.press (Btn::Start);
    EXPECT (r.app->menuOpen());
    for (int i = 0; i < 3; ++i)
        r.press (Btn::Down);
    r.press (Btn::A);                          // help
    EXPECT (! r.app->menuOpen());
    EXPECT (r.app->helpOpen());
    r.press (Btn::B);
    EXPECT (! r.app->helpOpen());

    r.press (Btn::Start);
    for (int i = 0; i < 6; ++i)
        r.press (Btn::Down);
    EXPECT (! r.app->wantsQuit());
    r.press (Btn::A);                          // quit
    EXPECT (r.app->wantsQuit());

    Rig q;
    q.tracker.setButton (Btn::Select, true, PadTracker::Source::script);
    q.tracker.setButton (Btn::Start, true, PadTracker::Source::script);
    q.frames (30);
    EXPECT (! q.app->wantsQuit());
    q.frames (40);
    EXPECT (q.app->wantsQuit());
    EXPECT (! q.app->menuOpen());
}

KTEST (ResonaApp, UpdateCheckFromTheMenu)
{
    // no updater (anything but the handheld package): the item says so and nothing runs
    Rig r;
    r.press (Btn::Start);
    for (int i = 0; i < 4; ++i)
        r.press (Btn::Down);
    EXPECT_TEXT (r.app->updateLabel(), "check for updates");
    r.press (Btn::A);
    EXPECT (r.app->menuOpen());
    EXPECT_TEXT (r.app->toast(), "Updates are for the handheld package");

    // a pretend update.sh: a newer version is out, then it is put in place
    Rig u;
    std::vector<bool> asked;
    u.app->setUpdater ([&asked] (bool install) {
        asked.push_back (install);
        kerf::ui::UpdateResult res;
        res.kind = install ? kerf::ui::UpdateResult::Kind::installed : kerf::ui::UpdateResult::Kind::available;
        res.version = "0.2.0";
        res.lines = { "update: Resona 0.2.0 is out" };
        return res;
    });
    u.press (Btn::Start);
    for (int i = 0; i < 4; ++i)
        u.press (Btn::Down);
    u.press (Btn::A);                          // check
    u.app->waitForUpdate();
    EXPECT_TEXT (u.app->updateLabel(), "get Resona 0.2.0");
    EXPECT_TEXT (u.app->toast(), "Resona 0.2.0 is out: press A again to get it");
    u.press (Btn::A);                          // install
    u.app->waitForUpdate();
    EXPECT (asked.size() == 2 && ! asked[0] && asked[1]);
    EXPECT_TEXT (u.app->updateLabel(), "restart for 0.2.0");
    u.press (Btn::A);                          // nothing more to run
    EXPECT_EQ ((int) asked.size(), 2);
    EXPECT (u.app->menuOpen());
}

KTEST (ResonaApp, SnapshotsSaveAndLoadTheSound)
{
    const auto dir = std::filesystem::temp_directory_path() / "resona-snapshot-test";
    std::error_code ec;
    std::filesystem::remove_all (dir, ec);

    Rig r;
    // without a folder the item says so
    r.press (Btn::Start);
    r.press (Btn::Down);
    r.press (Btn::Down);
    r.press (Btn::A);
    EXPECT (! r.app->snapshotsOpen());
    EXPECT_TEXT (r.app->toast(), "Snapshots are not kept here");

    r.app->setSnapshotFolder (dir);
    r.press (Btn::Start);
    r.press (Btn::Down);
    r.press (Btn::Down);
    r.press (Btn::A);
    EXPECT (r.app->snapshotsOpen());
    EXPECT (r.app->snapshotLabel (1).empty());
    r.press (Btn::A);                          // slot 1 is empty: nothing happens
    EXPECT (r.app->snapshotsOpen());
    EXPECT_TEXT (r.app->toast(), "Snapshot 1 is empty: X saves here");

    // keep the sound in slot 2, with the node room moved
    r.press (Btn::B);
    r.press (Btn::Select);
    r.press (Btn::Right);                      // scale: minor -> harm. minor
    r.press (Btn::Select);
    const Scale kept = r.app->params().scale;
    const auto roomKept = r.app->map().position (Node::sala);
    r.press (Btn::Start);
    r.press (Btn::Down);
    r.press (Btn::Down);
    r.press (Btn::A);
    r.press (Btn::Down);
    r.press (Btn::X);
    EXPECT_TEXT (r.app->toast(), "Saved in snapshot 2");
    EXPECT (std::filesystem::is_regular_file (dir / "snapshot-2.txt"));
    EXPECT (r.app->snapshotLabel (1).find ("harm. minor") != std::string::npos);

    // change things, then load slot 2 back
    r.press (Btn::B);
    r.press (Btn::Select);
    r.press (Btn::Right);
    r.press (Btn::Select);
    EXPECT (r.app->params().scale != kept);
    EXPECT (r.app->loadSnapshot (1));
    EXPECT (r.app->params().scale == kept);
    EXPECT (r.app->map().position (Node::sala) == roomKept);
    EXPECT (! r.app->loadSnapshot (5));        // empty
    std::filesystem::remove_all (dir, ec);
}

KTEST (ResonaApp, StateReachesTheEngine)
{
    Rig r;
    r.frames (30);
    const uint32_t chords = r.engine->status().chords.load();
    r.press (Btn::Select);
    r.press (Btn::Right);                      // a new scale: the engine starts a new chord
    r.frames (4);
    EXPECT_EQ (r.engine->status().chords.load(), chords + 1);
}

KTEST (ResonaApp, ListensWhenThereIsAnInput)
{
    Rig r (true);
    r.frames (20);
    EXPECT (r.app->listening());
    EXPECT_TEXT (r.app->listener().sourceName(), "Pretend USB microphone");
    EXPECT (r.engine->status().inLevel.load() > 0.0f);
}

KTEST (ResonaApp, DrawsEveryPageAndOverlay)
{
    Rig r (true);
    kerf::ui::Canvas c (kScreenW, kScreenH);
    for (int n = 0; n < kNodes; ++n)
    {
        r.frames (1);
        r.app->draw (c);
        r.press (Btn::Down);
    }
    r.press (Btn::Select);
    r.app->draw (c);
    r.press (Btn::Start);
    r.app->draw (c);
    r.press (Btn::B);
    r.tracker.command (kerf::ui::KeyCommand::help);
    r.frames (1);
    EXPECT (r.app->helpOpen());
    r.app->draw (c);
    EXPECT (c.pixelAt (8, 8) == kerf::ui::theme::bg);     // the help covers the screen
    r.press (Btn::B);

    // on the MAP page the selected node has a ring
    r.press (Btn::Select);
    r.app->draw (c);
    const auto pos = r.app->map().position (r.app->selected());
    int ring = 0;
    for (int y = 0; y < kScreenH; ++y)
        for (int x = 0; x < kScreenW; ++x)
            if (c.pixelAt (x, y) == kerf::ui::theme::brandHi)
                ++ring;
    EXPECT (ring > 40);
    (void) pos;
}

// -------------------------------------------------------------------------------------- help

KTEST (ResonaHelp, EveryLineFitsTheScreen)
{
    for (int i = 0; i < kResonaHelpPages; ++i)
    {
        const auto& page = resonaHelpPage (i);
        EXPECT (kerf::ui::Canvas::textWidth (page.title, 2) <= kScreenW - 60);
        EXPECT (kerf::ui::Canvas::glyphCount (page.note) <= kerf::ui::kHelpNoteChars);
        for (int k = 0; k < page.rowCount; ++k)
        {
            EXPECT (kerf::ui::Canvas::glyphCount (page.rows[k].keys) <= kerf::ui::kHelpKeyChars);
            EXPECT (kerf::ui::Canvas::glyphCount (page.rows[k].what) <= kerf::ui::kHelpWhatChars);
        }
        EXPECT (36 + page.rowCount * 27 <= kScreenH - 20);
    }
}

KTEST (ResonaScript, KnowsTheNodesByName)
{
    Node n;
    EXPECT (nodeFromName ("grao", n) && n == Node::grao);
    EXPECT (nodeFromName ("grão", n) && n == Node::grao);
    EXPECT (nodeFromName ("A", n) && n == Node::A);
    EXPECT (! nodeFromName ("nada", n));
}

// ------------------------------------------------------------------------- the stage (HDMI)

KTEST (ResonaStage, GoesWhereTheScreensAre)
{
    const ScreenSize handheld { 640, 480 }, tv { 1920, 1080 }, monitor { 2560, 1440 };

    // the handheld alone: the controls only
    EXPECT (planStage (StageSetting::automatic, { handheld }, true).mode == StageMode::none);
    // two screens: the controls stay on the handheld's, the stage goes to the other (either order)
    auto p = planStage (StageSetting::automatic, { handheld, tv }, true);
    EXPECT (p.mode == StageMode::otherScreen && p.controlsDisplay == 0 && p.stageDisplay == 1);
    p = planStage (StageSetting::automatic, { tv, handheld }, true);
    EXPECT (p.mode == StageMode::otherScreen && p.controlsDisplay == 1 && p.stageDisplay == 0);
    // HDMI only (the handheld's screen went dark): the stage fills it, the controls sit on it
    p = planStage (StageSetting::automatic, { tv }, true);
    EXPECT (p.mode == StageMode::inset && p.stageDisplay == 0);
    // a PC in a window: nothing unless asked; asked, a second window
    EXPECT (planStage (StageSetting::automatic, { monitor }, false).mode == StageMode::none);
    EXPECT (planStage (StageSetting::window, { monitor }, false).mode == StageMode::window);
    // off is off
    EXPECT (planStage (StageSetting::off, { handheld, tv }, true).mode == StageMode::none);
    EXPECT (planStage (StageSetting::off, { tv }, true).mode == StageMode::none);
}

KTEST (ResonaStage, TheControlsPanelFitsTheBigScreen)
{
    for (const auto& s : { ScreenSize { 1280, 720 }, ScreenSize { 1920, 1080 }, ScreenSize { 800, 600 }, ScreenSize { 3840, 2160 } })
    {
        const PanelRect r = insetPanel (s.w, s.h);
        EXPECT (r.w % kScreenW == 0 && r.h % kScreenH == 0);     // whole pixels: the text stays sharp
        EXPECT (r.w * kScreenH == r.h * kScreenW);
        EXPECT (r.x >= 0 && r.y >= 0 && r.x + r.w <= s.w && r.y + r.h <= s.h);
    }
    EXPECT (insetPanel (3840, 2160).w == 2 * kScreenW);
}

KTEST (ResonaStage, ThePanelFadesWhenTheControlsRest)
{
    EXPECT (panelAlpha (0.0, 4) == 255);        // in use
    EXPECT (panelAlpha (3.9, 4) == 255);        // still there for 4 s
    const int mid = panelAlpha (4.3, 4);
    EXPECT (mid > 0 && mid < 255);              // fading
    EXPECT (panelAlpha (4.7, 4) == 0);          // gone
    EXPECT (panelAlpha (600.0, 0) == 255);      // panel_seconds = 0: always shown
}

KTEST (ResonaStage, DrawsTheNodesAndTheSameTwice)
{
    Rig rig (true);
    StageRenderer a (7), b (7);
    a.setShape (1920, 1080);
    b.setShape (1920, 1080);
    const int W = a.picture().width(), H = a.picture().height();
    EXPECT (W == 320 && H == 180);
    for (int f = 0; f < 120; ++f)
    {
        rig.frames (1);
        const StageView v = stageViewOf (*rig.app);
        a.frame (v, kDt);
        b.frame (v, kDt);
    }
    EXPECT (std::equal (a.picture().pixels(), a.picture().pixels() + W * H, b.picture().pixels()));
    EXPECT (a.particles() > 20);

    // every node is a light: brighter where it is than at the top corner of the sky
    const auto lum = [&] (int x, int y) {
        const uint32_t p = a.picture().pixelAt (std::clamp (x, 0, W - 1), std::clamp (y, 0, H - 1));
        return (int) ((p >> 16) & 255) + (int) ((p >> 8) & 255) + (int) (p & 255);
    };
    const float R = (float) H * 0.085f;
    for (int i = 0; i < kNodes; ++i)
    {
        const auto pos = rig.app->map().position ((Node) i);
        const int x = (int) (R * 1.3f + pos[0] * ((float) W - 2.6f * R)), y = (int) (R * 1.2f + pos[1] * ((float) H - 2.7f * R));
        EXPECT (lum (x, y) > lum (2, 2) + 150);
    }
}

KTEST (ResonaStage, FollowsTheScreensShape)
{
    StageRenderer s;
    s.setShape (1280, 720);
    EXPECT (s.picture().width() == 320 && s.picture().height() == 180);
    s.setShape (1024, 768);
    EXPECT (s.picture().height() == 240);
    s.setShape (640, 480, 320);
    EXPECT (s.picture().width() == 320 && s.picture().height() == 240);
}
