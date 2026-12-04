#!/bin/bash
# Resona launcher for PortMaster (aarch64 handhelds such as the Anbernic RG35XX H).
# Written for muOS on an RG35XX H, like Kerf's launcher.

# Where this launcher is (on muOS: ROMS/Ports), so the updater can replace it too.
LAUNCHER="$(readlink -f "$0" 2>/dev/null || echo "$0")"

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

source $controlfolder/control.txt
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"

get_controls

GAMEDIR=/$directory/ports/resona
cd "$GAMEDIR" || exit 1

> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

export LD_LIBRARY_PATH="$GAMEDIR/libs.${DEVICE_ARCH}:$LD_LIBRARY_PATH"
export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"

# Resona reads the pad through SDL itself, so gptokeyb is not started (it would add keyboard keys
# on top of the pad). The way out is built in: hold SELECT + START for one second.

chmod +x "$GAMEDIR/resona.${DEVICE_ARCH}" 2>/dev/null

# Updates are only done from Resona's Start menu ("check for updates", which runs resona/update.sh):
# it puts the new launcher here too. Nothing is checked or downloaded at start.
export RESONA_LAUNCHER="$LAUNCHER"

pm_platform_helper "$GAMEDIR/resona.${DEVICE_ARCH}"
"./resona.${DEVICE_ARCH}" --fullscreen

pm_finish
