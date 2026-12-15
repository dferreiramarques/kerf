#pragma once

// USB MIDI without a kernel driver.
//
// Some handheld kernels (muOS on the RG35XX H is one) are built without the USB audio / MIDI
// driver, so a class-compliant USB MIDI keyboard shows up on the USB bus but nothing reads it.
// Kerf then reads the keyboard itself, through the kernel's generic USB interface (usbfs).
//
// This header holds the parts that need no operating system calls, so the tests can run
// anywhere:
//   - parsing the descriptors of a USB device,
//   - finding its MIDI Streaming interfaces and their input and output endpoints,
//   - decoding the 4-byte "USB-MIDI event packets" the device sends, and encoding the ones it is sent,
//   - looking for such devices in (a copy of) /sys/bus/usb/devices.
// Claiming the interface and queueing the transfers is in usb_midi_io.h and midi_io.cpp (Linux only).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "midi.h"
#include "usb_sysfs.h"

namespace kerf::ui::usbmidi
{
    // ------------------------------------------------------------------------------ descriptors

    struct Endpoint
    {
        uint8_t address = 0;       // bit 7 set = IN (device to host)
        uint8_t attributes = 0;    // bits 1..0: 2 = bulk, 3 = interrupt
        uint16_t maxPacket = 0;

        bool isIn() const noexcept { return (address & 0x80) != 0; }
        int transferType() const noexcept { return attributes & 3; }
        bool bulkOrInterrupt() const noexcept { return transferType() == 2 || transferType() == 3; }
        bool carriesMidi() const noexcept { return isIn() && bulkOrInterrupt(); }          // MIDI from the device
        bool carriesMidiOut() const noexcept { return ! isIn() && bulkOrInterrupt(); }     // MIDI to the device
    };

    struct Interface            // one alternate setting of one interface
    {
        uint8_t number = 0;
        uint8_t alt = 0;
        uint8_t cls = 0;
        uint8_t sub = 0;
        uint8_t proto = 0;
        std::vector<Endpoint> endpoints;
    };

    struct Configuration
    {
        uint8_t value = 0;                  // bConfigurationValue
        std::vector<Interface> interfaces;
    };

    // One MIDI Streaming interface (audio class 1, subclass 3): the endpoints that carry MIDI from
    // the device (inputs) and to it (outputs). A keyboard may have only inputs, a synth module only
    // outputs; most have both.
    struct Stream
    {
        int interfaceNumber = 0;
        int alt = 0;                        // the alternate setting that has the endpoints
        std::vector<Endpoint> inputs;
        std::vector<Endpoint> outputs;
    };

    // Parses what the kernel shows as /sys/bus/usb/devices/<device>/descriptors: the 18-byte
    // device descriptor, then every configuration descriptor followed by its interface and
    // endpoint descriptors. Anything that does not fit is ignored.
    inline std::vector<Configuration> parseDescriptors (const uint8_t* data, size_t size)
    {
        std::vector<Configuration> out;
        size_t at = 0;

        if (size >= 18 && data[0] == 18 && data[1] == 1)
            at = 18;

        while (at + 2 <= size)
        {
            const size_t length = data[at];
            const int type = data[at + 1];

            if (length < 2 || at + length > size)
                break;

            if (type == 2 && length >= 9)
            {
                Configuration c;
                c.value = data[at + 5];
                out.push_back (std::move (c));
            }
            else if (type == 4 && length >= 9 && ! out.empty())
            {
                Interface i;
                i.number = data[at + 2];
                i.alt = data[at + 3];
                i.cls = data[at + 5];
                i.sub = data[at + 6];
                i.proto = data[at + 7];
                out.back().interfaces.push_back (std::move (i));
            }
            else if (type == 5 && length >= 7 && ! out.empty() && ! out.back().interfaces.empty())
            {
                Endpoint e;
                e.address = data[at + 2];
                e.attributes = data[at + 3];
                e.maxPacket = (uint16_t) (data[at + 4] | (data[at + 5] << 8));
                out.back().interfaces.back().endpoints.push_back (e);
            }

            at += length;
        }

        return out;
    }

    inline const Configuration* findConfiguration (const std::vector<Configuration>& all, int value)
    {
        for (const auto& c : all)
            if (c.value == value)
                return &c;

        return all.empty() ? nullptr : &all.front();
    }

