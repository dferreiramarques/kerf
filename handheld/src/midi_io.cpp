#include "midi_io.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "usb_midi.h"

#if defined(__linux__)
 #include <algorithm>
 #include <cerrno>
 #include <cstdio>
 #include <cstdlib>
 #include <cstring>
 #include <dirent.h>
 #include <fcntl.h>
 #include <fstream>
 #include <poll.h>
 #include <sys/types.h>
 #include <unistd.h>

 #include "usb_midi_io.h"
#elif defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <mmsystem.h>
#endif

namespace kerf::ui
{
    void MidiIo::deliver (const kerf::MidiMessage& m)
    {
        inbox_.push (m);
        last_.store ((uint32_t) m.status << 16 | (uint32_t) m.data1 << 8 | (uint32_t) m.data2);
        messages_.fetch_add (1);
    }

    MidiIo::MidiIo (kerf::MidiInbox& inbox) : inbox_ (inbox) {}
    MidiIo::~MidiIo() { stop(); }

    struct MidiIo::Impl
    {
        std::atomic<bool> running { false };
        std::thread thread;
    };

    namespace
    {
        using namespace std::chrono_literals;

        [[maybe_unused]] std::vector<std::string> splitPaths (const char* list)
        {
            std::vector<std::string> out;

            if (list == nullptr)
                return out;

            const std::string all = list;
            size_t start = 0;

            while (start <= all.size())
            {
                const auto stop = all.find (':', start);
                const auto item = all.substr (start, stop == std::string::npos ? std::string::npos : stop - start);

                if (! item.empty())
                    out.push_back (item);

                if (stop == std::string::npos)
                    break;

                start = stop + 1;
            }

            return out;
        }

#if defined(__linux__)

        // ------------------------------------------------------------------ Linux: raw MIDI nodes

        enum class NodeKind { sound, extraIn, extraOut };

        struct Node
        {
            std::string path;
            NodeKind kind = NodeKind::sound;
        };

        struct Port
        {
            int fd = -1;
            std::string path;
            std::string name;
            bool canRead = false;
            bool canWrite = false;
            kerf::MidiParser parser;
            std::vector<uint8_t> pending;       // bytes the node would not take yet
        };

        constexpr size_t kMaxPendingRaw = 1u << 20;

        std::vector<Node> findNodes()
        {
            std::vector<Node> out;

            if (DIR* dir = opendir ("/dev/snd"))
            {
                while (const dirent* e = readdir (dir))
                {
                    int card = 0, device = 0;
                    char tail = 0;

                    // "midiC1D0" and nothing after it
                    if (std::sscanf (e->d_name, "midiC%dD%d%c", &card, &device, &tail) == 2)
                        out.push_back ({ std::string ("/dev/snd/") + e->d_name, NodeKind::sound });
                }

                closedir (dir);
            }

            // Extra raw-MIDI sources and destinations (a FIFO, a pty from a virtual MIDI cable, ...), separated by ':'.
            for (const auto& path : splitPaths (std::getenv ("KERF_MIDI_DEVICE")))
                out.push_back ({ path, NodeKind::extraIn });

            for (const auto& path : splitPaths (std::getenv ("KERF_MIDI_OUT")))
                out.push_back ({ path, NodeKind::extraOut });

            return out;
        }

        // "CRAFTsynth (/dev/snd/midiC1D0)": the card's name from /proc/asound, when there is one.
        std::string nodeName (const std::string& path)
        {
            int card = 0, device = 0;
            const auto slash = path.rfind ('/');

            if (std::sscanf (path.c_str() + (slash == std::string::npos ? 0 : slash + 1), "midiC%dD%d", &card, &device) == 2)
            {
                std::ifstream in ("/proc/asound/card" + std::to_string (card) + "/id");
                std::string id;

                if (std::getline (in, id) && ! id.empty())
                    return id + " (" + path + ")";
            }

            return path;
        }

