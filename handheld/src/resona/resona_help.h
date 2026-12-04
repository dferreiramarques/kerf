#pragma once

// Resona's controls help: the gamepad's page and the keyboard's. Plain data, in English, so a test can check that every line fits the 640-pixel screen (keys and
// descriptions in the 2x font, 16 px a character; the note in the 1x font, 8 px a character).

#include "help_text.h"

namespace kerf::resona::app
{
    using kerf::ui::HelpPage;
    using kerf::ui::HelpRow;
    using kerf::ui::HelpTone;

    constexpr int kResonaHelpPages = 2;

    inline const HelpPage& resonaHelpPage (int index)
    {
        static const HelpRow pad[] = {
            { "D-PAD",      "up/down: another node",       HelpTone::normal },
            { "L1 / R1",    "previous / next node",        HelpTone::normal },
            { "L-STICK",    "the node's XY",               HelpTone::start },
            { "R-STICK",    "move node: distance=time",    HelpTone::end },
            { "L2 / R2",    "fine / coarse (held)",        HelpTone::dim },
            { "A",          "A/B: engine; input: on/off",  HelpTone::normal },
            { "X",          "put the node back",           HelpTone::normal },
            { "Y",          "arpeggio on / off",           HelpTone::normal },
            { "SELECT",     "page: MAP / SETTINGS",        HelpTone::page },
            { "SETTINGS",   "the scale, the engines...",   HelpTone::dim },
            { "D-PAD",      "up/down row, l/r change",     HelpTone::normal },
            { "A",          "turn a degree on / off",      HelpTone::normal },
            { "B",          "close / back",                HelpTone::normal },
            { "START",      "menu: snapshots, help...",    HelpTone::normal },
            { "SEL+START",  "held 1 s: quit",              HelpTone::normal },
        };

        static const HelpRow keyboard[] = {
            { "Arrows",     "up/down: another node",       HelpTone::normal },
            { "Q / R",      "previous / next node",        HelpTone::normal },
            { "Z/X C/V",    "the node's XY (X and Y)",     HelpTone::start },
            { "N/M ,/.",    "move node: distance=time",    HelpTone::end },
            { "Ctrl/Shift", "fine / coarse (held)",        HelpTone::dim },
            { "Space",      "A/B: engine; input: on/off",  HelpTone::normal },
            { "1",          "put the node back",           HelpTone::normal },
            { "2",          "arpeggio on / off",           HelpTone::normal },
            { "3",          "page: MAP / SETTINGS",        HelpTone::page },
            { "SETTINGS",   "the scale, the engines...",   HelpTone::dim },
            { "Arrows",     "up/down row, l/r change",     HelpTone::normal },
            { "Space",      "turn a degree on / off",      HelpTone::normal },
            { "Esc",        "close / back",                HelpTone::normal },
            { "Tab",        "menu: snapshots, help (F1)",  HelpTone::normal },
            { "F11",        "fullscreen on / off",         HelpTone::normal },
        };

        static const HelpPage pages[kResonaHelpPages] = {
            { "CONTROLS: GAMEPAD", pad, 15,
              "drift: its XY is direction and speed; the nearest corner gives the character." },
            { "CONTROLS: KEYBOARD", keyboard, 15,
              "Resona listens to the input (or its seed) and answers. Left/right: page." },
        };

        return pages[index < 0 ? 0 : index >= kResonaHelpPages ? kResonaHelpPages - 1 : index];
    }
}
