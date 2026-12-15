#pragma once

// USB MIDI without a kernel driver, the part that talks to the kernel (Linux only).
//
// A device is used through usbfs (/dev/bus/usb/<bus>/<device>), the way libusb does it: claim the
// MIDI Streaming interface, keep a couple of transfers ("URBs") queued on its input endpoint, and
// when one has finished decode the packets in it and queue it again. usbfs says that a transfer
// has finished by making the file "writable" (POLLOUT) and the finished transfer is then fetched
// with REAPURBNDELAY.
//
// MIDI to the device goes the other way on the same claimed interface (an interface can be claimed
// only once, so reading and writing share the port): queueMidi() encodes a message into USB-MIDI
// packets and adds them to the port's queue, and pumpOut() hands the queue to the kernel in
// transfers of at most one packet's size on the output endpoint, at most two at a time, in order.
// A finished write is fetched like a finished read and frees its transfer for the next bytes.
//
// Everything that is a system call goes through UsbOs (usb_os.h), so that the tests can put a
// pretend kernel in its place (tests/test_usb_midi_io.cpp). The descriptor parsing, the packet
// decoding and the search for devices are in usb_midi.h.

#if defined(__linux__)

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <functional>
#include <linux/usbdevice_fs.h>
#include <memory>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include "midi.h"
#include "usb_midi.h"
#include "usb_os.h"

namespace kerf::ui::usbmidi
{
    using usbos::Logger;
    using usbos::SystemUsbOs;
    using usbos::UsbOs;
    using usbos::hex;

    using Deliver = std::function<void (const kerf::MidiMessage&)>;

    // ------------------------------------------------------------------------------- one device

    constexpr int kTransfersPerEndpoint = 2;   // one is read while the other is being decoded
    constexpr int kMaxErrorsInARow = 25;
    constexpr int kTransfersToLog = 6;         // the bytes of the first few are written to the log
    constexpr int kWritesInFlight = 2;         // writes handed to the kernel at once (they finish in order)
    constexpr size_t kMaxQueuedOut = 1u << 20; // bytes of packets waiting to be written; beyond it messages are dropped

    struct UsbRequest
    {
        std::vector<uint8_t> buffer;
        uint8_t endpoint = 0;
        uint8_t type = USBDEVFS_URB_TYPE_BULK;
        bool out = false;                      // a write to the device (reads are queued again, writes are not)
        bool busy = false;                     // a write the kernel has not finished yet
        usbdevfs_urb urb;                      // last: it ends in a zero-length array (isochronous packets, not used here)
    };

    struct UsbPort
    {
        UsbOs* os = nullptr;
        Candidate cand;
        int fd = -1;
        bool claimed = false;
        bool dead = false;
        std::string why;                       // what ended it, for the log
        int errors = 0;                        // transfers that failed in a row
        int logged = 0;                        // transfers whose bytes were written to the log
        PacketDecoder decoder;
        std::vector<std::unique_ptr<UsbRequest>> requests;

        // The output side; empty `writers` = the device takes no MIDI.
        std::vector<std::unique_ptr<UsbRequest>> writers;
        std::deque<uint8_t> outQueue;          // packets waiting for a free writer
        size_t outChunk = 64;                  // bytes per write: the endpoint's packet size, whole packets only
        unsigned long long sent = 0;           // messages queued
        unsigned long long dropped = 0;        // messages thrown away (malformed, or the queue was full)

        bool canSend() const noexcept { return ! writers.empty(); }

        UsbPort() = default;
        UsbPort (const UsbPort&) = delete;
        UsbPort& operator= (const UsbPort&) = delete;

        ~UsbPort()
        {
            if (fd < 0 || os == nullptr)
                return;

            // Releasing the interface and closing the file cancel every transfer still queued.
            if (claimed)
            {
                unsigned int number = (unsigned int) cand.stream.interfaceNumber;
                os->ioctl (fd, USBDEVFS_RELEASEINTERFACE, &number);
            }

            os->close (fd);
        }
    };

    inline std::string describe (const Candidate& c)
    {
        return "usb " + c.name + " (" + hex ((unsigned) c.vendor, 4) + ":" + hex ((unsigned) c.product, 4) + " " + c.title + ")";
    }

    inline bool submitRequest (UsbPort& port, UsbRequest& request)
    {
        std::memset (&request.urb, 0, sizeof request.urb);
        request.urb.type = request.type;
        request.urb.endpoint = request.endpoint;
        request.urb.buffer = request.buffer.data();
        request.urb.buffer_length = (int) request.buffer.size();
        request.urb.usercontext = &request;
        return port.os->ioctl (port.fd, USBDEVFS_SUBMITURB, &request.urb) == 0;
    }

