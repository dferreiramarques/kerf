#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "midi.h"

namespace kerf::ui
{
    namespace usbos { class UsbOs; }

    // A device, or one port of a device, that MIDI can be sent to.
    struct MidiOutputInfo
    {
        std::string id;             // what send() takes: "usb:<bus>:<device>:<interface>", or a raw MIDI node's path
        std::string name;           // for people: "Behringer TD-3", "CRAFTsynth (/dev/snd/midiC1D0)"
        bool usbDirect = false;     // written by Kerf itself through usbfs (no kernel driver)
    };

    // One message waiting to be sent, as send() received it.
    struct MidiOutgoing
    {
        std::string target;         // an output's id, or empty for every output
        std::vector<uint8_t> bytes;
    };

    // Every USB / class-compliant MIDI device, both ways: the channel messages that come in go to the
    // engine's MidiInbox (which the audio thread drains), and send() writes messages out. Devices can
    // be plugged in and out at any time: a small background thread looks for changes about once a
    // second, and the same thread does all the reading and writing.
    //
    //   Linux    raw MIDI device files (/dev/snd/midiC*D*), no ALSA library needed; and, for USB
    //            MIDI devices that the kernel has no driver for (muOS on the RG35XX H), Kerf's own
    //            reading and writing through usbfs (see usb_midi.h and usb_midi_io.h).
    //            KERF_MIDI_DEVICE=path[:path] adds inputs and KERF_MIDI_OUT=path[:path] outputs
    //            (a FIFO, a pty from a virtual MIDI cable, a file).
    //   Windows  WinMM (midiIn*); no output yet
    //   others   does nothing (deviceCount() stays 0, outputs() is empty)
    class MidiIo
    {
    public:
        explicit MidiIo (kerf::MidiInbox& inbox);
        ~MidiIo();

        MidiIo (const MidiIo&) = delete;
        MidiIo& operator= (const MidiIo&) = delete;

        // These are set before start().
        void setUsbDirect (bool on) noexcept { usbEnabled_ = on; }
        void setLogger (std::function<void (const std::string&)> fn) { logger_ = std::move (fn); }
        void setUsbOs (usbos::UsbOs* os) noexcept { usbOs_ = os; }                                  // tests: a pretend kernel
        void setScanInterval (std::chrono::milliseconds every) noexcept { scanEvery_ = every; }       // how often the devices are looked for

        void start();
        void stop();

        // ---- input

        int deviceCount() const noexcept { return devices_.load(); }              // every input being listened to
        int usbDirectCount() const noexcept { return usbDirect_.load(); }         // of which read by Kerf itself
        unsigned long long messageCount() const noexcept { return messages_.load(); }
        uint32_t lastMessage() const noexcept { return last_.load(); }            // status << 16 | data1 << 8 | data2, 0 = none yet

        // ---- output

        // Queues one complete MIDI message (a channel message, a system message, or a whole SysEx
        // F0 ... F7) for the output whose id is `target`, or for every output when `target` is empty.
        // The MIDI thread is woken at once and writes it. False, and nothing is queued, when the
        // bytes are not exactly one well-formed message, when there is no such output, or outside
        // start() ... stop(). Thread safe; it takes a lock and allocates, so it is not for the
        // audio callback.
        bool send (const std::string& target, const uint8_t* bytes, size_t size);
        bool send (const std::string& target, std::initializer_list<uint8_t> bytes) { return send (target, bytes.begin(), bytes.size()); }

        std::vector<MidiOutputInfo> outputs() const;                              // what can be sent to now
        int outputCount() const noexcept { return outputCount_.load(); }
        unsigned long long sentCount() const noexcept { return sent_.load(); }    // messages accepted by send()

        // ---- used by the platform code

        void deliver (const kerf::MidiMessage& m);
        void setDeviceCount (int n) noexcept { devices_.store (n); }
        void setUsbDirectCount (int n) noexcept { usbDirect_.store (n); }
        void setOutputs (std::vector<MidiOutputInfo> list);
        std::vector<MidiOutgoing> takeOutgoing();                                 // what send() queued, oldest first
        int wakeFd() const noexcept { return wakeRead_; }                         // readable when send() queued something (Linux); -1 elsewhere
        void drainWake() noexcept;
        bool usbDirectEnabled() const noexcept { return usbEnabled_; }
        usbos::UsbOs* usbOs() const noexcept { return usbOs_; }
        std::chrono::milliseconds scanInterval() const noexcept { return scanEvery_; }
        void log (const std::string& line) const { if (logger_) logger_ (line); }

    private:
        struct Impl;

        kerf::MidiInbox& inbox_;
        std::unique_ptr<Impl> impl_;
        std::function<void (const std::string&)> logger_;
        bool usbEnabled_ = true;
        usbos::UsbOs* usbOs_ = nullptr;
        std::chrono::milliseconds scanEvery_ { 1000 };
        std::atomic<int> devices_ { 0 };
        std::atomic<int> usbDirect_ { 0 };
        std::atomic<unsigned long long> messages_ { 0 };
        std::atomic<uint32_t> last_ { 0 };

        mutable std::mutex outMutex_;           // guards accepting_, outputs_ and outbox_
        bool accepting_ = false;                // between start() and stop()
        std::vector<MidiOutputInfo> outputs_;
        std::vector<MidiOutgoing> outbox_;
        int wakeWrite_ = -1;                    // a pipe that wakes the MIDI thread (Linux)
        int wakeRead_ = -1;
        std::atomic<int> outputCount_ { 0 };
        std::atomic<unsigned long long> sent_ { 0 };
    };
}
