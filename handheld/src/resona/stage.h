#pragma once

// Resona's stage: the web app's projector view, for a screen plugged into the handheld (HDMI).
// The constellation without words: an aurora sky that follows the chord, nodes as lights that
// breathe smoke, each node's XY value a smaller light beside it, links as haze, beats as sparks
// travelling from vida to the engine they play, the drift's ghost.
//
// It is drawn small, in the shape of the external screen, as two pictures that the host's GPU
// scales up smoothly and adds together: the background (sky, smoke, glows; 160 pixels wide) and
// the lights (the sharp points of the nodes, stars and sparks; 320 wide, black elsewhere). That
// makes it soft as the web app's is, and keeps it cheap on the handheld's CPU. Like ResonaApp it never touches SDL, so it runs in the tests too. Nothing
// is allocated per frame once the size is set.
//
// planStage() decides where the stage and the controls go, from the screens SDL reports.

#include <array>
#include <cstdint>
#include <vector>

#include "canvas.h"
#include "resona/constellation.h"
#include "resona/params.h"
#include "resona/resona_settings.h"

namespace kerf::resona::app
{
    class ResonaApp;

    // What the stage shows, read from the app and the engine once a frame.
    struct StageView
    {
        std::array<std::array<float, 2>, kNodes> pos {};     // 0..1 on the map
        std::array<std::array<float, 2>, kNodes> xy {};      // each node's XY pad, 0..1
        std::array<bool, kNodes> off {};
        float charPcm = 0, charFm = 0, charGrain = 0, charNoise = 0;
        bool drifting = false;
        std::array<float, 2> ghost {};
        float outLevel = 0, inLevel = 0;
        int rootPc = -1;                                      // the chord's root (0..11), -1 = none
        int grains = 0;
        float beatSeconds[2] { 0.5f, 1.0f };                  // A, B
        float reverb = 0, delay = 0, derivaM = 0;
        uint32_t chords = 0, beats[2] {}, notes[2] {};        // counters: what changed is an event
        float hueShift = 0.0f;                                // degrees round the colour wheel
        float saturation = 1.0f;                              // 0 grey, 1 as made, up to 2
    };

    StageView stageViewOf (const ResonaApp& app);

    class StageRenderer
    {
    public:
        // The lights are `width` wide (the background half that), in the shape of a `screenW` x `screenH` screen.
        explicit StageRenderer (uint32_t seed = 1);
        void setShape (int screenW, int screenH, int width = 320);

        // Moves everything on by `dt` seconds and draws (time comes from dt only,
        // so a run is the same at any frame rate, and the same twice with the same seed).
        void frame (const StageView& v, float dt);

        // What the host shows: background() stretched over the screen, lights() stretched and added on top.
        const kerf::ui::Canvas& background() const noexcept { return back_; }
        const kerf::ui::Canvas& lights() const noexcept { return lit_; }
        // The two put together at the lights' size, as the screen shows them (screenshots, tests).
        const kerf::ui::Canvas& picture() const;
        int particles() const noexcept { return liveParts_; }

    private:
        struct Rgb { float r, g, b; };
        struct Particle { float x, y, vx, vy, r, grow, life, decay, a; Rgb c; };
        struct Spark { int to; float t, travel; bool play; };

        float rnd() noexcept;
        void puff (float x, float y, Rgb c, float r, float speed, float decay, float a, float grow);
        void add (int x, int y, Rgb c, float k) noexcept;
        enum class Layer { sky, smoke, lights };
        void glow (float x, float y, float r, Rgb c, float a, Layer layer) noexcept;
        void light (float x, float y, float r, Rgb c, float a) noexcept;
        void splat (float x, float y, float r, Rgb c, float a) noexcept;
        void drawSky (float T, float lvl);
        void emit (const StageView& v);
        void composeBackground();
        // The user's colour turn and strength (StageView::hueShift, saturation), as a 3x3 matrix.
        void setTint (float hueDegrees, float saturation) noexcept;
        Rgb tint (Rgb c) const noexcept;

        // The layers: the sky (a quarter of the size), the smoke and the glows (half), both float,
        // made into back_; the lights go straight into lit_. Where each background pixel samples
        // the sky is worked out once per shape.
        struct Tap { int i0, i1; float f; };
        int w_ = 0, h_ = 0, skyW_ = 0, skyH_ = 0, smokeW_ = 0, smokeH_ = 0;
        float R_ = 10.0f, scale_ = 1.0f;
        std::vector<float> smoke_, sky_, rowSky_;
        std::vector<Tap> skyX_, skyY_;
        kerf::ui::Canvas back_ { 1, 1 }, lit_ { 1, 1 };
        mutable kerf::ui::Canvas pic_ { 1, 1 };
        mutable bool picDirty_ = true;
        std::array<float, 257> falloff_ {};                  // the glow, by (distance / radius)^2

        uint32_t rng_ = 1;
        double time_ = 0.0;
        float acc_ = 0.0f, hue_ = 160.0f, bloom_ = 0.0f;
        float tintHue_ = 0.0f, tintSat_ = 1.0f;
        std::array<float, 9> tint_ { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        std::array<float, kNodes> act_ {}, flash_ {};
        std::array<std::array<float, 2>, kNodes> px_ {};      // node centres in canvas pixels
        std::array<Rgb, kNodes> col_ {};
        std::array<Particle, 400> parts_ {};
        int liveParts_ = 0;
        std::array<Spark, 32> sparks_ {};
        int liveSparks_ = 0;
        struct Star { float x, y, r, p, s; };
        std::array<Star, 70> stars_ {};
        bool primed_ = false;
        uint32_t lastChords_ = 0, lastBeats_[2] {}, lastNotes_[2] {};
    };

    // ------------------------------------------------------------------ where things go

    struct ScreenSize
    {
        int w = 0, h = 0;
        bool operator== (const ScreenSize&) const = default;
    };

    enum class StageMode
    {
        none,          // the controls only (the handheld's own screen)
        otherScreen,   // the controls on the handheld's screen, the stage full on the other one
        inset,         // one big screen (HDMI only): the stage full, the controls in a panel on it
        window,        // a PC: the stage in a second window
    };

    struct StagePlan
    {
        StageMode mode = StageMode::none;
        int controlsDisplay = 0, stageDisplay = -1;
    };

    // `fullscreen`: whether the controls fill their screen (always so on a handheld).
    StagePlan planStage (StageSetting setting, const std::vector<ScreenSize>& displays, bool fullscreen);

    // The controls panel on a big screen (inset mode): an integer scale of the 640x480 screen in
    // the bottom right corner, at most about half the screen's height (never below 1x).
    struct PanelRect { int x, y, w, h; };
    PanelRect insetPanel (int screenW, int screenH);

    // How opaque that panel is (0..255): whole while the controls are used and `seconds` after,
    // then gone in 0.6 s. `seconds` = 0: always there.
    int panelAlpha (double sinceTouch, int seconds);
}