    // Opens the device, claims the MIDI Streaming interface and queues the first reads. Returns
    // nothing, after writing the reason to the log, when any of that fails.
    inline std::unique_ptr<UsbPort> openUsbPort (const Candidate& c, UsbOs& os, const Logger& log)
    {
        const std::string who = "midi: " + describe (c) + ": ";
        const int fd = usbos::openDeviceNode (os, c.bus, c.device, c.major, c.minor, who, log);

        if (fd < 0)
            return nullptr;

        int err = 0;

        auto port = std::make_unique<UsbPort>();
        port->os = &os;
        port->cand = c;
        port->fd = fd; // from here on the destructor closes it

        unsigned int number = (unsigned int) c.stream.interfaceNumber;

        if (os.ioctl (fd, USBDEVFS_CLAIMINTERFACE, &number) < 0)
        {
            err = errno;
            log (who + "cannot claim interface " + std::to_string (number) + ": " + std::strerror (err)
                 + (err == EBUSY ? " (another program or driver is using it)" : ""));
            return nullptr;
        }

        port->claimed = true;

        if (c.stream.alt != 0)
        {
            usbdevfs_setinterface setting;
            std::memset (&setting, 0, sizeof setting);
            setting.interface = number;
            setting.altsetting = (unsigned int) c.stream.alt;

            if (os.ioctl (fd, USBDEVFS_SETINTERFACE, &setting) < 0)
            {
                err = errno;
                log (who + "cannot select setting " + std::to_string (c.stream.alt) + ": " + std::strerror (err));
                return nullptr;
            }
        }

        os.keepAwake (c.name);

        if (! c.stream.outputs.empty())
        {
            const Endpoint& endpoint = c.stream.outputs.front();
            const size_t packet = (size_t) (endpoint.maxPacket & 0x7FF);
            port->outChunk = std::max<size_t> (4, (packet == 0 ? 64 : packet) / 4 * 4);

            for (int copy = 0; copy < kWritesInFlight; ++copy)
            {
                auto request = std::make_unique<UsbRequest>();
                request->endpoint = endpoint.address;
                request->type = endpoint.transferType() == 3 ? USBDEVFS_URB_TYPE_INTERRUPT : USBDEVFS_URB_TYPE_BULK;
                request->out = true;
                request->buffer.assign (port->outChunk, 0);
                port->writers.push_back (std::move (request));
            }
        }

        for (const auto& endpoint : c.stream.inputs)
        {
            for (int copy = 0; copy < kTransfersPerEndpoint; ++copy)
            {
                auto request = std::make_unique<UsbRequest>();
                request->endpoint = endpoint.address;
                request->type = endpoint.transferType() == 3 ? USBDEVFS_URB_TYPE_INTERRUPT : USBDEVFS_URB_TYPE_BULK;
                request->buffer.assign (std::max<size_t> ((size_t) (endpoint.maxPacket & 0x7FF), 64), 0);

                if (! submitRequest (*port, *request))
                {
                    err = errno;
                    log (who + "cannot queue a read on endpoint 0x" + hex (endpoint.address, 2) + ": " + std::strerror (err));
                    return nullptr;
                }

                port->requests.push_back (std::move (request));
            }
        }

        return port;
    }

    // Hands waiting packets to the kernel while a writer is free. False when the device is gone or
    // has failed too often (port.why says which); a write the kernel would not take is tried again
    // on the next call.
    inline bool pumpOut (UsbPort& port)
    {
        for (auto& writer : port.writers)
        {
            if (port.dead || port.outQueue.empty())
                break;

            if (writer->busy)
                continue;

            const size_t n = std::min (port.outChunk, port.outQueue.size());
            writer->buffer.resize (n);
            std::copy (port.outQueue.begin(), port.outQueue.begin() + (std::ptrdiff_t) n, writer->buffer.begin());

            if (! submitRequest (port, *writer))
            {
                const int err = errno;

                if (err == ENODEV)
                {
                    port.dead = true;
                    port.why = "unplugged";
                }
                else if (++port.errors > kMaxErrorsInARow)
                {
                    port.dead = true;
                    port.why = "stopped: a write could not be queued (" + std::string (std::strerror (err)) + ")";
                }

                break;
            }

            writer->busy = true;
            port.outQueue.erase (port.outQueue.begin(), port.outQueue.begin() + (std::ptrdiff_t) n);
        }

        return ! port.dead;
    }

