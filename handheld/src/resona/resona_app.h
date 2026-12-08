#pragma once

// Resona for handhelds: the interface. Two pages, as the web app has a stage and a drawer:
//  - MAP: the constellation. One node is selected (D-pad / L1 R1); the left stick moves its XY
//    pad (its two parameters), the right stick moves the node on the map (distances are times).
//  - SETTINGS: the harmony, the engines, the arpeggio and the input.
// plus the Start menu (with the snapshots and the update check) and the controls help. Like Kerf's App it never touches SDL: it reads a Pad,
// draws into a Canvas and talks to the engine through its lock-free state mailbox, so the same
// code runs in the program, in resona_headless and in the tests.

#include <filesystem>
#include <functional>
#include <future>
#include <string>
#include <vector>

#include "audio_input.h"
#include "canvas.h"
#include "input.h"
#include "resona/listener.h"
#include "resona/resona_engine.h"
#include "resona/resona_settings.h"
#include "resona/sample_fifo.h"
#include "updater.h"

namespace kerf::resona::app
{
    constexpr int kScreenW = 640;
    constexpr int kScreenH = 480;

    enum class Page { nodes, setup };

    // The rows of the SETTINGS page.
    enum class SetupRow : int { scale, root, voicing, chords, tempo, chordBars, engA, engB, arpOn, arpDeg, arpOct, arpPat, arpVol,
                                input, inputGain, channels, audioOut, screens, stageHue, stageSat, resetMap, count };
    constexpr int kSetupVisible = 17;       // rows on screen at once; the page scrolls
    constexpr int kSetupRows = (int) SetupRow::count;

    // Snapshots: the whole sound (every parameter and the place of each node) kept in a slot, as
    // snapshots/snapshot-<n>.txt next to the program, in resona-state.txt's form.
    constexpr int kSnapshots = 8;

    class ResonaApp
    {
    public:
        // `stateFile` / `settingsFile`: where the sound and the settings are kept (empty = not saved:
        // the tests). The engine has been prepared with `sound` already.
        ResonaApp (ResonaEngine& engine, SampleFifo& fifo, Settings& settings, const SoundState& sound,
                   std::filesystem::path stateFile, std::filesystem::path settingsFile);
        ~ResonaApp();

        // Gives the app the inputs it may listen to, and opens the one used last.
        void setInputHub (kerf::ui::InputHub* hub);
        void setLogger (std::function<void (const std::string&)> logger) { logger_ = std::move (logger); }

        // Start menu > check for updates: runs the package's update.sh (Kerf's updater, see
        // updater.h) off the UI thread; A again on "get <version>" installs it. Without an updater
        // (anything but the handheld package) the item says so.
        void setUpdater (kerf::ui::Updater updater) { updater_ = std::move (updater); }
        // Waits for a check or an install under way, and takes its result (before quitting; tests).
        void waitForUpdate();
        // What the menu's update item reads now.
        std::string updateLabel() const;

        // The sound outputs the host found, and the one playing now (for the SETTINGS page's
        // "sound out" row). When the row changes settings().audioOut, takeAudioOutChange() is true
        // once and the host opens the output again.
        void setAudioOutputs (std::vector<std::string> names, std::string playing);
        bool takeAudioOutChange() noexcept { const bool c = audioOutChanged_; audioOutChanged_ = false; return c; }

        // Where the snapshots are kept (empty: snapshots cannot be saved, the item says so).
        void setSnapshotFolder (std::filesystem::path folder) { snapshotFolder_ = std::move (folder); }
        std::filesystem::path snapshotFile (int slot) const;
        // Keeps the sound in `slot` (0 .. kSnapshots - 1) / puts the one kept there back.
        bool saveSnapshot (int slot);
        bool loadSnapshot (int slot);
        // What a slot holds, in a few words ("" when it is empty).
        std::string snapshotLabel (int slot) const;

        void update (const kerf::ui::Pad& pad, float dt);
        void draw (kerf::ui::Canvas& c);

        bool wantsQuit() const noexcept { return quit_; }

