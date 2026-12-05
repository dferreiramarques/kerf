#include "resona/lcd_out.h"

#if defined(__linux__)

 #include <cerrno>
 #include <cstdarg>
 #include <cstdlib>
 #include <cstdio>
 #include <cstring>
 #include <fcntl.h>
 #include <sys/ioctl.h>
 #include <sys/mman.h>
 #include <sys/mount.h>
 #include <sys/stat.h>
 #include <time.h>
 #include <unistd.h>

namespace kerf::resona::app
{
    namespace
    {
        // The vendor display driver's interface (sunxi "disp2", as muOS's mudisp uses it): each call
        // takes four unsigned longs; screen 0 is HDMI when it is on, screen 1 the handheld's LCD.
        constexpr unsigned long kGetConfig = 0x15, kScreenW = 0x07, kScreenH = 0x08, kLayerSet2 = 0x49, kLayerGet2 = 0x4a;
        constexpr unsigned kOutputHdmi = 4;

        // struct disp_layer_config2, by offset (224 bytes)
        constexpr size_t kL2Size = 224, kL2Zorder = 4, kL2Win = 8, kL2Fd = 32, kL2FbSize = 36, kL2Crop = 88,
                         kL2Enable = 208, kL2Channel = 212, kL2Layer = 216;

        // ION (drivers/staging/android/uapi/ion.h), both versions of its interface
        struct IonAllocLegacy
        {
            uint64_t len;
            uint64_t align;
            uint32_t heapMask;
            uint32_t flags;
            int32_t handle;
        };
        struct IonFdData
        {
            int32_t handle;
            int32_t fd;
        };
        struct IonHandleData
        {
            int32_t handle;
        };
        struct IonAllocNew
        {
            uint64_t len;
            uint32_t heapMask;
            uint32_t flags;
            uint32_t fd;
            uint32_t unused;
        };
        static_assert (sizeof (IonAllocLegacy) == 32 && sizeof (IonAllocNew) == 24, "ION's structures");
        constexpr unsigned long kIonAllocLegacy = _IOWR ('I', 0, IonAllocLegacy);
        constexpr unsigned long kIonFree = _IOWR ('I', 1, IonHandleData);
        constexpr unsigned long kIonMap = _IOWR ('I', 2, IonFdData);
        constexpr unsigned long kIonShare = _IOWR ('I', 4, IonFdData);
        constexpr unsigned long kIonAllocNew = _IOWR ('I', 0, IonAllocNew);

        void put32 (unsigned char* b, size_t at, uint32_t v) noexcept { std::memcpy (b + at, &v, 4); }
        void put64 (unsigned char* b, size_t at, int64_t v) noexcept { std::memcpy (b + at, &v, 8); }
        uint32_t get32 (const unsigned char* b, size_t at) noexcept { uint32_t v; std::memcpy (&v, b + at, 4); return v; }

        void sleepMs (int ms)
        {
            timespec t { ms / 1000, (long) (ms % 1000) * 1000000L };
            nanosleep (&t, nullptr);
        }

        bool writeText (const char* path, const std::string& text)
        {
            const int fd = ::open (path, O_WRONLY | O_TRUNC | O_CLOEXEC);
            if (fd < 0)
                return false;
            const bool ok = ::write (fd, text.data(), text.size()) == (ssize_t) text.size();
            ::close (fd);
            return ok;
        }

        std::string readLine (const char* path)
        {
            char buf[64] {};
            const int fd = ::open (path, O_RDONLY | O_CLOEXEC);
            if (fd < 0)
                return {};
            const ssize_t n = ::read (fd, buf, sizeof (buf) - 1);
            ::close (fd);
            std::string s (buf, n > 0 ? (size_t) n : 0);
            while (! s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
                s.pop_back();
            return s;
        }

        bool exists (const char* path)
        {
            struct stat st;
            return ::stat (path, &st) == 0;
        }

        // muOS's DISPLAY_WRITE: the driver's debug interface (name, command, parameter, start).
        bool dispdbg (const char* name, const char* command, const std::string& param)
        {
            if (! exists ("/sys/kernel/debug/dispdbg"))
                ::mount ("debugfs", "/sys/kernel/debug", "debugfs", 0, nullptr);
            return writeText ("/sys/kernel/debug/dispdbg/name", name)
                && writeText ("/sys/kernel/debug/dispdbg/command", command)
                && writeText ("/sys/kernel/debug/dispdbg/param", param)
                && writeText ("/sys/kernel/debug/dispdbg/start", "1\n");
        }

        std::string fmt (const char* f, ...)
        {
            char buf[512];
            va_list a;
            va_start (a, f);
            std::vsnprintf (buf, sizeof (buf), f, a);
            va_end (a);
            return buf;
        }
    }

