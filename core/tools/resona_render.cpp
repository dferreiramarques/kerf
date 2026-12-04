// resona_render: renders Resona's engine to a WAV file, headless, for listening and for comparing
// with the web app.
//
//   resona_render out.wav [--seconds 60] [--seed 1] [--input in.wav] [--set name=value ...]
//
// Without --input the engine listens to its internal seed (as the program does with no
// microphone). --input takes a 16-bit or 32-bit float WAV, mixed to mono and resampled linearly to
// 48 kHz; it loops if shorter than --seconds. --set changes one of P's values (0..1 unless noted):
// drywet volume lvlA lvlB brightA brightB react drone move speed snap texture size reverb chorus
// delay dtime arpVol inGx inGy, and arpOn / inOn (0 or 1), scale / root / engA / engB (numbers).
// The output is 32-bit float stereo at 48 kHz. With the same arguments the file is the same.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "resona/constellation.h"
#include "resona/resona_engine.h"

using namespace kerf::resona;

namespace
{
    constexpr double kRate = 48000.0;

    uint32_t rd32 (const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24); }
    uint16_t rd16 (const unsigned char* p) { return (uint16_t) (p[0] | (p[1] << 8)); }

    // Reads a PCM16 / float32 WAV to mono at 48 kHz. Empty on failure.
    std::vector<float> readWav (const char* path)
    {
        std::vector<float> out;
        FILE* f = std::fopen (path, "rb");
        if (f == nullptr)
            return out;
        std::vector<unsigned char> d;
        unsigned char buf[65536];
        size_t got;
        while ((got = std::fread (buf, 1, sizeof (buf), f)) > 0)
            d.insert (d.end(), buf, buf + got);
        std::fclose (f);
        if (d.size() < 12 || std::memcmp (d.data(), "RIFF", 4) != 0 || std::memcmp (d.data() + 8, "WAVE", 4) != 0)
            return out;

        int format = 0, channels = 0, bits = 0;
        uint32_t rate = 0;
        const unsigned char* data = nullptr;
        size_t dataLen = 0;
        for (size_t pos = 12; pos + 8 <= d.size();)
        {
            const uint32_t len = rd32 (&d[pos + 4]);
            const size_t body = pos + 8;
            if (body + len > d.size())
                break;
            if (std::memcmp (&d[pos], "fmt ", 4) == 0 && len >= 16)
            {
                format = rd16 (&d[body]);
                channels = rd16 (&d[body + 2]);
                rate = rd32 (&d[body + 4]);
                bits = rd16 (&d[body + 14]);
                if (format == 0xFFFE && len >= 26)
                    format = rd16 (&d[body + 24]);
            }
            else if (std::memcmp (&d[pos], "data", 4) == 0)
            {
                data = &d[body];
                dataLen = len;
            }
            pos = body + len + (len & 1);
        }
        const bool pcm16 = format == 1 && bits == 16, f32 = format == 3 && bits == 32;
        if (data == nullptr || channels < 1 || rate == 0 || ! (pcm16 || f32))
            return out;

        const size_t frame = (size_t) channels * (bits / 8), frames = dataLen / frame;
        std::vector<float> mono (frames);
        for (size_t i = 0; i < frames; ++i)
        {
            float s = 0;
            for (int c = 0; c < channels; ++c)
            {
                const unsigned char* p = data + i * frame + (size_t) c * (bits / 8);
                if (pcm16)
                    s += (float) (int16_t) rd16 (p) / 32768.0f;
                else
                {
                    float v;
                    std::memcpy (&v, p, 4);
                    s += v;
                }
            }
            mono[i] = s / (float) channels;
        }
        if (rate == (uint32_t) kRate)
            return mono;

        const double step = (double) rate / kRate;
        const size_t n = (size_t) ((double) frames / step);
        out.resize (n);
        for (size_t i = 0; i < n; ++i)
        {
            const double x = (double) i * step;
            const size_t a = (size_t) x, b = std::min (a + 1, frames - 1);
            out[i] = mono[a] + (mono[b] - mono[a]) * (float) (x - (double) a);
        }
        return out;
    }

    bool writeWav (const char* path, const std::vector<float>& stereo)
    {
        FILE* f = std::fopen (path, "wb");
        if (f == nullptr)
            return false;
        auto w32 = [&] (uint32_t v) { unsigned char b[4] = { (unsigned char) v, (unsigned char) (v >> 8), (unsigned char) (v >> 16), (unsigned char) (v >> 24) }; std::fwrite (b, 1, 4, f); };
        auto w16 = [&] (uint16_t v) { unsigned char b[2] = { (unsigned char) v, (unsigned char) (v >> 8) }; std::fwrite (b, 1, 2, f); };
        const uint32_t bytes = (uint32_t) (stereo.size() * 4);
        std::fwrite ("RIFF", 1, 4, f); w32 (36 + bytes); std::fwrite ("WAVE", 1, 4, f);
        std::fwrite ("fmt ", 1, 4, f); w32 (16); w16 (3); w16 (2); w32 ((uint32_t) kRate); w32 ((uint32_t) kRate * 8); w16 (8); w16 (32);
        std::fwrite ("data", 1, 4, f); w32 (bytes);
        std::fwrite (stereo.data(), 4, stereo.size(), f);
        return std::fclose (f) == 0;
    }

    bool setParam (Params& p, const std::string& kv)
    {
        const size_t eq = kv.find ('=');
        if (eq == std::string::npos)
            return false;
        const std::string k = kv.substr (0, eq);
        const float v = (float) std::atof (kv.c_str() + eq + 1);
        struct { const char* name; float* field; } floats[] = {
            { "drywet", &p.drywet }, { "volume", &p.volume }, { "lvlA", &p.lvlA }, { "lvlB", &p.lvlB },
            { "brightA", &p.brightA }, { "brightB", &p.brightB }, { "react", &p.react }, { "drone", &p.drone },
            { "move", &p.move }, { "speed", &p.speed }, { "snap", &p.snap }, { "texture", &p.texture },
            { "size", &p.size }, { "reverb", &p.reverb }, { "chorus", &p.chorus }, { "delay", &p.delay },
            { "dtime", &p.dtime }, { "arpVol", &p.arpVol }, { "inGx", &p.inGx }, { "inGy", &p.inGy },
        };
        for (auto& f : floats)
            if (k == f.name) { *f.field = v; return true; }
        if (k == "arpOn") { p.arpOn = v != 0.0f; return true; }
        if (k == "inOn") { p.inOn = v != 0.0f; return true; }
        if (k == "scale") { p.scale = (Scale) (int) v; return true; }
        if (k == "root") { p.root = (int) v; return true; }
        if (k == "engA") { p.engA = (EngineType) (int) v; return true; }
        if (k == "engB") { p.engB = (EngineType) (int) v; return true; }
        return false;
    }
}

