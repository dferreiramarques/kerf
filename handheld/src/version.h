#pragma once

// The version of Kerf for handhelds: `kerf --version` prints it, the log starts with it, the menus
// show it, the self-updater compares it with the release's, and tools/build-release.sh names the
// packages after it (it reads this line, so keep it in this form).

namespace kerf::ui
{
    constexpr const char* kVersion = "0.5.5";
}