    bool LcdOut::open (int w, int h, const Log& log)
    {
        close();
        const auto say = [&] (const std::string& s) { if (log) log ("two screens: " + s); };
        const auto fail = [&] (const std::string& s) { say (s + ": the controls stay on the TV"); close(); return false; };
        w_ = w;
        h_ = h;

        if (! exists ("/dev/disp") || ! exists ("/dev/ion"))
            return fail ("no /dev/disp or /dev/ion (not an Allwinner handheld)");
        if (exists ("/run/muos/mirror.pid"))
            return fail ("muOS's HDMI mirror is on (turn it off in muOS's HDMI settings)");

        disp_ = ::open ("/dev/disp", O_RDWR | O_CLOEXEC);
        if (disp_ < 0)
            return fail (fmt ("cannot open /dev/disp: %s", std::strerror (errno)));

        // screen 0 must be HDMI (muOS switched to the TV)
        {
            uint32_t cfg[11] {};
            unsigned long args[4] { 0, (unsigned long) cfg, 0, 0 };
            if (::ioctl (disp_, kGetConfig, args) < 0)
                return fail (fmt ("cannot read screen 0's output: %s", std::strerror (errno)));
            say (fmt ("screen 0: output type %u, mode %u", cfg[0], cfg[1]));
            if (cfg[0] != kOutputHdmi)
                return fail ("screen 0 is not HDMI");
        }

        // the handheld's screen on, as muOS's mirror does (display 1, LCD), and its backlight
        if (! dispdbg ("disp1", "switch", "1 0"))
            return fail (fmt ("cannot switch screen 1 on (dispdbg: %s)", std::strerror (errno)));
        screenOn_ = true;
        sleepMs (500);
        int bright = std::atoi (readLine ("/opt/muos/config/settings/general/brightness").c_str());
        if (bright <= 8)
            bright = 16;
        dispdbg ("disp1", "setbl", std::to_string (bright));

        int sw = 0, sh = 0;
        {
            unsigned long args[4] { 1, 0, 0, 0 };
            sw = ::ioctl (disp_, kScreenW, args);
            sh = ::ioctl (disp_, kScreenH, args);
        }
        say (fmt ("screen 1 switched on: %dx%d, backlight %d", sw, sh, bright));
        if (sw <= 0 || sh <= 0)
            return fail ("screen 1 has no size");

        // a buffer of its own for screen 1, from the kernel's ION allocator (the TV's framebuffer
        // is left alone: SDL and the GPU use all of it). Screen 1 reads memory without an IOMMU,
        // so a physically contiguous heap is tried first.
        ion_ = ::open ("/dev/ion", O_RDWR | O_CLOEXEC);
        if (ion_ < 0)
            return fail (fmt ("cannot open /dev/ion: %s", std::strerror (errno)));
        mapLen_ = ((size_t) w * (size_t) h * 4 + 4095) & ~(size_t) 4095;
        struct Heap { uint32_t mask; const char* name; };
        const Heap heaps[] { { 1u << 4, "dma (cma)" }, { 1u << 1, "system contig" }, { 1u << 2, "carveout" },
                             { 1u << 3, "chunk" }, { 1u << 0, "system (not contiguous)" } };
        std::string tried;
        for (const Heap& heap : heaps)
        {
            // the ION interface before Linux 4.12 (a handle, then a dma-buf for it)
            IonAllocLegacy a {};
            a.len = mapLen_;
            a.align = 4096;
            a.heapMask = heap.mask;
            if (::ioctl (ion_, kIonAllocLegacy, &a) == 0)
            {
                IonFdData d { a.handle, -1 };
                const bool mapped = ::ioctl (ion_, kIonMap, &d) == 0 || ::ioctl (ion_, kIonShare, &d) == 0;
                IonHandleData f { a.handle };
                ::ioctl (ion_, kIonFree, &f);       // the dma-buf keeps the memory
                if (mapped && d.fd >= 0)
                {
                    buf_ = d.fd;
                    say (fmt ("buffer from ION heap %s (old interface), %u bytes", heap.name, (unsigned) mapLen_));
                    break;
                }
                tried += fmt (" %s: no dma-buf (%s);", heap.name, std::strerror (errno));
                continue;
            }
            const int legacyErr = errno;
            // the ION interface since Linux 4.12 (the dma-buf at once)
            IonAllocNew n {};
            n.len = mapLen_;
            n.heapMask = heap.mask;
            if (::ioctl (ion_, kIonAllocNew, &n) == 0 && (int) n.fd >= 0)
            {
                buf_ = (int) n.fd;
                say (fmt ("buffer from ION heap %s (new interface), %u bytes", heap.name, (unsigned) mapLen_));
                break;
            }
            tried += fmt (" %s: %s / %s;", heap.name, std::strerror (legacyErr), std::strerror (errno));
        }
        if (buf_ < 0)
            return fail ("no ION buffer:" + tried);
        if (! tried.empty())
            say ("ION heaps that said no:" + tried);

        map_ = ::mmap (nullptr, mapLen_, PROT_READ | PROT_WRITE, MAP_SHARED, buf_, 0);
        if (map_ == MAP_FAILED)
        {
            map_ = nullptr;
            return fail (fmt ("cannot map the ION buffer: %s", std::strerror (errno)));
        }
        std::memset (map_, 0, mapLen_);

        // a layer of screen 0 (the framebuffer's) as the pattern: its format and alignment fit
        bool found = false;
        for (uint32_t ch = 0; ch < 4 && ! found; ++ch)
            for (uint32_t id = 0; id < 4 && ! found; ++id)
            {
                std::memset (layer_, 0, kL2Size);
                put32 (layer_, kL2Channel, ch);
                put32 (layer_, kL2Layer, id);
                unsigned long args[4] { 0, (unsigned long) layer_, 1, 0 };
                if (::ioctl (disp_, kLayerGet2, args) == 0 && get32 (layer_, kL2Enable) != 0)
                    found = true;
            }
        if (! found)
            return fail ("no framebuffer layer on screen 0 to copy");

        layer_[kL2Zorder] = 0;
        put32 (layer_, kL2Fd, (uint32_t) buf_);
        for (int plane = 0; plane < 3; ++plane)
        {
            put32 (layer_, kL2FbSize + (size_t) plane * 8, (uint32_t) w);
            put32 (layer_, kL2FbSize + (size_t) plane * 8 + 4, (uint32_t) h);
        }
        // the part to show (32.32 fixed point: all of it), and where: the whole screen 1
        put64 (layer_, kL2Crop, 0);
        put64 (layer_, kL2Crop + 8, 0);
        put64 (layer_, kL2Crop + 16, (int64_t) w << 32);
        put64 (layer_, kL2Crop + 24, (int64_t) h << 32);
        put32 (layer_, kL2Win, 0);
        put32 (layer_, kL2Win + 4, 0);
        put32 (layer_, kL2Win + 8, (uint32_t) sw);
        put32 (layer_, kL2Win + 12, (uint32_t) sh);
        put32 (layer_, kL2Enable, 1);
        put32 (layer_, kL2Layer, 0);

        bool placed = false;
        int lastErr = 0;
        for (uint32_t ch = 0; ch < 4 && ! placed; ++ch)
        {
            put32 (layer_, kL2Channel, ch);
            unsigned long args[4] { 1, (unsigned long) layer_, 1, 0 };
            placed = ::ioctl (disp_, kLayerSet2, args) == 0;
            if (! placed)
                lastErr = errno;
        }
        if (! placed)
            return fail (fmt ("screen 1 took no layer: %s", std::strerror (lastErr)));

        active_ = true;
        say (fmt ("on: the controls (%dx%d) on screen 1 (%dx%d), channel %u", w, h, sw, sh, get32 (layer_, kL2Channel)));

        // what the driver says it shows now, line by line (for the log)
        if (FILE* f = std::fopen ("/sys/class/disp/disp/attr/sys", "r"))
        {
            char line[400];
            while (std::fgets (line, sizeof (line), f) != nullptr)
            {
                std::string t (line);
                while (! t.empty() && (t.back() == '\n' || t.back() == '\r'))
                    t.pop_back();
                if (! t.empty())
                    say ("driver: " + t);
            }
            std::fclose (f);
        }
        return true;
    }

