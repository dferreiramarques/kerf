#include "resona/stage.h"

#include <algorithm>
#include <cmath>

#include "resona/resona_app.h"

namespace kerf::resona::app
{
    namespace
    {

        // The web app's colours (NODE_RGB, INPUT_RGB, POLES), in node order.
        constexpr int kNodeRgb[kNodes][3] = {
            { 255, 195, 115 },   // entrada
            { 90, 240, 220 },    // sala
            { 150, 255, 180 },   // vida
            { 175, 150, 255 },   // A
            { 110, 200, 255 },   // B
            { 255, 140, 215 },   // voz
            { 220, 175, 255 },   // grão
            { 120, 185, 255 },   // espaço
            { 150, 240, 255 },   // eco
            { 235, 250, 255 },   // saída
            { 255, 255, 255 },   // deriva (follows the character)
        };
        constexpr int kPoleRgb[4][3] = { { 255, 110, 90 }, { 255, 225, 110 }, { 190, 130, 255 }, { 170, 210, 255 } };

        constexpr Node kEdges[][2] = {
            { Node::entrada, Node::sala }, { Node::sala, Node::vida }, { Node::sala, Node::grao }, { Node::sala, Node::voz },
            { Node::vida, Node::A }, { Node::vida, Node::B }, { Node::A, Node::voz }, { Node::B, Node::voz },
            { Node::voz, Node::espaco }, { Node::grao, Node::espaco }, { Node::espaco, Node::eco }, { Node::espaco, Node::saida },
            { Node::eco, Node::saida }, { Node::deriva, Node::A }, { Node::deriva, Node::B },
        };

        float flowAngle (float x, float y, float t) noexcept
        {
            return std::sin (x * 0.006f + t * 0.21f) * 2.1f + std::cos (y * 0.007f - t * 0.17f) * 2.1f + std::sin ((x + y) * 0.003f + t * 0.05f);
        }

        void hslToRgb (float h, float s, float l, float& r, float& g, float& b) noexcept
        {
            h = std::fmod (std::fmod (h, 360.0f) + 360.0f, 360.0f) / 60.0f;
            const float c = (1.0f - std::fabs (2.0f * l - 1.0f)) * s;
            const float x = c * (1.0f - std::fabs (std::fmod (h, 2.0f) - 1.0f));
            const float m = l - c * 0.5f;
            float rr = 0, gg = 0, bb = 0;
            switch ((int) h)
            {
                case 0: rr = c; gg = x; break;
                case 1: rr = x; gg = c; break;
                case 2: gg = c; bb = x; break;
                case 3: gg = x; bb = c; break;
                case 4: rr = x; bb = c; break;
                default: rr = c; bb = x; break;
            }
            r = rr + m;
            g = gg + m;
            b = bb + m;
        }
    }

    // ------------------------------------------------------------------------- the view

    StageView stageViewOf (const ResonaApp& app)
    {
        StageView v;
        const Params& p = app.params();
        const Derived& d = app.derived();
        for (int i = 0; i < kNodes; ++i)
        {
            const Node n = (Node) i;
            v.pos[(size_t) i] = app.map().position (n);
            const auto xy = nodeParams (const_cast<Params&> (p), n);
            v.xy[(size_t) i] = { *xy[0], *xy[1] };
        }
        v.off[(size_t) Node::entrada] = ! p.inOn;
        v.charPcm = d.charPcm;
        v.charFm = d.charFm;
        v.charGrain = d.charGrain;
        v.charNoise = d.charNoise;
        v.drifting = app.drifting();
        v.ghost = app.map().derivaLive();
        const auto& st = app.engine().status();
        v.outLevel = st.outPeak.load (std::memory_order_relaxed);
        v.inLevel = p.inOn ? st.inLevel.load (std::memory_order_relaxed) : 0.0f;
        v.rootPc = st.seconds.load (std::memory_order_relaxed) > 0.0 ? ((st.chordRootMidi.load (std::memory_order_relaxed) % 12) + 12) % 12 : -1;
        v.grains = st.grains.load (std::memory_order_relaxed);
        v.beatSeconds[0] = d.beatA;
        v.beatSeconds[1] = d.beatB;
        v.reverb = p.reverb;
        v.delay = p.delay;
        v.derivaM = d.derivaM;
        v.hueShift = (float) app.settings().stageHue;
        v.saturation = (float) app.settings().stageSaturation / 100.0f;
        v.chords = st.chords.load (std::memory_order_relaxed);
        for (int e = 0; e < 2; ++e)
        {
            v.beats[e] = st.beats[e].load (std::memory_order_relaxed);
            v.notes[e] = st.notes[e].load (std::memory_order_relaxed);
        }
        return v;
    }

    // ------------------------------------------------------------------------- the renderer