    // Encodes one complete MIDI message (see encodeMessage) for `cable` and queues it to be written.
    // False when the device takes no MIDI, has gone, or the message was dropped (malformed, or too
    // much is already waiting: a device that stopped taking data must not eat all the memory).
    inline bool queueMidi (UsbPort& port, const uint8_t* bytes, size_t size, int cable = 0)
    {
        if (! port.canSend() || port.dead)
            return false;

        std::vector<uint8_t> packets;

        if (! encodeMessage (cable, bytes, size, packets) || port.outQueue.size() + packets.size() > kMaxQueuedOut)
        {
            ++port.dropped;
            return false;
        }

        port.outQueue.insert (port.outQueue.end(), packets.begin(), packets.end());
        ++port.sent;
        return pumpOut (port);
    }

    // Handles the transfers that have finished: decodes them and queues them again. `revents` is
    // what poll() said. Returns false when the device is gone or has failed too often; port.why
    // then says which.
    inline bool serviceUsb (UsbPort& port, const Deliver& deliver, const Logger& log, short revents)
    {
        if (revents & (POLLHUP | POLLERR | POLLNVAL))
        {
            port.dead = true;
            port.why = "unplugged";
        }

        // A cap, so that a device which answers without end cannot keep the thread here; poll()
        // reports whatever is left straight away.
        for (int handled = 0; handled < 64; ++handled)
        {
            usbdevfs_urb* done = nullptr;

            if (port.os->ioctl (port.fd, USBDEVFS_REAPURBNDELAY, &done) < 0)
            {
                if (errno != EAGAIN)
                {
                    port.dead = true;
                    port.why = "unplugged"; // ENODEV
                }

                break;
            }

            if (done == nullptr)
                break;

            auto* request = static_cast<UsbRequest*> (done->usercontext);
            const int status = done->status;

            if (request->out)
            {
                // A write has finished: its transfer is free again. What it carried is not sent again
                // when it failed (a late note is worse than a missing one).
                request->busy = false;

                if (status == 0)
                {
                    port.errors = 0;
                }
                else if (status == -ENODEV || status == -ESHUTDOWN)
                {
                    port.dead = true;
                    port.why = "unplugged";
                }
                else if (status != -ENOENT && status != -ECONNRESET)
                {
                    if (++port.errors > kMaxErrorsInARow)
                    {
                        port.dead = true;
                        port.why = "stopped: the writes kept failing (" + std::string (std::strerror (-status)) + ")";
                    }

                    if (status == -EPIPE)
                    {
                        unsigned int endpoint = request->endpoint;
                        port.os->ioctl (port.fd, USBDEVFS_CLEAR_HALT, &endpoint);
                    }
                }

                continue;
            }

            if (status == 0)
            {
                port.errors = 0;
                const int got = done->actual_length;

                if (got > 0 && got <= (int) request->buffer.size())
                {
                    if (port.logged < kTransfersToLog)
                    {
                        ++port.logged;
                        std::string bytes;

                        for (int i = 0; i < got && i < 16; ++i)
                            bytes += " " + hex (request->buffer[(size_t) i], 2);

                        log ("midi: " + describe (port.cand) + ": data" + bytes);
                    }

                    port.decoder.feed (request->buffer.data(), (size_t) got, deliver);
                }
            }
            else if (status == -ENODEV || status == -ESHUTDOWN)
            {
                port.dead = true;
                port.why = "unplugged";
            }
            else if (status == -ENOENT || status == -ECONNRESET)
            {
                // cancelled: nothing to do but queue it again
            }
            else
            {
                if (++port.errors > kMaxErrorsInARow)
                {
                    port.dead = true;
                    port.why = "stopped: the transfers kept failing (" + std::string (std::strerror (-status)) + ")";
                }

                if (status == -EPIPE)
                {
                    unsigned int endpoint = request->endpoint;
                    port.os->ioctl (port.fd, USBDEVFS_CLEAR_HALT, &endpoint);
                }
            }

            if (! port.dead && ! submitRequest (port, *request))
            {
                const int err = errno;

                if (err == ENODEV)
                {
                    port.dead = true;
                    port.why = "unplugged";
                }
                else if (++port.errors > kMaxErrorsInARow)
                {
                    port.dead = true;
                    port.why = "stopped: a read could not be queued again (" + std::string (std::strerror (err)) + ")";
                }
            }
        }

        if (! port.dead)
            pumpOut (port);

        return ! port.dead;
    }
}

#endif // __linux__