    // Every MIDI Streaming interface that has an input or an output endpoint. When an interface has
    // several alternate settings the lowest one with such an endpoint is used (setting 0 is the
    // classic MIDI 1.0 one; a later one may be MIDI 2.0).
    inline std::vector<Stream> findMidiStreams (const Configuration& cfg)
    {
        auto hasMidi = [] (const Interface& i)
        {
            return std::any_of (i.endpoints.begin(), i.endpoints.end(), [] (const Endpoint& e) { return e.carriesMidi() || e.carriesMidiOut(); });
        };

        std::vector<Stream> out;
        std::vector<int> seen;

        for (const auto& first : cfg.interfaces)
        {
            if (first.cls != 1 || first.sub != 3 || std::find (seen.begin(), seen.end(), (int) first.number) != seen.end())
                continue;

            seen.push_back (first.number);
            const Interface* best = nullptr;

            for (const auto& alt : cfg.interfaces)
                if (alt.number == first.number && alt.cls == 1 && alt.sub == 3 && hasMidi (alt) && (best == nullptr || alt.alt < best->alt))
                    best = &alt;

            if (best == nullptr)
                continue;

            Stream s;
            s.interfaceNumber = best->number;
            s.alt = best->alt;

            for (const auto& e : best->endpoints)
            {
                if (e.carriesMidi())
                    s.inputs.push_back (e);
                else if (e.carriesMidiOut())
                    s.outputs.push_back (e);
            }

            out.push_back (std::move (s));
        }

        return out;
    }

    // ---------------------------------------------------------------------------- event packets

    // USB-MIDI 1.0 sends 4-byte packets: the high nibble of the first byte is the cable (a
    // virtual MIDI port), the low nibble the "code index number", which says how many of the
    // next three bytes are MIDI.
    inline int packetBytes (int codeIndex) noexcept
    {
        static const int bytes[16] = { 0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1 };
        return bytes[codeIndex & 15];
    }

    // Turns the packets of one finished transfer into channel messages. Each cable has its own
    // parser, so a SysEx dump on one cable cannot disturb the notes on another.
    class PacketDecoder
    {
    public:
        template <typename Deliver>
        void feed (const uint8_t* data, size_t size, Deliver&& deliver)
        {
            for (size_t at = 0; at + 4 <= size; at += 4)
            {
                const int cable = data[at] >> 4;
                const int count = packetBytes (data[at] & 15);
                kerf::MidiMessage m;

                for (int k = 0; k < count; ++k)
                    if (parsers_[cable].feed (data[at + 1 + (size_t) k], m))
                        deliver (m);
            }
        }

        void reset() noexcept
        {
            for (auto& p : parsers_)
                p.reset();
        }

    private:
        kerf::MidiParser parsers_[16];
    };

    // How many bytes a MIDI message that starts with `status` has, the status included; 0 for a
    // byte that does not start a message of fixed length (SysEx, its end, data, undefined).
    inline int messageLength (uint8_t status) noexcept
    {
        if (status < 0x80)
            return 0;

        if (status < 0xF0)
            return (status & 0xE0) == 0xC0 ? 2 : 3;     // program change and channel pressure have one data byte

        switch (status)
        {
            case 0xF1: case 0xF3: return 2;             // time code quarter frame, song select
            case 0xF2: return 3;                        // song position
            case 0xF6: case 0xF8: case 0xFA: case 0xFB: case 0xFC: case 0xFE: case 0xFF: return 1;
            default: return 0;                          // F0 / F7 (SysEx) and the undefined F4 F5 F9 FD
        }
    }

    // Turns one complete MIDI message into USB-MIDI event packets for `cable` and appends them to
    // `out`. A SysEx message (F0 ... F7, data bytes only in between) is cut into packets of three
    // bytes, the last one saying how many bytes it ends with. Returns false, and appends nothing,
    // for anything that is not exactly one well-formed message.
    inline bool encodeMessage (int cable, const uint8_t* bytes, size_t size, std::vector<uint8_t>& out)
    {
        if (bytes == nullptr || size == 0 || cable < 0 || cable > 15)
            return false;

        const uint8_t head = (uint8_t) (cable << 4);
        const uint8_t status = bytes[0];

        if (status == 0xF0)
        {
            if (size < 2 || bytes[size - 1] != 0xF7)
                return false;

            for (size_t i = 1; i + 1 < size; ++i)
                if (bytes[i] >= 0x80)
                    return false;

            for (size_t at = 0; at < size; at += 3)
            {
                const size_t left = size - at;
                const size_t n = std::min<size_t> (left, 3);
                const bool last = left <= 3;
                const uint8_t cin = last ? (uint8_t) (4 + n) : 4;    // 4: goes on; 5, 6, 7: ends with 1, 2, 3 bytes
                out.push_back ((uint8_t) (head | cin));

                for (size_t k = 0; k < 3; ++k)
                    out.push_back (k < n ? bytes[at + k] : 0);
            }

            return true;
        }

        const int length = messageLength (status);

        if (length == 0 || (size_t) length != size)
            return false;

        for (size_t i = 1; i < size; ++i)
            if (bytes[i] >= 0x80)
                return false;

        uint8_t cin = 0;

        if (status < 0xF0)
            cin = (uint8_t) (status >> 4);              // channel messages: the code index is the status nibble
        else if (status >= 0xF8)
            cin = 0x0F;                                 // real time: one byte
        else
            cin = length == 1 ? 0x05 : (length == 2 ? 0x02 : 0x03);   // system common of 1, 2 or 3 bytes

        out.push_back ((uint8_t) (head | cin));

        for (int k = 0; k < 3; ++k)
            out.push_back (k < length ? bytes[k] : 0);

        return true;
    }