        // A sound card's node is opened both ways when it can be, else the way it can be (a node may
        // have only an input or only an output, or another program may have one side). The extra
        // inputs are only read: a FIFO opened for writing as well would hear its own output.
        bool openNode (const Node& node, Port& p)
        {
            p.path = node.path;
            p.name = nodeName (node.path);

            const int base = O_NONBLOCK | O_CLOEXEC;

            if (node.kind == NodeKind::extraOut)
            {
                p.fd = ::open (node.path.c_str(), O_WRONLY | base);
                p.canWrite = p.fd >= 0;
                return p.fd >= 0;
            }

            if (node.kind == NodeKind::sound)
            {
                p.fd = ::open (node.path.c_str(), O_RDWR | base);

                if (p.fd >= 0)
                {
                    p.canRead = p.canWrite = true;
                    return true;
                }
            }

            p.fd = ::open (node.path.c_str(), O_RDONLY | base);

            if (p.fd >= 0)
            {
                p.canRead = true;
                return true;
            }

            if (node.kind == NodeKind::sound)
            {
                p.fd = ::open (node.path.c_str(), O_WRONLY | base);
                p.canWrite = p.fd >= 0;
            }

            return p.fd >= 0;
        }

        // Writes what the node will take now. False when the node has gone.
        bool flushRaw (Port& p)
        {
            while (! p.pending.empty())
            {
                const ssize_t put = ::write (p.fd, p.pending.data(), p.pending.size());

                if (put > 0)
                {
                    p.pending.erase (p.pending.begin(), p.pending.begin() + put);
                    continue;
                }

                if (put < 0 && (errno == EAGAIN || errno == EINTR))
                    return true;

                return false;
            }

            return true;
        }

        // -------------------------------------------------- Linux: USB MIDI the kernel has no driver for
        //
        // Claiming the interface and queueing the transfers is in usb_midi_io.h; this part decides
        // which devices to open, and when to give up on one.

        constexpr int kUsbTries = 4;            // a device is opened at most 4 times (the first time and 3 more after it stopped)

        using UsbPorts = std::vector<std::unique_ptr<usbmidi::UsbPort>>;

        std::string endpointList (const std::vector<usbmidi::Endpoint>& endpoints)
        {
            std::string out;

            for (const auto& e : endpoints)
                out += (out.empty() ? "" : ", ") + std::string ("0x") + usbos::hex (e.address, 2) + " (" + std::to_string (e.maxPacket & 0x7FF) + " bytes)";

            return out.empty() ? std::string ("none") : out;
        }

        void scanUsb (MidiIo& self, usbos::UsbOs& os, UsbPorts& usb, std::map<std::string, int>& attempts, std::set<std::string>& described)
        {
            const usbos::Logger log = [&self] (const std::string& line) { self.log (line); };

            const auto looked = usbmidi::look (usbsys::devicesDir());
            std::set<std::string> present, beingRead;

            for (const auto& p : usb)
                beingRead.insert (p->cand.key());

            // One line about every USB device, so that the log tells why a keyboard is, or is not, picked up.
            for (const auto& d : looked.devices)
            {
                if (described.insert (d.key()).second)
                    log ("midi: usb " + d.name + " (" + usbos::hex ((unsigned) d.vendor, 4) + ":" + usbos::hex ((unsigned) d.product, 4) + " " + d.title
                         + "): interfaces (class.subclass) " + d.interfaces + ((d.midi || ! d.readable) ? "" : ": no MIDI"));
            }

            for (const auto& c : looked.candidates)
            {
                const auto key = c.key();
                present.insert (key);
                const auto entry = attempts.try_emplace (key, 0);
                int& tries = entry.first->second;

                if (beingRead.count (key) != 0 || tries >= kUsbTries)
                    continue; // already open, or given up on

                if (! c.driver.empty())
                {
                    log ("midi: " + usbmidi::describe (c) + ": the kernel driver '" + c.driver + "' has the MIDI interface"
                         + (c.driver == "usbfs" ? " (another program is using it)" : ", Kerf uses its raw MIDI node"));
                    tries = kUsbTries;
                    continue;
                }

                // Seen for the first time: wait for the next look. A kernel that has a driver binds
                // it a moment after the device appears, and then Kerf should leave the device to it.
                if (entry.second)
                    continue;

                if (++tries == 1)
                {
                    log ("midi: " + usbmidi::describe (c) + ": MIDI interface " + std::to_string (c.stream.interfaceNumber)
                         + ", input endpoint " + endpointList (c.stream.inputs) + ", output endpoint " + endpointList (c.stream.outputs)
                         + ", no kernel driver: using it directly");
                }
                else
                {
                    log ("midi: " + usbmidi::describe (c) + ": trying again (" + std::to_string (tries) + " of " + std::to_string (kUsbTries) + ")");
                }

                if (auto port = usbmidi::openUsbPort (c, os, log))
                {
                    log ("midi: " + usbmidi::describe (c) + ": ready");
                    usb.push_back (std::move (port));
                }
            }

            // Forget what is gone, so that a device plugged in again is looked at again.
            for (auto it = attempts.begin(); it != attempts.end();)
                it = present.count (it->first) != 0 ? std::next (it) : attempts.erase (it);
        }

