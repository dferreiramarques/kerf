#pragma once

#include <juce_core/juce_core.h>

// Kerf Lite never updates itself. When its editor opens it asks kerf.monco.io/version.json (which
// the release workflow bumps) for the latest version; if that is newer than this build, the editor
// shows a notice with a link to the download page. "Later" hides it until the next version.
//
// One Checker per process, shared by every open editor (SharedResourcePointer), so ten instances in
// a project make one request. The request runs on its own thread, never on the message thread, and
// the destructor cancels it and joins the thread, so nothing outlives the plugin's DLL.
namespace UpdateCheck
{
    inline const char* infoUrl()     { return "https://kerf.monco.io/version.json"; }
    inline const char* downloadUrl() { return "https://kerf.monco.io/#vst-lite"; }

    // "1.2.3" style only: digits separated by dots, 1 to 4 parts.
    inline bool isVersionString (const juce::String& v)
    {
        if (v.isEmpty() || v.length() > 32 || ! v.containsOnly ("0123456789."))
            return false;

        juce::StringArray parts;
        parts.addTokens (v, ".", {});
        if (parts.size() > 4)
            return false;

        for (const auto& p : parts)
            if (p.isEmpty())
                return false;

        return true;
    }

    inline bool isNewerVersion (const juce::String& latest, const juce::String& current)
    {
        juce::StringArray a, b;
        a.addTokens (latest, ".", {});
        b.addTokens (current, ".", {});

        for (int i = 0; i < juce::jmax (a.size(), b.size()); ++i)
        {
            const auto x = i < a.size() ? a[i].getLargeIntValue() : 0;
            const auto y = i < b.size() ? b[i].getLargeIntValue() : 0;
            if (x != y)
                return x > y;
        }

        return false;
    }

    // The "version" field of version.json, or an empty string if the text is not what we expect.
    inline juce::String parseLatestVersion (const juce::String& json)
    {
        const auto parsed = juce::JSON::parse (json);
        const auto v = parsed.getProperty ("version", {}).toString().trim();
        return isVersionString (v) ? v : juce::String();
    }

    // The version the user dismissed with "Later", kept next to other per-user app data.
    inline juce::File dismissedFile()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("Monco").getChildFile ("Kerf Lite").getChildFile ("dismissed-update.txt");
    }

    inline juce::String loadDismissedVersion()
    {
        const auto f = dismissedFile();
        return f.existsAsFile() ? f.loadFileAsString().trim() : juce::String();
    }

    inline void saveDismissedVersion (const juce::String& v)
    {
        const auto f = dismissedFile();
        if (f.getParentDirectory().createDirectory())
            f.replaceWithText (v);
    }

    class Checker final : private juce::Thread
    {
    public:
        Checker() : juce::Thread ("Kerf Lite update check") { startThread (juce::Thread::Priority::low); }

        ~Checker() override
        {
            signalThreadShouldExit();
            {
                const juce::ScopedLock sl (lock);
                if (stream != nullptr)
                    stream->cancel();
            }
            stopThread (10000);
        }

        bool isDone() const noexcept { return done.load(); }

        // Empty until the check is done, and also when it failed (no network, site down, bad file).
        juce::String getLatestVersion() const
        {
            const juce::ScopedLock sl (lock);
            return latestVersion;
        }

    private:
        void run() override
        {
            auto s = std::make_unique<juce::WebInputStream> (juce::URL (infoUrl()), false);
            s->withConnectionTimeout (8000).withExtraHeaders ("Cache-Control: no-cache\r\n");

            {
                const juce::ScopedLock sl (lock);
                if (threadShouldExit())
                {
                    done = true;
                    return;
                }
                stream = s.get();
            }

            juce::String result;
            if (s->connect (nullptr) && s->getStatusCode() == 200 && ! threadShouldExit())
                result = parseLatestVersion (s->readString());

            {
                const juce::ScopedLock sl (lock);
                stream = nullptr;
                latestVersion = result;
            }
            done = true;
        }

        juce::CriticalSection lock;
        juce::WebInputStream* stream = nullptr;
        juce::String latestVersion;
        std::atomic<bool> done { false };

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Checker)
    };
}
