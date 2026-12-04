#pragma once

// The constellation (resona.html, "constellation model"): where the nodes are, which two
// parameters each node's XY pad moves, and what the distances mean (computeDerived: D). Also the
// deriva node's drift: its pad is a vector (direction, speed), and a "ghost" sweeps from the node
// to the edge in that direction and back; the sound's character follows the ghost.
//
// Positions are normalised to the stage (0..1 both ways). The handheld's screen is landscape, so
// the web app's landscape rules apply (the long axis, x, counts 1.6 times in distances).

#include <algorithm>
#include <array>
#include <cmath>

#include "params.h"

namespace kerf::resona
{
    enum class Node : int { entrada, sala, vida, A, B, voz, grao, espaco, eco, saida, deriva };
    constexpr int kNodes = 11;

    struct NodeInfo
    {
        const char* id;          // the web app's id (also the name on screen)
        float defX, defY;        // DEFAULT_POS (landscape)
    };

    inline const NodeInfo& nodeInfo (Node n) noexcept
    {
        static const NodeInfo info[kNodes] = {
            { "entrada", 0.06f, 0.50f },
            { "sala", 0.27f, 0.50f },
            { "vida", 0.42f, 0.18f },
            { "A", 0.55f, 0.34f },
            { "B", 0.55f, 0.68f },
            { "voz", 0.69f, 0.50f },
            { "grão", 0.40f, 0.84f },
            { "espaço", 0.82f, 0.28f },
            { "eco", 0.82f, 0.74f },
            { "saída", 0.95f, 0.50f },
            { "deriva", 0.45f, 0.50f },
        };
        return info[std::clamp ((int) n, 0, kNodes - 1)];
    }

    // The two parameters of a node's XY pad (pnode(id, label, kx, ky, ...)). For deriva they are the
    // drift vector (dvx, dvy); for entrada, the input's pan and gain.
    inline std::array<float*, 2> nodeParams (Params& p, Node n) noexcept
    {
        switch (n)
        {
            case Node::entrada: return { &p.inGx, &p.inGy };
            case Node::sala: return { &p.snap, &p.envsens };
            case Node::vida: return { &p.speed, &p.move };
            case Node::A: return { &p.brightA, &p.lvlA };
            case Node::B: return { &p.brightB, &p.lvlB };
            case Node::voz: return { &p.react, &p.drone };
            case Node::grao: return { &p.size, &p.texture };
            case Node::espaco: return { &p.chorus, &p.reverb };
            case Node::eco: return { &p.dtime, &p.delay };
            case Node::saida: return { &p.drywet, &p.volume };
            case Node::deriva: return { &p.dvx, &p.dvy };
        }
        return { &p.snap, &p.envsens };
    }

    struct DerivaVec { float m = 0, dx = 0, dy = 0; };

    // derivaVec(): the pad's centre is "no drift"; within 0.1 of it too.
    inline DerivaVec derivaVec (const Params& p) noexcept
    {
        const float vx = p.dvx * 2.0f - 1.0f, vy = -(p.dvy * 2.0f - 1.0f);
        const float h = std::hypot (vx, vy);
        const float m = std::min (1.0f, h);
        if (m < 0.1f)
            return {};
        return { (m - 0.1f) / 0.9f, vx / h, vy / h };
    }

    class Constellation
    {
    public:
        Constellation() { resetLayout(); }

        void resetLayout() noexcept
        {
            for (int i = 0; i < kNodes; ++i)
                pos_[i] = { nodeInfo ((Node) i).defX, nodeInfo ((Node) i).defY };
            ph_ = s_ = 0.0f;
            last_ = {};
            lastL_ = 0.0f;
            live_ = pos_[(int) Node::deriva];
        }

        std::array<float, 2> position (Node n) const noexcept { return pos_[(int) n]; }
        void setPosition (Node n, float x, float y) noexcept { pos_[(int) n] = { std::clamp (x, 0.0f, 1.0f), std::clamp (y, 0.0f, 1.0f) }; }
        void resetPosition (Node n) noexcept { pos_[(int) n] = { nodeInfo (n).defX, nodeInfo (n).defY }; }

        // Where the drift's ghost is now (the character follows it).
        std::array<float, 2> derivaLive() const noexcept { return live_; }