        // For the host's frame rate (power save): something on screen moves by itself (the drift,
        // a message), or an input is open (its sound must be read often enough).
        bool animating() const noexcept;
        bool listening() const noexcept { return listener_.present(); }
        bool drifting() const noexcept { return drifting_; }   // the drift's ghost is away from deriva

        // Keeps the sound and the settings now (also done a moment after each change, and at the end).
        void saveNow();

        // ---- for scripts and tests
        Page page() const noexcept { return page_; }
        Node selected() const noexcept { return selected_; }
        int setupRow() const noexcept { return setupRow_; }
        bool menuOpen() const noexcept { return menuOpen_; }
        bool helpOpen() const noexcept { return helpOpen_; }
        bool snapshotsOpen() const noexcept { return snapOpen_; }
        int snapshotRow() const noexcept { return snapRow_; }
        const std::string& toast() const noexcept { return toast_; }
        const Params& params() const noexcept { return sound_.p; }
        const Settings& settings() const noexcept { return settings_; }
        const Constellation& map() const noexcept { return sound_.map; }
        const Derived& derived() const noexcept { return derived_; }
        const Listener& listener() const noexcept { return listener_; }
        const ResonaEngine& engine() const noexcept { return engine_; }

        // The order D-pad / L1 R1 go through.
        static Node nodeAt (int index) noexcept;
        static int indexOf (Node n) noexcept;

    private:
        void updateNodes (const kerf::ui::Pad& pad, float dt);
        void updateSetup (const kerf::ui::Pad& pad);
        void updateMenu (const kerf::ui::Pad& pad);
        void updateHelp (const kerf::ui::Pad& pad);
        void updateSnapshots (const kerf::ui::Pad& pad);
        void openSnapshots();
        void changeSetup (int row, int delta);
        void pressSetup (int row);
        void publish (bool force);
        void soundChanged();
        void say (std::string text, float seconds = 2.0f);
        void startUpdate();
        void pollUpdate();

        void drawHeader (kerf::ui::Canvas& c);
        void drawMap (kerf::ui::Canvas& c);
        void drawNodePanel (kerf::ui::Canvas& c);
        void drawSetup (kerf::ui::Canvas& c);
        void drawMenu (kerf::ui::Canvas& c);
        void drawHelp (kerf::ui::Canvas& c);
        void drawSnapshots (kerf::ui::Canvas& c);
        void drawToast (kerf::ui::Canvas& c);
        std::string setupValue (int row) const;

        ResonaEngine& engine_;
        Settings& settings_;
        SoundState sound_;
        Derived derived_;
        EngineState sent_;
        bool everSent_ = false;
        std::filesystem::path stateFile_, settingsFile_;
        Listener listener_;
        std::function<void (const std::string&)> logger_;

        Page page_ = Page::nodes;
        Node selected_ = Node::sala;
        int setupRow_ = 0;
        int degreeCursor_ = 0;
        int setupTop_ = 0;                  // the first row on screen
        bool menuOpen_ = false;
        int menuRow_ = 0;
        bool helpOpen_ = false;
        int helpPage_ = 0;
        bool snapOpen_ = false;
        int snapRow_ = 0;
        std::string snapLabels_[kSnapshots];
        std::filesystem::path snapshotFolder_;
        std::vector<std::string> audioOutputs_;
        std::string audioPlaying_;
        bool audioOutChanged_ = false;
        bool usingKeyboard_ = false;
        bool quit_ = false;
        float quitHeld_ = 0.0f;

        std::string toast_;
        float toastLeft_ = 0.0f;
        float saveIn_ = -1.0f;              // seconds until the sound is saved (< 0: nothing to save)
        bool drifting_ = false;

        enum class UpdateState { idle, checking, available, installing, upToDate, offline, failed, installed };
        kerf::ui::Updater updater_;
        std::future<kerf::ui::UpdateResult> updateJob_;
        UpdateState updateState_ = UpdateState::idle;
        std::string updateVersion_;
    };
}