    // ------------------------------------------------------------------------- finding devices

    struct Candidate
    {
        std::string name;           // the kernel's name for the device, e.g. "4-1"
        std::string title;          // "M-Audio Oxygen Pro Mini"
        int vendor = 0;
        int product = 0;
        int bus = 0;                // -> /dev/bus/usb/<bus>/<device>
        int device = 0;
        int major = 0;              // from the device's "dev" attribute, to make the node when it is missing
        int minor = 0;
        Stream stream;
        std::string driver;         // the kernel driver bound to the interface; empty = none

        std::string key() const
        {
            return std::to_string (bus) + ":" + std::to_string (device) + ":" + std::to_string (stream.interfaceNumber);
        }
    };

    // Any USB device that was looked at, MIDI or not. Kerf writes one line about each to its log,
    // which is what tells why a keyboard is (or is not) picked up.
    struct Device
    {
        std::string name;
        std::string title;
        int vendor = 0;
        int product = 0;
        int bus = 0;
        int device = 0;
        std::string interfaces;     // "1.1 1.3": class.subclass of each interface, once each
        bool readable = true;       // false when the descriptors could not be read or understood
        bool midi = false;          // has a MIDI Streaming interface with an input or an output

        std::string key() const { return std::to_string (bus) + ":" + std::to_string (device); }
    };

    struct Scan
    {
        std::vector<Device> devices;
        std::vector<Candidate> candidates;
    };

    namespace detail
    {
        using usbsys::readBytes;
        using usbsys::readLine;
        using usbsys::readNumber;
    }

    // Looks at every USB device in `devicesDir` (normally /sys/bus/usb/devices). `candidates` are
    // the MIDI Streaming interfaces; their `driver` tells whether the kernel already has a driver
    // for the interface, and only the ones without one need Kerf's own reading.
    inline Scan look (const std::filesystem::path& devicesDir)
    {
        namespace fs = std::filesystem;
        Scan out;
        std::error_code ec;

        for (const auto& entry : fs::directory_iterator (devicesDir, ec))
        {
            const std::string name = entry.path().filename().string();

            if (! usbsys::isDeviceName (name))
                continue;

            const fs::path base = devicesDir / name;
            const auto blob = detail::readBytes (base / "descriptors");
            const auto configs = parseDescriptors (blob.data(), blob.size());
            const usbsys::Identity id = usbsys::readIdentity (devicesDir, name);
            const std::string title = id.title;
            const int major = id.major, minor = id.minor;

            Device d;
            d.name = name;
            d.title = title.empty() ? "USB device" : title;
            d.vendor = id.vendor;
            d.product = id.product;
            d.bus = id.bus;
            d.device = id.device;

            const Configuration* cfg = nullptr;

            if (! configs.empty())
            {
                const int active = (int) detail::readNumber (base / "bConfigurationValue", 10, configs.front().value);
                cfg = findConfiguration (configs, active);
            }

            if (cfg == nullptr)
            {
                // Still worth a line in the log: it is the reason a keyboard is not picked up.
                d.readable = false;
                d.interfaces = "unknown (" + std::to_string (blob.size()) + " bytes of descriptors could be read)";
                out.devices.push_back (std::move (d));
                continue;
            }

            const auto streams = findMidiStreams (*cfg);
            d.midi = ! streams.empty();

            for (const auto& i : cfg->interfaces)
            {
                const std::string kind = std::to_string ((int) i.cls) + "." + std::to_string ((int) i.sub);

                if ((" " + d.interfaces + " ").find (" " + kind + " ") == std::string::npos)
                    d.interfaces += (d.interfaces.empty() ? "" : " ") + kind;
            }

            out.devices.push_back (d);

            if (streams.empty())
                continue;

            for (const auto& s : streams)
            {
                Candidate c;
                c.name = name;
                c.title = title.empty() ? "USB MIDI device" : title;
                c.vendor = d.vendor;
                c.product = d.product;
                c.bus = d.bus;
                c.device = d.device;
                c.major = major;
                c.minor = minor;
                c.stream = s;

                c.driver = usbsys::driverOf (devicesDir, name, (int) cfg->value, s.interfaceNumber);

                if (c.bus > 0 && c.device > 0)
                    out.candidates.push_back (std::move (c));
            }
        }

        const auto byKey = [] (const auto& a, const auto& b) { return a.key() < b.key(); };
        std::sort (out.candidates.begin(), out.candidates.end(), byKey);
        std::sort (out.devices.begin(), out.devices.end(), byKey);
        return out;
    }

    inline std::vector<Candidate> scan (const std::filesystem::path& devicesDir)
    {
        return look (devicesDir).candidates;
    }
}