    StageRenderer::StageRenderer (uint32_t seed) : rng_ (seed != 0 ? seed : 1)
    {
        // the web app's glow: a radial gradient with stops 0:1, 0.25:0.45, 0.6:0.12, 1:0
        for (size_t i = 0; i < falloff_.size(); ++i)
        {
            const float t = std::sqrt ((float) i / (float) (falloff_.size() - 1));
            float f;
            if (t < 0.25f) f = 1.0f + (0.45f - 1.0f) * (t / 0.25f);
            else if (t < 0.6f) f = 0.45f + (0.12f - 0.45f) * ((t - 0.25f) / 0.35f);
            else f = 0.12f * (1.0f - (t - 0.6f) / 0.4f);
            falloff_[i] = f;
        }
        for (auto& s : stars_)
            s = { rnd(), rnd() * 0.8f, rnd() * 0.8f + 0.4f, rnd() * 6.28f, 0.2f + rnd() * 0.8f };
        setShape (16, 9);
    }

    float StageRenderer::rnd() noexcept
    {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return (float) (rng_ >> 8) * (1.0f / 16777216.0f);
    }

    void StageRenderer::setShape (int screenW, int screenH, int width)
    {
        screenW = std::max (1, screenW);
        screenH = std::max (1, screenH);
        const int w = std::clamp (width, 64, 1024);
        const int h = std::clamp ((int) std::lround ((double) w * screenH / screenW), 48, 1024);
        if (w == w_ && h == h_)
            return;
        w_ = w;
        h_ = h;
        skyW_ = std::max (16, w_ / 4);
        skyH_ = std::max (12, h_ / 4);
        smokeW_ = std::max (16, w_ / 2);
        smokeH_ = std::max (12, h_ / 2);
        smoke_.assign ((size_t) smokeW_ * (size_t) smokeH_ * 3, 0.0f);
        sky_.assign ((size_t) skyW_ * (size_t) skyH_ * 3, 0.0f);
        const auto taps = [] (std::vector<Tap>& out, int big, int small) {
            out.resize ((size_t) big);
            for (int i = 0; i < big; ++i)
            {
                const float p = std::clamp (((float) i + 0.5f) * (float) small / (float) big - 0.5f, 0.0f, (float) small - 1.0f);
                const int i0 = (int) p;
                out[(size_t) i] = { i0, std::min (i0 + 1, small - 1), p - (float) i0 };
            }
        };
        taps (skyX_, smokeW_, skyW_);
        taps (skyY_, smokeH_, skyH_);
        rowSky_.assign ((size_t) skyW_ * 3, 0.0f);
        back_ = kerf::ui::Canvas (smokeW_, smokeH_);
        lit_ = kerf::ui::Canvas (w_, h_);
        pic_ = kerf::ui::Canvas (w_, h_);
        picDirty_ = true;
        R_ = std::max (4.0f, (float) std::min (w_, h_) * 0.085f);
        scale_ = R_ / 61.0f;           // the web app's pixel sizes are for R = 61 (a 720p window)
        liveParts_ = liveSparks_ = 0;
    }

    // adds light to one pixel of the lights picture (saturating)
    void StageRenderer::add (int x, int y, Rgb c, float k) noexcept
    {
        uint32_t& p = lit_.pixels()[(size_t) y * (size_t) w_ + (size_t) x];
        const auto ch = [&] (int shift, float v) {
            const int old = (int) ((p >> shift) & 255u);
            const int now = std::min (255, old + (int) (v * k * 255.0f + 0.5f));
            return (uint32_t) now << shift;
        };
        p = 0xFF000000u | ch (16, c.r) | ch (8, c.g) | ch (0, c.b);
    }

    // A soft disc of light. Wide, soft ones go on a smaller layer (cheaper, and as soft).
    void StageRenderer::glow (float cx, float cy, float r, Rgb c, float a, Layer layer) noexcept
    {
        if (layer == Layer::lights)
        {
            // small and sharp: straight into the lights picture
            r = std::max (r, 1.0f);
            const int x0 = std::max (0, (int) std::floor (cx - r)), x1 = std::min (w_ - 1, (int) std::ceil (cx + r));
            const int y0 = std::max (0, (int) std::floor (cy - r)), y1 = std::min (h_ - 1, (int) std::ceil (cy + r));
            const float k = (float) (falloff_.size() - 1) / (r * r);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                {
                    const float dx = (float) x + 0.5f - cx, dy = (float) y + 0.5f - cy;
                    const float t2 = (dx * dx + dy * dy) * k;
                    if (t2 < 256.0f)
                        add (x, y, c, a * falloff_[(size_t) t2]);
                }
            return;
        }
        std::vector<float>& L = layer == Layer::sky ? sky_ : smoke_;
        const int lw = layer == Layer::sky ? skyW_ : smokeW_;
        const int lh = layer == Layer::sky ? skyH_ : smokeH_;
        const float sx = (float) lw / (float) w_;
        cx *= sx;
        cy *= (float) lh / (float) h_;
        r = std::max (r * sx, 1.0f);
        const int x0 = std::max (0, (int) std::floor (cx - r)), x1 = std::min (lw - 1, (int) std::ceil (cx + r));
        const int y0 = std::max (0, (int) std::floor (cy - r)), y1 = std::min (lh - 1, (int) std::ceil (cy + r));
        const float k = (float) (falloff_.size() - 1) / (r * r);
        const float cr = c.r * a, cg = c.g * a, cb = c.b * a;
        for (int y = y0; y <= y1; ++y)
        {
            const float dy = (float) y + 0.5f - cy, dy2 = dy * dy;
            float* p = &L[((size_t) y * (size_t) lw + (size_t) x0) * 3];
            for (int x = x0; x <= x1; ++x, p += 3)
            {
                const float dx = (float) x + 0.5f - cx;
                const float t2 = (dx * dx + dy2) * k;          // 0 .. 256 inside the circle
                if (t2 < 256.0f)
                {
                    const float f = falloff_[(size_t) t2];
                    p[0] += cr * f;
                    p[1] += cg * f;
                    p[2] += cb * f;
                }
            }
        }
    }