        // ndist(): distance with the long screen axis counting 1.6 times.
        float distance (Node a, Node b) const noexcept
        {
            const auto p = pos_[(int) a], q = pos_[(int) b];
            return std::hypot ((p[0] - q[0]) * 1.6f, p[1] - q[1]);
        }

        // derivaStep(dt): one sweep out and back takes ~65 s at the slowest, ~3 s at the fastest.
        void step (const Params& p, float dt) noexcept
        {
            const auto a = pos_[(int) Node::deriva];
            const DerivaVec v = derivaVec (p);
            float L = 0.0f;
            if (v.m > 0.0f)
            {
                const float inf = 1e30f;
                const float tx = v.dx > 0 ? (1.0f - a[0]) / v.dx : (v.dx < 0 ? -a[0] / v.dx : inf);
                const float ty = v.dy > 0 ? (1.0f - a[1]) / v.dy : (v.dy < 0 ? -a[1] / v.dy : inf);
                L = std::max (0.0f, std::min (tx, ty));
                ph_ = std::fmod (ph_ + dt * (0.015f + 0.3f * v.m * v.m), 1.0f);
                const float tri = 1.0f - std::fabs (1.0f - 2.0f * ph_);
                const float target = tri * tri * (3.0f - 2.0f * tri);
                s_ += (target - s_) * std::min (1.0f, dt * 6.0f);
                last_ = v;
                lastL_ = L;
            }
            else
            {
                s_ += (0.0f - s_) * std::min (1.0f, dt * 1.5f);
                if (s_ < 0.002f)
                    ph_ = 0.0f;
            }
            const float dx = v.m > 0 ? v.dx : last_.dx, dy = v.m > 0 ? v.dy : last_.dy;
            const float len = (v.m > 0 ? L : lastL_) * s_;
            live_ = { std::clamp (a[0] + dx * len, 0.0f, 1.0f), std::clamp (a[1] + dy * len, 0.0f, 1.0f) };
        }

        // computeDerived(): D from the positions and P.
        Derived derive (const Params& p) const noexcept
        {
            Derived d;
            const float unit = beatUnit (p.speed);
            auto steps = [] (float x) { return std::max (1, std::min (16, (int) std::lround (x * 12.0f))); };
            d.stepsA = steps (distance (Node::vida, Node::A));
            d.stepsB = steps (distance (Node::vida, Node::B));
            d.beatA = (float) d.stepsA * unit;
            d.beatB = (float) d.stepsB * unit;
            d.delay = std::min (1.9f, (float) delaySteps (p.dtime) * unit);
            d.send = std::clamp (1.4f - distance (Node::entrada, Node::sala) * 1.6f, 0.0f, 1.0f);
            d.grainBack = std::min (4.6f, 0.12f + distance (Node::grao, Node::sala) * 4.0f);
            d.predelay = std::min (0.3f, distance (Node::espaco, Node::saida) * 0.3f);
            d.vocLP = std::clamp (45.0f - distance (Node::voz, Node::sala) * 35.0f, 5.0f, 45.0f);

            // character: each corner is a pole; the weight falls off with distance (centre = clean)
            const auto dp = live_;
            auto w = [&] (float px, float py) {
                const float x = std::clamp (1.0f - std::hypot ((dp[0] - px) * 1.6f, dp[1] - py) / 0.85f, 0.0f, 1.0f);
                return std::pow (x, 1.5f);
            };
            d.charPcm = w (0, 0);
            d.charFm = w (1, 0);
            d.charGrain = w (0, 1);
            d.charNoise = w (1, 1);

            auto xp = [&] (Node n) { return pos_[(int) n][0] * 2.0f - 1.0f; };
            d.panA = std::clamp (xp (Node::A) * 1.3f, -1.0f, 1.0f) * 0.8f;
            d.panB = std::clamp (xp (Node::B) * 1.3f, -1.0f, 1.0f) * 0.8f;
            d.derivaM = derivaVec (p).m;
            return d;
        }

    private:
        std::array<float, 2> pos_[kNodes];
        std::array<float, 2> live_ {};
        float ph_ = 0.0f, s_ = 0.0f, lastL_ = 0.0f;
        DerivaVec last_;
    };
}
