#pragma once

// The version of Resona for handhelds: `resona --version` prints it, the log starts with it, the
// menu shows it, and tools/build-release.sh names Resona's package after it (it reads this line,
// so keep it in this form). Resona has its own version, apart from Kerf's (src/version.h).

namespace kerf::resona::app
{
    constexpr const char* kResonaVersion = "0.1.8";
}