        std::string usbId (const usbmidi::UsbPort& port) { return "usb:" + port.cand.key(); }

        void runLoop (MidiIo& self, const std::atomic<bool>& running)
        {
            usbos::SystemUsbOs systemOs;
            usbos::UsbOs& os = self.usbOs() != nullptr ? *self.usbOs() : systemOs;
            const usbmidi::Deliver deliver = [&self] (const kerf::MidiMessage& m) { self.deliver (m); };
            const usbos::Logger log = [&self] (const std::string& line) { self.log (line); };

            std::vector<Port> ports;
            UsbPorts usb;
            std::map<std::string, int> attempts;
            std::set<std::string> described;
            auto lastScan = std::chrono::steady_clock::now();
            bool scanNow = true;

            self.log (std::string ("midi: listening to the raw MIDI devices; using USB MIDI devices that have no kernel driver directly is ")
                      + (self.usbDirectEnabled() ? "on" : "off (usb_midi = 0)"));

            auto updateCounts = [&]
            {
                int inputs = 0, direct = 0;
                std::vector<MidiOutputInfo> outs;

                for (const auto& p : ports)
                {
                    inputs += p.canRead ? 1 : 0;

                    if (p.canWrite)
                        outs.push_back ({ p.path, p.name, false });
                }

                for (const auto& u : usb)
                {
                    if (! u->cand.stream.inputs.empty())
                    {
                        ++inputs;
                        ++direct;
                    }

                    if (u->canSend())
                        outs.push_back ({ usbId (*u), u->cand.title, true });
                }

                self.setDeviceCount (inputs);
                self.setUsbDirectCount (direct);
                self.setOutputs (std::move (outs));
            };

            // What send() queued goes to the ports it is meant for.
            auto dispatch = [&]
            {
                for (const auto& message : self.takeOutgoing())
                {
                    for (auto& p : ports)
                    {
                        if (! p.canWrite || ! (message.target.empty() || message.target == p.path))
                            continue;

                        if (p.pending.size() + message.bytes.size() > kMaxPendingRaw)
                            continue; // the node has stopped taking data

                        p.pending.insert (p.pending.end(), message.bytes.begin(), message.bytes.end());
                        flushRaw (p); // a node that has gone is noticed by poll()
                    }

                    for (auto& u : usb)
                        if (u->canSend() && (message.target.empty() || message.target == usbId (*u)))
                            usbmidi::queueMidi (*u, message.bytes.data(), message.bytes.size());
                }
            };

            while (running.load())
            {
                const auto now = std::chrono::steady_clock::now();

                if (scanNow || now - lastScan >= self.scanInterval())
                {
                    scanNow = false;
                    lastScan = now;

                    for (const auto& node : findNodes())
                    {
                        bool known = false;

                        for (const auto& p : ports)
                            known = known || p.path == node.path;

                        if (known)
                            continue;

                        Port p;

                        if (openNode (node, p))
                            ports.push_back (std::move (p));
                    }

                    if (self.usbDirectEnabled())
                        scanUsb (self, os, usb, attempts, described);

                    updateCounts();
                }

                const size_t portCount = ports.size();
                const size_t usbCount = usb.size();
                std::vector<pollfd> fds;
                fds.reserve (portCount + usbCount + 1);

                for (const auto& p : ports)
                    fds.push_back ({ p.fd, (short) ((p.canRead ? POLLIN : 0) | (p.pending.empty() ? 0 : POLLOUT)), 0 });

                for (const auto& u : usb)
                    fds.push_back ({ u->fd, POLLOUT, 0 }); // usbfs reports a finished transfer as "writable"

                fds.push_back ({ self.wakeFd(), POLLIN, 0 }); // send() queued something

                // Wake up for the next look at the devices at the latest. Data wakes poll() at once, so the
                // cap only sets how soon stop() is noticed: a quarter of a second keeps the thread asleep
                // (battery) without making quitting feel slow.
                const auto untilScan = std::chrono::duration_cast<std::chrono::milliseconds> (lastScan + self.scanInterval() - std::chrono::steady_clock::now());
                const int timeout = (int) std::clamp<long long> (untilScan.count(), 1, 250);
                const int ready = ::poll (fds.data(), (nfds_t) fds.size(), timeout);

                if (ready <= 0)
                    continue;

                bool anyDead = false;
                std::vector<bool> dead (portCount, false);

                for (size_t i = 0; i < portCount; ++i)
                {
                    auto& p = ports[i];
                    const short ev = fds[i].revents;

                    if (ev & POLLIN)
                    {
                        uint8_t buf[256];

                        for (;;)
                        {
                            const ssize_t got = ::read (p.fd, buf, sizeof buf);

                            if (got > 0)
                            {
                                kerf::MidiMessage m;

                                for (ssize_t k = 0; k < got; ++k)
                                    if (p.parser.feed (buf[k], m))
                                        self.deliver (m);

                                if (got < (ssize_t) sizeof buf)
                                    break;
                            }
                            else
                            {
                                if (got == 0 || (errno != EAGAIN && errno != EINTR))
                                    dead[i] = true;

                                break;
                            }
                        }
                    }

                    if ((ev & POLLOUT) && ! flushRaw (p))
                        dead[i] = true;

                    if ((ev & (POLLERR | POLLNVAL)) || ((ev & POLLHUP) && ! (ev & POLLIN)))
                        dead[i] = true;

                    anyDead = anyDead || dead[i];
                }

                std::vector<bool> usbGone (usbCount, false);

                for (size_t j = 0; j < usbCount; ++j)
                {
                    const short ev = fds[portCount + j].revents;

                    if (ev != 0 && ! usbmidi::serviceUsb (*usb[j], deliver, log, ev))
                    {
                        usbGone[j] = true;
                        anyDead = true;
                    }
                }

                if (fds.back().revents & POLLIN)
                {
                    self.drainWake();
                    dispatch();

                    for (size_t j = 0; j < usbCount; ++j)
                    {
                        if (! usbGone[j] && usb[j]->dead)
                        {
                            usbGone[j] = true;
                            anyDead = true;
                        }
                    }
                }

                if (anyDead)
                {
                    for (size_t i = ports.size(); i-- > 0;)
                    {
                        if (i < portCount && dead[i])
                        {
                            ::close (ports[i].fd);
                            ports.erase (ports.begin() + (std::ptrdiff_t) i);
                        }
                    }

                    for (size_t j = usb.size(); j-- > 0;)
                    {
                        if (j < usbCount && usbGone[j])
                        {
                            self.log ("midi: " + usbmidi::describe (usb[j]->cand) + ": " + (usb[j]->why.empty() ? std::string ("stopped") : usb[j]->why));
                            usb.erase (usb.begin() + (std::ptrdiff_t) j);
                        }
                    }

                    updateCounts();
                }
            }

            for (auto& p : ports)
                ::close (p.fd);

            usb.clear();
            self.setDeviceCount (0);
            self.setUsbDirectCount (0);
            self.setOutputs ({});
        }

#elif defined(_WIN32)

