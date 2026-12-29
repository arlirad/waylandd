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

    /// One client dmabuf that matches the display mode for direct scanout.
    struct dmabuf_view {
        int      fd;
        uint32_t offset;
        uint32_t width;
        uint32_t height;
        uint32_t stride;
        uint32_t format; // DRM fourcc
    };

    class output {
        public:
        virtual ~output() = default;

        /// Take the device and report its mode.
        virtual bool start(display_mode& mode) = 0;

        /// Mode reported by the last start().
        virtual display_mode mode() const = 0;

        /// Pollable descriptor for presentation events, or -1.
        virtual int fd() const {
            return -1;
        }

        /// True while a presented frame has not completed yet.
        virtual bool busy() const {
            return false;
        }

        /// Consume one presentation event.
        virtual void complete() {}

        /// Show one frame.  May queue it and complete asynchronously.
        virtual bool present(const frame_view& frame) = 0;

        /// True when the output can scan a dmabuf directly.
        virtual bool supports_dmabuf() const {
            return false;
        }

        /// Present one dmabuf without a CPU copy.  Returns false when the
        /// output or device cannot scan it; the caller then composites.
        virtual bool present_dmabuf(const dmabuf_view& view) {
            (void) view;

            return false;
        }

        /// Release the device.
        virtual void stop() = 0;
    };
} // namespace platform
