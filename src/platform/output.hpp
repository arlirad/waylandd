#pragma once

#include <stdint.h>

// The presentation seam: the compositor hands a complete frame to an output,
// which owns the device (a /dev/gfx scanout, DRM, or an in-memory sink).

namespace platform {
    struct display_mode {
        uint32_t width;
        uint32_t height;
        uint32_t pitch;
        uint32_t format;
    };

    /// One committed surface image.  The pixels stay owned by the Wayland
    /// buffer; present() must finish reading them before returning.
    struct frame_view {
        const uint8_t* pixels;
        uint32_t       width;
        uint32_t       height;
        uint32_t       stride;
        uint32_t       format;
    };

    class output {
        public:
        virtual ~output() = default;

        /// Take the device and report its mode.
        virtual bool start(display_mode& mode) = 0;

        /// Mode reported by the last start().
        virtual display_mode mode() const = 0;

        /// Show one frame.  May block until the device is ready for it.
        virtual bool present(const frame_view& frame) = 0;

        /// Release the device.
        virtual void stop() = 0;
    };
} // namespace platform
