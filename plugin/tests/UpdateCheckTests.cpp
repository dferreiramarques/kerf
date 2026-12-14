#include <juce_core/juce_core.h>
#include "../src/UpdateCheck.h"

// The network request itself is not tested here (no DAW, no network in a unit test); what decides
// whether the notice appears is: reading version.json, and comparing versions.
class UpdateCheckTests final : public juce::UnitTest
{
public:
    UpdateCheckTests() : juce::UnitTest ("UpdateCheck", "Kerf") {}

    void runTest() override
    {
        beginTest ("isNewerVersion compares numerically, part by part");
        expect (UpdateCheck::isNewerVersion ("0.2.3", "0.2.2"));
        expect (UpdateCheck::isNewerVersion ("0.10.0", "0.9.3"));
        expect (UpdateCheck::isNewerVersion ("1.0", "0.99.99"));
        expect (UpdateCheck::isNewerVersion ("0.2.2.1", "0.2.2"));
        expect (! UpdateCheck::isNewerVersion ("0.2.2", "0.2.2"));
        expect (! UpdateCheck::isNewerVersion ("0.2.2", "0.2.2.0"));
        expect (! UpdateCheck::isNewerVersion ("0.2.1", "0.2.2"));
        expect (! UpdateCheck::isNewerVersion ("0.9.9", "0.10.0"));

        beginTest ("parseLatestVersion reads the release workflow's version.json");
        expectEquals (UpdateCheck::parseLatestVersion ("{\n  \"version\": \"0.2.3\",\n  \"download\": \"https://kerf.monco.io/#download\"\n}\n"),
                      juce::String ("0.2.3"));
        expectEquals (UpdateCheck::parseLatestVersion ("{\"version\":\" 1.0.0 \"}"), juce::String ("1.0.0"));

        beginTest ("parseLatestVersion rejects anything else");
        expect (UpdateCheck::parseLatestVersion ("").isEmpty());
        expect (UpdateCheck::parseLatestVersion ("<html>404</html>").isEmpty());
        expect (UpdateCheck::parseLatestVersion ("{\"download\":\"x\"}").isEmpty());
        expect (UpdateCheck::parseLatestVersion ("{\"version\":\"<b>9</b>\"}").isEmpty());
        expect (UpdateCheck::parseLatestVersion ("{\"version\":\"1..2\"}").isEmpty());
        expect (UpdateCheck::parseLatestVersion ("{\"version\":\"1.2.3.4.5\"}").isEmpty());
        expect (UpdateCheck::parseLatestVersion ("{\"version\":\"1.2.3-beta\"}").isEmpty());
    }
};

static UpdateCheckTests updateCheckTests;