int main (int argc, char** argv)
{
    if (argc < 2 || argv[1][0] == '-')
    {
        std::fprintf (stderr, "usage: resona_render out.wav [--seconds 60] [--seed 1] [--input in.wav] [--set name=value ...]\n");
        return 2;
    }
    const char* outPath = argv[1];
    double seconds = 60.0;
    uint32_t seed = 1;
    std::vector<float> input;
    EngineState s;

    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--seconds" && more) seconds = std::atof (argv[++i]);
        else if (a == "--seed" && more) seed = (uint32_t) std::strtoul (argv[++i], nullptr, 10);
        else if (a == "--input" && more)
        {
            input = readWav (argv[++i]);
            if (input.empty()) { std::fprintf (stderr, "cannot read %s (16-bit or float WAV)\n", argv[i]); return 1; }
        }
        else if (a == "--set" && more)
        {
            if (! setParam (s.p, argv[++i])) { std::fprintf (stderr, "unknown --set %s\n", argv[i]); return 2; }
        }
        else { std::fprintf (stderr, "unknown argument %s\n", a.c_str()); return 2; }
    }

    Constellation c;
    s.d = c.derive (s.p);
    s.inputPresent = ! input.empty();

    auto e = std::make_unique<ResonaEngine>();
    e->prepare (kRate, seed, s);

    const int block = 512;
    const size_t frames = (size_t) (seconds * kRate);
    std::vector<float> out (frames * 2);
    std::vector<float> in (block);
    for (size_t pos = 0; pos < frames; pos += block)
    {
        const int n = (int) std::min<size_t> (block, frames - pos);
        if (! input.empty())
            for (int i = 0; i < n; ++i)
                in[(size_t) i] = input[(pos + (size_t) i) % input.size()];
        e->render (out.data() + pos * 2, n, input.empty() ? nullptr : in.data());
    }

    double sq = 0;
    float peak = 0;
    for (float x : out) { sq += (double) x * x; peak = std::max (peak, std::fabs (x)); }
    const double rms = std::sqrt (sq / (double) std::max<size_t> (1, out.size()));
    if (! writeWav (outPath, out)) { std::fprintf (stderr, "cannot write %s\n", outPath); return 1; }
    std::printf ("%s: %.1f s, seed %u, %s; rms %.1f dBFS, peak %.1f dBFS; %u notes, %u chord changes\n", outPath, seconds, seed,
                 input.empty() ? "internal seed" : "input file", 20.0 * std::log10 (std::max (rms, 1e-9)),
                 20.0 * std::log10 (std::max (peak, 1e-9f)), (unsigned) (e->status().notes[0].load() + e->status().notes[1].load()),
                 (unsigned) e->status().chords.load());
    return 0;
}
