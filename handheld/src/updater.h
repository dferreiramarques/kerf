#pragma once

// "Update Kerf" in the settings: asks the PortMaster package's own updater (kerf/update.sh, the one
// Kerf.sh runs before each start) whether the GitHub release has a newer Kerf, and puts it in place.
// The script does the network, the SHA-256 check and the file swapping; this only runs it and reads
// the last line it prints ("result: <what> [version]").

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace kerf::ui
{
    struct UpdateResult
    {
        enum class Kind
        {
            upToDate,    // `version` is the one installed
            available,   // `version` is the newer one
            installed,   // `version` is the one now in place: start it
            offline,     // GitHub was not reachable
            failed       // anything else (the log has the script's lines)
        };

        Kind kind = Kind::failed;
        std::string version;
        std::vector<std::string> lines;   // what the script said, for the log
    };

    // What the app calls: check only (`install` false) or check and install. It blocks for as long as
    // the script runs (seconds; a download may take a minute), so the app runs it off the UI thread.
    using Updater = std::function<UpdateResult (bool install)>;

    // Reads the script's output: its last "result:" line decides; no such line is a failure.
    UpdateResult parseUpdateOutput (const std::string& output);

    // The real one: runs `bash <dir>/update.sh <dir> <launcher> <program> check|install`, where
    // `launcher` is Kerf.sh (it is updated too; empty leaves it as it is). Returns nothing (an
    // empty function) where there is no update.sh next to the program, or not on Linux.
    Updater scriptUpdater (const std::filesystem::path& programDir, const std::string& programName, const std::string& launcher);
}
