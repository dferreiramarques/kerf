#include "resona/lcd_out.h"

#if defined(__linux__)

 #include <cerrno>
 #include <cstdarg>
 #include <cstdlib>
 #include <cstdio>
 #include <cstring>
 #include <fcntl.h>
 #include <linux/fb.h>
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
        constexpr unsigned long kFbGetDmabuf = 0x80084621;     // the framebuffer's memory as a dma-buf

        // struct disp_layer_config2, by offset (224 bytes)
        constexpr size_t kL2Size = 224, kL2Zorder = 4, kL2Win = 8, kL2Fd = 32, kL2FbSize = 36, kL2Crop = 88,
                         kL2Enable = 208, kL2Channel = 212, kL2Layer = 216;

        struct DmabufExport
        {
            uint32_t fd;
            uint32_t flags;
        };

        static_assert (sizeof (fb_var_screeninfo) <= 160, "the saved framebuffer settings must fit");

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

        if (! exists ("/dev/disp") || ! exists ("/dev/fb0"))
            return fail ("no /dev/disp or /dev/fb0 (not an Allwinner handheld)");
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

        // the framebuffer: room after the pages SDL draws the TV's picture in
        fb_ = ::open ("/dev/fb0", O_RDWR | O_CLOEXEC);
        if (fb_ < 0)
            return fail (fmt ("cannot open /dev/fb0: %s", std::strerror (errno)));
        fb_var_screeninfo var {};
        fb_fix_screeninfo fix {};
        if (::ioctl (fb_, FBIOGET_VSCREENINFO, &var) < 0 || ::ioctl (fb_, FBIOGET_FSCREENINFO, &fix) < 0)
            return fail (fmt ("cannot read the framebuffer: %s", std::strerror (errno)));
        say (fmt ("framebuffer %ux%u, virtual %ux%u, %u bits, %u bytes a row, %u bytes of memory",
                  var.xres, var.yres, var.xres_virtual, var.yres_virtual, var.bits_per_pixel, fix.line_length, fix.smem_len));
        if (var.bits_per_pixel != 32 || var.xres_virtual < (unsigned) w || fix.line_length == 0)
            return fail ("the framebuffer is not 32-bit or too narrow");

        lineBytes_ = fix.line_length;
        firstRow_ = var.yres_virtual;
        size_t needRows = firstRow_ + (size_t) h;
        if ((size_t) fix.smem_len < needRows * lineBytes_)
        {
            // make it taller by the LCD's rows (SDL opens its window after this, and still sees
            // the same number of whole pages)
            std::memcpy (savedVar_, &var, sizeof (var));
            fb_var_screeninfo taller = var;
            taller.yres_virtual = (uint32_t) needRows;
            if (::ioctl (fb_, FBIOPUT_VSCREENINFO, &taller) < 0)
                return fail (fmt ("cannot make the framebuffer taller: %s", std::strerror (errno)));
            fbChanged_ = true;
            ::ioctl (fb_, FBIOGET_VSCREENINFO, &var);
            ::ioctl (fb_, FBIOGET_FSCREENINFO, &fix);
            say (fmt ("framebuffer made taller: virtual %ux%u, %u bytes of memory", var.xres_virtual, var.yres_virtual, fix.smem_len));
            lineBytes_ = fix.line_length;
            if ((size_t) fix.smem_len < needRows * lineBytes_ || var.yres_virtual < needRows)
                return fail ("the framebuffer did not get the room");
        }
        else
            say (fmt ("room after the framebuffer's pages: %u rows", (unsigned) ((size_t) fix.smem_len / lineBytes_ - firstRow_)));

        mapLen_ = fix.smem_len;
        map_ = ::mmap (nullptr, mapLen_, PROT_READ | PROT_WRITE, MAP_SHARED, fb_, 0);
        if (map_ == MAP_FAILED)
        {
            map_ = nullptr;
            return fail (fmt ("cannot map the framebuffer: %s", std::strerror (errno)));
        }
        for (int y = 0; y < h; ++y)
            std::memset ((unsigned char*) map_ + (firstRow_ + (size_t) y) * lineBytes_, 0, (size_t) w * 4);

        DmabufExport ex { 0, O_CLOEXEC };
        if (::ioctl (fb_, kFbGetDmabuf, &ex) < 0)
            return fail (fmt ("cannot get the framebuffer's dma-buf: %s", std::strerror (errno)));
        dmabuf_ = (int) ex.fd;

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

        const uint32_t rows = var.yres_virtual;
        layer_[kL2Zorder] = 0;
        put32 (layer_, kL2Fd, (uint32_t) dmabuf_);
        for (int plane = 0; plane < 3; ++plane)
        {
            put32 (layer_, kL2FbSize + (size_t) plane * 8, var.xres_virtual);
            put32 (layer_, kL2FbSize + (size_t) plane * 8 + 4, rows);
        }
        // the part to show (32.32 fixed point), and where: the whole screen 1
        put64 (layer_, kL2Crop, 0);
        put64 (layer_, kL2Crop + 8, (int64_t) firstRow_ << 32);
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
        say (fmt ("on: the controls (%dx%d, rows %u..%u of the framebuffer) on screen 1, channel %u",
                  w, h, (unsigned) firstRow_, (unsigned) (firstRow_ + (size_t) h - 1), get32 (layer_, kL2Channel)));
        return true;
    }

    void LcdOut::show (const uint32_t* argb, int pitch) noexcept
    {
        if (! active_ || map_ == nullptr || argb == nullptr)
            return;
        for (int y = 0; y < h_; ++y)
        {
            const uint32_t* src = argb + (size_t) y * (size_t) pitch;
            auto* dst = (uint32_t*) ((unsigned char*) map_ + (firstRow_ + (size_t) y) * lineBytes_);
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
        if (dmabuf_ >= 0)
            ::close (dmabuf_);
        dmabuf_ = -1;
        if (map_ != nullptr)
            ::munmap (map_, mapLen_);
        map_ = nullptr;
        if (fb_ >= 0 && fbChanged_)
        {
            fb_var_screeninfo was {};
            std::memcpy (&was, savedVar_, sizeof (was));
            ::ioctl (fb_, FBIOPUT_VSCREENINFO, &was);
        }
        fbChanged_ = false;
        if (fb_ >= 0)
            ::close (fb_);
        fb_ = -1;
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
