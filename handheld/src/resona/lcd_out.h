#pragma once

// The handheld's own screen while HDMI is on (Allwinner H700 handhelds under muOS, such as the
// RG35XX H): `stage = dual` in resona.cfg.
//
// muOS gives programs one screen when HDMI is on (the TV), and its "mirror" shows a copy of that on
// the handheld's screen: the display engine's second screen (screen 1, the LCD) gets a layer that
// reads the framebuffer. LcdOut does the same with a picture of its own: it switches screen 1 on,
// keeps a part of the framebuffer's memory that the TV does not show, puts a layer on screen 1 that
// reads that part, and copies the controls there each frame. SDL keeps drawing the TV's picture
// in the rest of the framebuffer as before.
//
// It talks to the vendor display driver (/dev/disp, its debugfs "dispdbg" files) the way muOS's own
// scripts and its mudisp tool do. Elsewhere (Windows, a Linux PC) open() says no and nothing is done.
// Every step is written to the log, so a try on a device shows where it stopped.

#include <cstdint>
#include <functional>
#include <string>

namespace kerf::resona::app
{
    class LcdOut
    {
    public:
        using Log = std::function<void (const std::string&)>;

        LcdOut() = default;
        ~LcdOut() { close(); }
        LcdOut (const LcdOut&) = delete;
        LcdOut& operator= (const LcdOut&) = delete;

        // Call before SDL opens its window (the framebuffer may be made taller for the LCD's part).
        // `w` x `h`: the picture that will be shown (the controls, 640x480). False: nothing changed.
        bool open (int w, int h, const Log& log);
        bool active() const noexcept { return active_; }

        // One frame of the controls (ARGB, `pitch` pixels a row), shown on the handheld's screen.
        void show (const uint32_t* argb, int pitch) noexcept;

        // The layer off, the screen off, the framebuffer as it was.
        void close() noexcept;

    private:
        bool active_ = false;
#if defined(__linux__)
        int w_ = 0, h_ = 0;
        int disp_ = -1, fb_ = -1, dmabuf_ = -1;
        void* map_ = nullptr;
        size_t mapLen_ = 0;
        size_t lineBytes_ = 0;
        size_t firstRow_ = 0;
        bool screenOn_ = false;
        bool fbChanged_ = false;
        unsigned char savedVar_[160] {};     // struct fb_var_screeninfo, as it was
        unsigned char layer_[224] {};        // the layer record given to the driver
#endif
    };
}
