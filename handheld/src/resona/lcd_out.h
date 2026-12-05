#pragma once

// The handheld's own screen while HDMI is on (Allwinner H700 handhelds under muOS, such as the
// RG35XX H): `stage = dual` in resona.cfg.
//
// muOS gives programs one screen when HDMI is on (the TV), and its "mirror" shows a copy of that on
// the handheld's screen: the display engine's second screen (screen 1, the LCD) gets a layer that
// reads the framebuffer. LcdOut does the same with a picture of its own: it switches screen 1 on,
// takes a buffer of its own from the kernel's ION allocator, puts a layer on screen 1 that reads
// it, and copies the controls there each frame. The TV's framebuffer is not touched (0.1.5 used a
// part of it and the TV flickered between the two pictures: the GPU draws in all of it).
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

        // Call before SDL opens its window.
        // `w` x `h`: the picture that will be shown (the controls, 640x480). False: nothing changed.
        bool open (int w, int h, const Log& log);
        bool active() const noexcept { return active_; }

        // One frame of the controls (ARGB, `pitch` pixels a row), shown on the handheld's screen.
        void show (const uint32_t* argb, int pitch) noexcept;

        // The layer off, the screen off, the buffer given back.
        void close() noexcept;

    private:
        bool active_ = false;
#if defined(__linux__)
        int w_ = 0, h_ = 0;
        int disp_ = -1, ion_ = -1, buf_ = -1;
        void* map_ = nullptr;                // the buffer screen 1 shows, w_ x h_ ARGB
        size_t mapLen_ = 0;
        bool screenOn_ = false;
        unsigned char layer_[224] {};        // the layer record given to the driver
#endif
    };
}