        // ------------------------------------------------------------------------ Windows: WinMM

        void CALLBACK midiProc (HMIDIIN, UINT msg, DWORD_PTR instance, DWORD_PTR p1, DWORD_PTR)
        {
            if (msg != MIM_DATA)
                return;

            const auto packed = (uint32_t) p1;
            const auto status = (uint8_t) (packed & 0xFF);

            if (status < 0x80 || status >= 0xF0)
                return; // only channel messages matter

            kerf::MidiMessage m;
            m.status = status;
            m.data1 = (uint8_t) ((packed >> 8) & 0x7F);
            m.data2 = (uint8_t) ((packed >> 16) & 0x7F);
            reinterpret_cast<MidiIo*> (instance)->deliver (m);
        }

        void runLoop (MidiIo& self, const std::atomic<bool>& running)
        {
            std::vector<HMIDIIN> open;
            std::vector<std::string> lastNames;
            bool first = true;
            int retryTick = 0;

            auto closeAll = [&]
            {
                for (auto h : open)
                {
                    midiInStop (h);
                    midiInReset (h);
                    midiInClose (h);
                }

                open.clear();
            };

            while (running.load())
            {
                const UINT count = midiInGetNumDevs();
                std::vector<std::string> names;

                for (UINT i = 0; i < count; ++i)
                {
                    MIDIINCAPSA caps {};
                    names.push_back (midiInGetDevCapsA (i, &caps, sizeof caps) == MMSYSERR_NOERROR ? std::string (caps.szPname) : std::string ("?"));
                }

                // Reopen everything when the device list changed, and retry now and then when a
                // device was busy (another program had it open).
                const bool changed = first || names != lastNames;
                const bool retry = ! changed && open.size() < count && (++retryTick % 3) == 0;

                if (changed || retry)
                {
                    first = false;
                    lastNames = names;
                    closeAll();

                    for (UINT i = 0; i < count; ++i)
                    {
                        HMIDIIN h = nullptr;

                        if (midiInOpen (&h, i, (DWORD_PTR) &midiProc, (DWORD_PTR) &self, CALLBACK_FUNCTION) == MMSYSERR_NOERROR)
                        {
                            midiInStart (h);
                            open.push_back (h);
                        }
                    }

                    self.setDeviceCount ((int) open.size());
                }

                for (int i = 0; i < 10 && running.load(); ++i)
                    std::this_thread::sleep_for (100ms);
            }

            closeAll();
            self.setDeviceCount (0);
        }

#else

