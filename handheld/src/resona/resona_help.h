#pragma once

// Resona's controls help: the gamepad's page and the keyboard's. Plain data, in the words of the
// web app (Portuguese), so a test can check that every line fits the 640-pixel screen (keys and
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
            { "D-PAD",      "cima/baixo: outro nó",        HelpTone::normal },
            { "L1 / R1",    "nó anterior / seguinte",      HelpTone::normal },
            { "L-STICK",    "o XY do nó",                  HelpTone::start },
            { "R-STICK",    "mover o nó: distância=tempo", HelpTone::end },
            { "L2 / R2",    "fino / grosso (premido)",     HelpTone::dim },
            { "A",          "A/B: motor; entrada: on/off", HelpTone::normal },
            { "X",          "repor a posição do nó",       HelpTone::normal },
            { "Y",          "arpejo liga / desliga",       HelpTone::normal },
            { "SELECT",     "página: NÓS / DEFINIÇÕES",    HelpTone::page },
            { "DEFINIÇÕES", "a escala, os motores...",     HelpTone::dim },
            { "D-PAD",      "cima/baixo linha, l/r mudar", HelpTone::normal },
            { "A",          "ligar / desligar um grau",    HelpTone::normal },
            { "B",          "fechar / voltar",             HelpTone::normal },
            { "START",      "menu (ajuda, sair)",          HelpTone::normal },
            { "SEL+START",  "premido 1 s: sair",           HelpTone::normal },
        };

        static const HelpRow keyboard[] = {
            { "Setas",      "cima/baixo: outro nó",        HelpTone::normal },
            { "Q / R",      "nó anterior / seguinte",      HelpTone::normal },
            { "Z/X C/V",    "o XY do nó (X e Y)",          HelpTone::start },
            { "N/M ,/.",    "mover o nó: distância=tempo", HelpTone::end },
            { "Ctrl/Shift", "fino / grosso (premido)",     HelpTone::dim },
            { "Espaço",     "A/B: motor; entrada: on/off", HelpTone::normal },
            { "1",          "repor a posição do nó",       HelpTone::normal },
            { "2",          "arpejo liga / desliga",       HelpTone::normal },
            { "3",          "página: NÓS / DEFINIÇÕES",    HelpTone::page },
            { "DEFINIÇÕES", "a escala, os motores...",     HelpTone::dim },
            { "Setas",      "cima/baixo linha, l/r mudar", HelpTone::normal },
            { "Espaço",     "ligar / desligar um grau",    HelpTone::normal },
            { "Esc",        "fechar / voltar",             HelpTone::normal },
            { "Tab",        "menu (F1 esta ajuda)",        HelpTone::normal },
            { "F11",        "ecrã inteiro liga / desliga", HelpTone::normal },
        };

        static const HelpPage pages[kResonaHelpPages] = {
            { "CONTROLOS: COMANDO", pad, 15,
              "deriva: o XY é a direção e a velocidade; o canto mais perto dá o carácter." },
            { "CONTROLOS: TECLADO", keyboard, 15,
              "Resona ouve a entrada (ou a semente) e responde. Esquerda/direita: página." },
        };

        return pages[index < 0 ? 0 : index >= kResonaHelpPages ? kResonaHelpPages - 1 : index];
    }
}