    void StageRenderer::light (float x, float y, float r, Rgb c, float a) noexcept
    {
        glow (x, y, r, c, a * 0.8f, Layer::smoke);
        const float core = std::max (1.5f * scale_ * 2.0f, r * 0.12f) * 2.0f;
        glow (x, y, core, { 1.0f, 1.0f, 0.98f }, std::min (1.0f, a) * 0.9f, Layer::lights);
    }

    // a puff of smoke: soft, (1 - t^2)^2, no square root
    void StageRenderer::splat (float cx, float cy, float r, Rgb c, float a) noexcept
    {
        // the smoke layer is half the size: everything halves
        const float sx = (float) smokeW_ / (float) w_, sy = (float) smokeH_ / (float) h_;
        cx *= sx;
        cy *= sy;
        r = std::max (r * sx, 0.6f);
        const int x0 = std::max (0, (int) (cx - r)), x1 = std::min (smokeW_ - 1, (int) (cx + r) + 1);
        const int y0 = std::max (0, (int) (cy - r)), y1 = std::min (smokeH_ - 1, (int) (cy + r) + 1);
        const float inv2 = 1.0f / (r * r);
        const float cr = c.r * a, cg = c.g * a, cb = c.b * a;
        for (int y = y0; y <= y1; ++y)
        {
            const float dy = (float) y + 0.5f - cy, dy2 = dy * dy;
            float* p = &smoke_[((size_t) y * (size_t) smokeW_ + (size_t) std::max (x0, 0)) * 3];
            for (int x = x0; x <= x1; ++x, p += 3)
            {
                const float dx = (float) x + 0.5f - cx;
                const float t2 = (dx * dx + dy2) * inv2;
                if (t2 < 1.0f)
                {
                    const float f = (1.0f - t2) * (1.0f - t2);
                    p[0] += cr * f;
                    p[1] += cg * f;
                    p[2] += cb * f;
                }
            }
        }
    }

    void StageRenderer::puff (float x, float y, Rgb c, float r, float speed, float decay, float a, float grow)
    {
        if (liveParts_ >= (int) parts_.size())
            return;
        const float ang = rnd() * 6.2832f;
        parts_[(size_t) liveParts_++] = { x, y, std::cos (ang) * speed, std::sin (ang) * speed, r, grow, 1.0f, decay, a, c };
    }

    // A hue rotation about the grey axis (the usual luma-based matrix), then the saturation: each
    // colour moves away from (or towards) its own grey.
    void StageRenderer::setTint (float hueDegrees, float saturation) noexcept
    {
        tintHue_ = hueDegrees;
        tintSat_ = saturation;
        const float a = hueDegrees * 3.14159265f / 180.0f, c = std::cos (a), s = std::sin (a);
        const float h[9] = {
            0.299f + 0.701f * c + 0.168f * s, 0.587f - 0.587f * c + 0.330f * s, 0.114f - 0.114f * c - 0.497f * s,
            0.299f - 0.299f * c - 0.328f * s, 0.587f + 0.413f * c + 0.035f * s, 0.114f - 0.114f * c + 0.292f * s,
            0.299f - 0.300f * c + 1.250f * s, 0.587f - 0.588f * c - 1.050f * s, 0.114f + 0.886f * c - 0.203f * s,
        };
        const float k = saturation, lr = 0.299f * (1.0f - k), lg = 0.587f * (1.0f - k), lb = 0.114f * (1.0f - k);
        const float sat[9] = { lr + k, lg, lb, lr, lg + k, lb, lr, lg, lb + k };
        for (int r = 0; r < 3; ++r)
            for (int col = 0; col < 3; ++col)
                tint_[(size_t) (r * 3 + col)] = sat[r * 3] * h[col] + sat[r * 3 + 1] * h[3 + col] + sat[r * 3 + 2] * h[6 + col];
    }

