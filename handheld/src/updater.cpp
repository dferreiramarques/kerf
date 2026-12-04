#include "updater.h"

#include <cstdio>
#include <sstream>

namespace kerf::ui
{
    namespace
    {
        // A word for the shell: in single quotes, with any single quote in it closed, escaped and reopened.
        std::string quoted (const std::string& s)
        {
            std::string out = "'";

            for (const char ch : s)
            {
                if (ch == '\'')
                    out += "'\\''";
                else
                    out += ch;
            }

            return out + "'";
        }
    }

    UpdateResult parseUpdateOutput (const std::string& output)
    {
        UpdateResult r;
        std::istringstream in (output);
        std::string line, last;

        while (std::getline (in, line))
        {
            if (! line.empty() && line.back() == '\r')
                line.pop_back();

            if (line.empty())
                continue;

            if (line.rfind ("result:", 0) == 0)
                last = line.substr (7);
            else
                r.lines.push_back (line);
        }

        std::istringstream words (last);
        std::string what;
        words >> what >> r.version;

        if (what == "uptodate")        r.kind = UpdateResult::Kind::upToDate;
        else if (what == "available")  r.kind = UpdateResult::Kind::available;
        else if (what == "installed")  r.kind = UpdateResult::Kind::installed;
        else if (what == "offline")    r.kind = UpdateResult::Kind::offline;
        else                           r.kind = UpdateResult::Kind::failed;

        // A version is only trusted where one belongs, and only made of digits and points.
        const bool wantsVersion = r.kind == UpdateResult::Kind::upToDate || r.kind == UpdateResult::Kind::available
                                  || r.kind == UpdateResult::Kind::installed;
        const bool plain = ! r.version.empty() && r.version.size() <= 16
                           && r.version.find_first_not_of ("0123456789.") == std::string::npos;

        if (! wantsVersion)
            r.version.clear();
        else if (! plain)
            r = UpdateResult { UpdateResult::Kind::failed, {}, std::move (r.lines) };

        return r;
    }

    Updater scriptUpdater (const std::filesystem::path& programDir, const std::string& programName, const std::string& launcher)
    {
#if defined(__linux__)
        const auto script = programDir / "update.sh";
        std::error_code ec;

        if (! std::filesystem::is_regular_file (script, ec))
            return {};

        const std::string base = "bash " + quoted (script.string()) + " " + quoted (programDir.string()) + " "
                                 + quoted (launcher) + " " + quoted (programName) + " ";

        return [base] (bool install)
        {
            const std::string command = base + (install ? "install" : "check") + " 2>&1";
            std::string output;

            if (FILE* pipe = ::popen (command.c_str(), "r"))
            {
                char buffer[512];

                while (std::fgets (buffer, sizeof buffer, pipe) != nullptr && output.size() < 64 * 1024)
                    output += buffer;

                ::pclose (pipe);
            }

            return parseUpdateOutput (output);
        };
#else
        (void) programDir; (void) programName; (void) launcher;
        return {};
#endif
    }
}