        // ------------------------------------------------------------------------------- others

        void runLoop (MidiIo&, const std::atomic<bool>& running)
        {
            while (running.load())
                std::this_thread::sleep_for (200ms);
        }

#endif
    }

    void MidiIo::start()
    {
        if (impl_)
            return;

#if defined(__linux__)
        int ends[2];

        if (::pipe2 (ends, O_NONBLOCK | O_CLOEXEC) == 0)
        {
            wakeRead_ = ends[0];
            wakeWrite_ = ends[1];
        }
#endif

        {
            std::lock_guard<std::mutex> lock (outMutex_);
            accepting_ = true;
        }

        impl_ = std::make_unique<Impl>();
        impl_->running = true;
        impl_->thread = std::thread ([this] { runLoop (*this, impl_->running); });
    }

    void MidiIo::stop()
    {
        if (! impl_)
            return;

        {
            std::lock_guard<std::mutex> lock (outMutex_);
            accepting_ = false;
            outbox_.clear();
        }

        impl_->running = false;

        if (impl_->thread.joinable())
            impl_->thread.join();

        impl_.reset();
        setOutputs ({});

#if defined(__linux__)
        if (wakeRead_ >= 0) ::close (wakeRead_);
        if (wakeWrite_ >= 0) ::close (wakeWrite_);
#endif
        wakeRead_ = wakeWrite_ = -1;
    }

    bool MidiIo::send (const std::string& target, const uint8_t* bytes, size_t size)
    {
        std::vector<uint8_t> check;

        if (! usbmidi::encodeMessage (0, bytes, size, check))
            return false;

        {
            std::lock_guard<std::mutex> lock (outMutex_);

            if (! accepting_)
                return false;

            const bool known = target.empty() ? ! outputs_.empty()
                                              : std::any_of (outputs_.begin(), outputs_.end(), [&] (const MidiOutputInfo& o) { return o.id == target; });

            if (! known)
                return false;

            outbox_.push_back ({ target, std::vector<uint8_t> (bytes, bytes + size) });
        }

        sent_.fetch_add (1);

#if defined(__linux__)
        if (wakeWrite_ >= 0)
        {
            const char one = 1;
            const ssize_t put = ::write (wakeWrite_, &one, 1);   // a full pipe already wakes the thread
            (void) put;
        }
#endif

        return true;
    }

    std::vector<MidiOutputInfo> MidiIo::outputs() const
    {
        std::lock_guard<std::mutex> lock (outMutex_);
        return outputs_;
    }

    void MidiIo::setOutputs (std::vector<MidiOutputInfo> list)
    {
        std::lock_guard<std::mutex> lock (outMutex_);
        outputs_ = std::move (list);
        outputCount_.store ((int) outputs_.size());
    }

    std::vector<MidiOutgoing> MidiIo::takeOutgoing()
    {
        std::lock_guard<std::mutex> lock (outMutex_);
        std::vector<MidiOutgoing> out;
        out.swap (outbox_);
        return out;
    }

    void MidiIo::drainWake() noexcept
    {
#if defined(__linux__)
        char sink[256];

        while (wakeRead_ >= 0 && ::read (wakeRead_, sink, sizeof sink) > 0)
        {
        }
#endif
    }
}