    StageRenderer::Rgb StageRenderer::tint (Rgb c) const noexcept
    {
        const auto& m = tint_;
        return { std::max (0.0f, m[0] * c.r + m[1] * c.g + m[2] * c.b),
                 std::max (0.0f, m[3] * c.r + m[4] * c.g + m[5] * c.b),
                 std::max (0.0f, m[6] * c.r + m[7] * c.g + m[8] * c.b) };
    }

    // The aurora (drawSky): four curtains, brightest at their lower edge, on a small grid that is
    // then stretched over the stage (so it is soft by itself).
    void StageRenderer::drawSky (float T, float lvl)
    {
        const int W = skyW_, H = skyH_;
        for (size_t i = 0; i < sky_.size(); i += 3)
        {
            sky_[i] = 2.0f / 255.0f;
            sky_[i + 1] = 5.0f / 255.0f;
            sky_[i + 2] = 10.0f / 255.0f;
        }
        struct Layer { float h, y, amp, len, sp, k; };
        static const Layer L[4] = { { 0, .58f, .10f, .55f, .9f, 5 }, { 65, .42f, .13f, .45f, -.7f, 7 },
                                    { 150, .30f, .09f, .35f, .5f, 4 }, { -70, .72f, .12f, .40f, -1.1f, 6 } };
        const float breath = std::pow (std::max (0.0f, 0.5f + 0.5f * std::sin (T * 0.12f) * std::sin (T * 0.07f + 1.3f) + 0.25f * std::sin (T * 0.045f + 0.6f)), 1.2f);
        const float glowAll = 0.3f + breath * 1.0f + lvl * 0.9f + bloom_ * 0.8f;
        for (int i = 0; i < 4; ++i)
        {
            const Layer& l = L[i];
            const float e = 0.08f + 0.92f * std::pow (0.5f + 0.5f * std::sin (T * (0.15f + i * 0.05f) + i * 2.1f), 1.6f);
            const float dy = 0.12f * std::sin (T * (0.06f + i * 0.02f) + i);
            const float dh = 45.0f * std::sin (T * (0.04f + i * 0.015f) + i * 1.7f);
            const float hue = hue_ + l.h + dh, hueTop = hue + 45.0f;
            float lo[3], hi[3];
            hslToRgb (hue, 0.85f, 0.58f, lo[0], lo[1], lo[2]);
            hslToRgb (hueTop, 0.85f, 0.63f, hi[0], hi[1], hi[2]);
            const Rgb tl = tint ({ lo[0], lo[1], lo[2] }), th = tint ({ hi[0], hi[1], hi[2] });
            lo[0] = tl.r; lo[1] = tl.g; lo[2] = tl.b;
            hi[0] = th.r; hi[1] = th.g; hi[2] = th.b;
            for (int x = 0; x < W; ++x)
            {
                const float u = (float) x / (float) W;
                const float wave = std::sin (u * l.k + T * 0.11f * l.sp + l.h) * 0.6f + std::sin (u * l.k * 2.3f - T * 0.07f * l.sp) * 0.3f + std::sin (u * 23.0f + T * 0.3f) * 0.1f;
                const float base = (l.y + dy + wave * l.amp) * (float) H;
                const float len = l.len * (float) H * (0.55f + 0.45f * std::sin (u * 6.0f + T * 0.13f + l.h)) * (0.6f + 0.6f * e);
                const float ray0 = 0.5f + 0.5f * std::sin (u * 70.0f + T * 0.6f + l.h) * std::sin (u * 19.0f - T * 0.35f);
                const float ray = 0.35f + 0.65f * ray0 * ray0;
                const float s3 = std::sin (u * 3.1f + T * 0.09f + l.h * 0.1f);
                const float a = 0.10f * ray * glowAll * e * 1.4f * (0.45f + 0.55f * s3 * s3);
                // each of the six slices of the curtain covers a quarter of its length above it
                for (int y = std::max (0, (int) (base - len * 1.1f)); y <= std::min (H - 1, (int) base); ++y)
                {
                    float sum = 0.0f, top = 0.0f;
                    for (int s = 0; s < 6; ++s)
                    {
                        const float f = (float) s / 6.0f, sy = base - len * f;
                        if ((float) y <= sy && (float) y >= sy - len * 0.25f)
                        {
                            const float k = a * (1.0f - f) * (s == 0 ? 1.6f : 1.0f);
                            (s < 3 ? sum : top) += k;
                        }
                    }
                    float* p = &sky_[((size_t) y * (size_t) W + (size_t) x) * 3];
                    for (int c = 0; c < 3; ++c)
                        p[c] += lo[c] * sum + hi[c] * top;
                }
            }
        }

        // soften it (the web app blurs its small sky too): [1 2 1] across, then down, twice
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int y = 0; y < H; ++y)
                for (int c = 0; c < 3; ++c)
                {
                    float* row = &sky_[(size_t) y * (size_t) W * 3 + (size_t) c];
                    float prev = row[0];
                    for (int x = 0; x < W; ++x)
                    {
                        const float cur = row[(size_t) x * 3], next = row[(size_t) std::min (x + 1, W - 1) * 3];
                        row[(size_t) x * 3] = (prev + 2.0f * cur + next) * 0.25f;
                        prev = cur;
                    }
                }
            for (int x = 0; x < W; ++x)
                for (int c = 0; c < 3; ++c)
                {
                    float* col = &sky_[(size_t) x * 3 + (size_t) c];
                    const size_t step = (size_t) W * 3;
                    float prev = col[0];
                    for (int y = 0; y < H; ++y)
                    {
                        const float cur = col[(size_t) y * step], next = col[(size_t) std::min (y + 1, H - 1) * step];
                        col[(size_t) y * step] = (prev + 2.0f * cur + next) * 0.25f;
                        prev = cur;
                    }
                }
        }
    }

    // One step (1/60 s) of smoke: from the nodes, their XY lights, the ghost and the links. Fewer
    // puffs than the web app makes (the handheld's CPU), each a little stronger.
    void StageRenderer::emit (const StageView& v)
    {
        constexpr float kFewer = 0.3f, kStronger = 1.0f / kFewer;
        const float s = scale_;
        for (int i = 0; i < kNodes; ++i)
        {
            const float act = act_[(size_t) i];
            const bool off = v.off[(size_t) i];
            const float x = px_[(size_t) i][0], y = px_[(size_t) i][1];
            const Rgb c = col_[(size_t) i];
            const float rate = (off ? 0.05f : 0.22f + act * 0.5f) * kFewer;
            if (rnd() < rate)
                puff (x + (rnd() - 0.5f) * R_ * 0.2f, y + (rnd() - 0.5f) * R_ * 0.2f, c, R_ * (0.32f + act * 0.12f), (0.06f + act * 0.08f) * s,
                      0.0042f, (off ? 0.02f : 0.05f + act * 0.04f) * kStronger, 1.005f);
            const auto& xy = v.xy[(size_t) i];
            const float ux = std::clamp (xy[0], 0.0f, 1.0f) * 2.0f - 1.0f, uy = std::clamp (xy[1], 0.0f, 1.0f) * 2.0f - 1.0f;
            const float lx = x + ux * std::sqrt (1.0f - uy * uy * 0.5f) * R_, ly = y - uy * std::sqrt (1.0f - ux * ux * 0.5f) * R_;
            if (rnd() < 0.5f * kFewer)
                puff (lx, ly, c, R_ * 0.09f, 0.04f * s, 0.007f, (off ? 0.015f : 0.05f) * kStronger, 1.004f);
        }
        if (v.drifting)
        {
            const float gx = R_ * 1.3f + v.ghost[0] * ((float) w_ - 2.6f * R_), gy = R_ * 1.2f + v.ghost[1] * ((float) h_ - 2.7f * R_);
            if (rnd() < kFewer * 1.5f)
                puff (gx, gy, col_[(size_t) Node::deriva], R_ * 0.24f, 0.05f * s, 0.005f, 0.07f * kStronger, 1.005f);
        }
        for (const auto& e : kEdges)
        {
            const auto& A = px_[(size_t) e[0]];
            const auto& B = px_[(size_t) e[1]];
            const float act = act_[(size_t) e[0]];
            if (rnd() < (0.25f + act * 0.6f) * kFewer)
            {
                const float t = rnd();
                puff (A[0] + (B[0] - A[0]) * t, A[1] + (B[1] - A[1]) * t, rnd() < 0.5f ? col_[(size_t) e[0]] : col_[(size_t) e[1]],
                      R_ * 0.18f, 0.04f * s, 0.005f, (0.02f + act * 0.025f) * kStronger, 1.005f);
            }
        }
    }

    void StageRenderer::frame (const StageView& v, float dt)
    {
        dt = std::clamp (dt, 0.0f, 0.1f);
        if (v.hueShift != tintHue_ || v.saturation != tintSat_)
            setTint (v.hueShift, v.saturation);
        time_ += dt;
        const float T = (float) time_;
        const float k = std::min (3.0f, dt * 60.0f);       // web frames this frame stands for

        // the map, as the web app's geom() puts it on a screen
        const float mx = R_ * 1.3f, mt = R_ * 1.2f, mb = R_ * 1.5f;
        const auto X = [&] (float x) { return mx + x * ((float) w_ - 2.0f * mx); };
        const auto Y = [&] (float y) { return mt + y * ((float) h_ - mt - mb); };

        // the character's colour for deriva (derivaRGB)
        const float cw[4] = { v.charPcm, v.charFm, v.charGrain, v.charNoise };
        Rgb derivaCol { 1, 1, 1 };
        {
            float t = 0, m[3] = { 0, 0, 0 };
            for (int i = 0; i < 4; ++i)
            {
                t += cw[i];
                for (int c = 0; c < 3; ++c)
                    m[c] += (float) kPoleRgb[i][c] / 255.0f * cw[i];
            }
            if (t > 0)
            {
                const float a = std::min (1.0f, t);
                derivaCol = { 1.0f - a + m[0] / t * a, 1.0f - a + m[1] / t * a, 1.0f - a + m[2] / t * a };
            }
        }
        for (int i = 0; i < kNodes; ++i)
        {
            px_[(size_t) i] = { X (v.pos[(size_t) i][0]), Y (v.pos[(size_t) i][1]) };
            col_[(size_t) i] = tint (i == (int) Node::deriva ? derivaCol : Rgb { kNodeRgb[i][0] / 255.0f, kNodeRgb[i][1] / 255.0f, kNodeRgb[i][2] / 255.0f });
        }

        // what happened since the last frame: chords bloom, beats send a spark from vida
        const Node engineNode[2] = { Node::A, Node::B };
        if (! primed_)
        {
            primed_ = true;
            lastChords_ = v.chords;
            for (int e = 0; e < 2; ++e)
            {
                lastBeats_[e] = v.beats[e];
                lastNotes_[e] = v.notes[e];
            }
        }
        if (v.chords != lastChords_)
            bloom_ = 1.0f;
        lastChords_ = v.chords;
        for (int e = 0; e < 2; ++e)
        {
            const uint32_t beats = std::min<uint32_t> (v.beats[e] - lastBeats_[e], 4);
            uint32_t played = std::min<uint32_t> (v.notes[e] - lastNotes_[e], beats);
            for (uint32_t b = 0; b < beats; ++b)
            {
                if (liveSparks_ < (int) sparks_.size())
                    sparks_[(size_t) liveSparks_++] = { (int) engineNode[e], 0.0f, std::clamp (v.beatSeconds[e], 0.15f, 1.2f), played > 0 };
                if (played > 0)
                    --played;
                act_[(size_t) Node::vida] = std::max (act_[(size_t) Node::vida], 0.5f);
                act_[(size_t) engineNode[e]] = std::max (act_[(size_t) engineNode[e]], 0.6f);
            }
            lastBeats_[e] = v.beats[e];
            lastNotes_[e] = v.notes[e];
        }

        // how busy each node is
        const float fade = std::exp (-dt * 2.5f);
        const float out = std::min (1.0f, v.outLevel * 2.0f), in = std::min (1.0f, v.inLevel * 3.0f);
        float target[kNodes] {};
        target[(int) Node::entrada] = v.off[(size_t) Node::entrada] ? 0.0f : in;
        target[(int) Node::sala] = in * 0.6f;
        target[(int) Node::voz] = out * v.xy[(size_t) Node::voz][0];
        target[(int) Node::grao] = std::min (1.0f, (float) v.grains / 24.0f);
        target[(int) Node::espaco] = out * v.reverb;
        target[(int) Node::eco] = out * v.delay;
        target[(int) Node::saida] = out * 0.8f;
        target[(int) Node::deriva] = v.derivaM;
        for (int i = 0; i < kNodes; ++i)
            act_[(size_t) i] = std::min (1.0f, std::max (act_[(size_t) i] * fade, target[i]));

        // the sky's hue follows the chord's root, leans with the character and drifts by itself
        const float lean = v.charFm * 70.0f - v.charPcm * 60.0f + v.charGrain * 45.0f - v.charNoise * 30.0f;
        const float goal = std::fmod ((v.rootPc < 0 ? 160.0f : (float) v.rootPc * 30.0f + 140.0f) + T * 4.0f + lean + 720.0f, 360.0f);
        const float dh = std::fmod (goal - hue_ + 540.0f, 360.0f) - 180.0f;
        hue_ = std::fmod (hue_ + dh * std::min (1.0f, 0.03f * k) + 360.0f, 360.0f);
        bloom_ *= std::pow (0.985f, k);

        lit_.clear (0xFF000000u);
        std::fill (smoke_.begin(), smoke_.end(), 0.0f);
        drawSky (T * 0.45f, std::min (1.0f, v.outLevel));

        for (const auto& s : stars_)
        {
            const float a = 0.08f + 0.22f * (0.5f + 0.5f * std::sin (T * s.s * 0.4f + s.p));
            const int x = (int) (s.x * (float) w_), y = (int) (s.y * (float) h_);
            if (x >= 0 && x < w_ && y >= 0 && y < h_)
                add (x, y, { 0.82f, 0.9f, 0.94f }, a * s.r);
        }

        // the character's corners
        const float corner[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
        for (int i = 0; i < 4; ++i)
            glow (X (corner[i][0]), Y (corner[i][1]), R_ * (3.0f + cw[i] * 2.0f),
                  { kPoleRgb[i][0] / 255.0f, kPoleRgb[i][1] / 255.0f, kPoleRgb[i][2] / 255.0f }, (0.05f + cw[i] * 0.18f) * 0.5f, Layer::sky);

        // smoke: new puffs at 60 a second, then every puff drifts on the flow field
        acc_ = std::min (0.1f, acc_ + dt);
        while (acc_ >= 1.0f / 60.0f)
        {
            acc_ -= 1.0f / 60.0f;
            emit (v);
        }
        const float damp = std::pow (0.985f, k), growK = k;
        int kept = 0;
        for (int i = 0; i < liveParts_; ++i)
        {
            Particle q = parts_[(size_t) i];
            const float ang = flowAngle (q.x / scale_, q.y / scale_, T * 0.25f);
            q.vx = q.vx * damp + std::cos (ang) * 0.004f * k * scale_;
            q.vy = q.vy * damp + (std::sin (ang) * 0.004f - 0.0015f) * k * scale_;
            q.x += q.vx * k;
            q.y += q.vy * k;
            q.r *= std::pow (q.grow, growK);
            q.life -= q.decay * k;
            if (q.life <= 0.0f)
                continue;
            const float al = q.a * q.life * std::min (1.0f, (1.0f - q.life) * 6.0f);
            splat (q.x, q.y, q.r, q.c, al);
            parts_[(size_t) kept++] = q;
        }
        liveParts_ = kept;

        // beats: a spark leaves vida and lands on the engine that plays the pulse
        const auto& V = px_[(size_t) Node::vida];
        kept = 0;
        for (int i = 0; i < liveSparks_; ++i)
        {
            Spark sp = sparks_[(size_t) i];
            sp.t += dt / sp.travel;
            const auto& E = px_[(size_t) sp.to];
            if (sp.t >= 1.0f)
            {
                if (sp.play)
                {
                    flash_[(size_t) sp.to] = std::max (flash_[(size_t) sp.to], 0.6f);
                    for (int j = 0; j < 2; ++j)
                        puff (E[0], E[1], col_[(size_t) sp.to], R_ * 0.14f, (0.12f + rnd() * 0.1f) * scale_, 0.006f, 0.1f, 1.006f);
                }
                continue;
            }
            const float x = V[0] + (E[0] - V[0]) * sp.t, y = V[1] + (E[1] - V[1]) * sp.t;
            light (x, y, (sp.play ? 10.0f : 6.0f) * scale_ * 1.6f, tint ({ 1.0f, 0.88f, 0.67f }), sp.play ? 0.9f : 0.3f);
            sparks_[(size_t) kept++] = sp;
        }
        liveSparks_ = kept;

        // the nodes: a glow, a light, and the XY value as a small light beside it
        for (int i = 0; i < kNodes; ++i)
        {
            const float act = act_[(size_t) i], fl = flash_[(size_t) i], dim = v.off[(size_t) i] ? 0.25f : 1.0f;
            flash_[(size_t) i] = fl * std::pow (0.975f, k);
            const float x = px_[(size_t) i][0], y = px_[(size_t) i][1];
            const Rgb c = col_[(size_t) i];
            glow (x, y, R_ * (0.7f + act * 0.6f + fl * 0.5f), c, (0.10f + act * 0.22f + fl * 0.3f) * dim, Layer::smoke);
            light (x, y, R_ * 0.3f * (1.0f + act * 0.5f), c, 0.8f * dim);
            const auto& xy = v.xy[(size_t) i];
            const float ux = std::clamp (xy[0], 0.0f, 1.0f) * 2.0f - 1.0f, uy = std::clamp (xy[1], 0.0f, 1.0f) * 2.0f - 1.0f;
            light (x + ux * std::sqrt (1.0f - uy * uy * 0.5f) * R_, y - uy * std::sqrt (1.0f - ux * ux * 0.5f) * R_, 12.0f * scale_ * 1.6f, c, 0.6f * dim);
        }
        if (v.drifting)
            light (X (v.ghost[0]), Y (v.ghost[1]), R_ * 0.45f, derivaCol, 0.55f);

        composeBackground();
        picDirty_ = true;
    }

    // The background: the sky stretched to the smoke's size, plus the smoke and the glows.
    void StageRenderer::composeBackground()
    {
        uint32_t* out = back_.pixels();
        const float* sm = smoke_.data();
        float* rs = rowSky_.data();
        const auto to8 = [] (float v) noexcept {
            const int i = (int) (v * 255.0f + 0.5f);
            return (uint32_t) (i < 0 ? 0 : (i > 255 ? 255 : i));
        };
        for (int y = 0; y < smokeH_; ++y)
        {
            const Tap ky = skyY_[(size_t) y];
            const float* k0 = &sky_[(size_t) ky.i0 * (size_t) skyW_ * 3];
            const float* k1 = &sky_[(size_t) ky.i1 * (size_t) skyW_ * 3];
            for (int i = 0; i < skyW_ * 3; ++i)
                rs[i] = k0[i] + (k1[i] - k0[i]) * ky.f;
            for (int x = 0; x < smokeW_; ++x, sm += 3)
            {
                const Tap kx = skyX_[(size_t) x];
                const float* a = rs + kx.i0 * 3;
                const float* b = rs + kx.i1 * 3;
                const float r = a[0] + (b[0] - a[0]) * kx.f + sm[0];
                const float g = a[1] + (b[1] - a[1]) * kx.f + sm[1];
                const float bl = a[2] + (b[2] - a[2]) * kx.f + sm[2];
                *out++ = 0xFF000000u | (to8 (r) << 16) | (to8 (g) << 8) | to8 (bl);
            }
        }
    }

    // As the screen shows it: the background stretched (bilinear) and the lights added.
    const kerf::ui::Canvas& StageRenderer::picture() const
    {
        if (! picDirty_)
            return pic_;
        picDirty_ = false;
        const uint32_t* bg = back_.pixels();
        const uint32_t* li = lit_.pixels();
        uint32_t* out = pic_.pixels();
        const int bw = back_.width(), bh = back_.height();
        for (int y = 0; y < h_; ++y)
        {
            const float sy = std::clamp (((float) y + 0.5f) * (float) bh / (float) h_ - 0.5f, 0.0f, (float) bh - 1.0f);
            const int y0 = (int) sy, y1 = std::min (y0 + 1, bh - 1);
            const float fy = sy - (float) y0;
            for (int x = 0; x < w_; ++x)
            {
                const float sx = std::clamp (((float) x + 0.5f) * (float) bw / (float) w_ - 0.5f, 0.0f, (float) bw - 1.0f);
                const int x0 = (int) sx, x1 = std::min (x0 + 1, bw - 1);
                const float fx = sx - (float) x0;
                uint32_t px = 0xFF000000u;
                for (int shift = 0; shift <= 16; shift += 8)
                {
                    const auto c = [&] (int xx, int yy) { return (float) ((bg[(size_t) yy * (size_t) bw + (size_t) xx] >> shift) & 255u); };
                    const float top = c (x0, y0) + (c (x1, y0) - c (x0, y0)) * fx, bottom = c (x0, y1) + (c (x1, y1) - c (x0, y1)) * fx;
                    const int v = (int) (top + (bottom - top) * fy + 0.5f) + (int) ((li[(size_t) y * (size_t) w_ + (size_t) x] >> shift) & 255u);
                    px |= (uint32_t) std::min (255, v) << shift;
                }
                out[(size_t) y * (size_t) w_ + (size_t) x] = px;
            }
        }
        return pic_;
    }

    // ------------------------------------------------------------------------- where things go

    StagePlan planStage (StageSetting setting, const std::vector<ScreenSize>& displays, bool fullscreen)
    {
        StagePlan plan;
        if (setting == StageSetting::off || displays.empty())
            return plan;

        if (displays.size() >= 2)
        {
            // the handheld's own screen is the 640x480 one; without one, the first
            plan.controlsDisplay = 0;
            for (size_t i = 0; i < displays.size(); ++i)
                if (displays[i].w == kScreenW && displays[i].h == kScreenH)
                {
                    plan.controlsDisplay = (int) i;
                    break;
                }
            plan.stageDisplay = plan.controlsDisplay == 0 ? 1 : 0;
            plan.mode = StageMode::otherScreen;
            return plan;
        }

        if (setting == StageSetting::window)
        {
            plan.mode = StageMode::window;
            plan.stageDisplay = 0;
            return plan;
        }

        // One screen that is not the handheld's: the handheld's own went dark for HDMI.
        const ScreenSize& d = displays[0];
        if (fullscreen && ! (d.w == kScreenW && d.h == kScreenH) && d.w >= 800 && d.h >= 600)
        {
            plan.mode = StageMode::inset;
            plan.stageDisplay = 0;
        }
        return plan;
    }

    PanelRect insetPanel (int screenW, int screenH)
    {
        const int s = std::max (1, (int) ((double) screenH * 0.5 / kScreenH));
        const int w = kScreenW * s, h = kScreenH * s;
        const int m = std::max (8, screenH / 40);
        return { std::max (0, screenW - w - m), std::max (0, screenH - h - m), w, h };
    }

    int panelAlpha (double sinceTouch, int seconds)
    {
        if (seconds <= 0)
            return 255;
        return (int) std::lround (255.0 * std::clamp (1.0 - (sinceTouch - seconds) / 0.6, 0.0, 1.0));
    }
}