    void LcdOut::show (const uint32_t* argb, int pitch) noexcept
    {
        if (! active_ || map_ == nullptr || argb == nullptr)
            return;
        for (int y = 0; y < h_; ++y)
        {
            const uint32_t* src = argb + (size_t) y * (size_t) pitch;
            auto* dst = (uint32_t*) map_ + (size_t) y * (size_t) w_;
            for (int x = 0; x < w_; ++x)
                dst[x] = src[x] | 0xFF000000u;          // opaque, whatever the layer does with alpha
        }
    }

    void LcdOut::close() noexcept
    {
        if (disp_ >= 0 && active_)
        {
            put32 (layer_, kL2Enable, 0);
            unsigned long args[4] { 1, (unsigned long) layer_, 1, 0 };
            ::ioctl (disp_, kLayerSet2, args);
        }
        active_ = false;
        if (map_ != nullptr)
            ::munmap (map_, mapLen_);
        map_ = nullptr;
        if (buf_ >= 0)
            ::close (buf_);
        buf_ = -1;
        if (ion_ >= 0)
            ::close (ion_);
        ion_ = -1;
        if (screenOn_)
            dispdbg ("disp1", "switch", "0 0");
        screenOn_ = false;
        if (disp_ >= 0)
            ::close (disp_);
        disp_ = -1;
    }
}

#else

namespace kerf::resona::app
{
    bool LcdOut::open (int, int, const Log& log)
    {
        if (log)
            log ("two screens: only on an Allwinner handheld under Linux (muOS): the controls stay where they are");
        return false;
    }

    void LcdOut::show (const uint32_t*, int) noexcept {}
    void LcdOut::close() noexcept {}
}

#endif
