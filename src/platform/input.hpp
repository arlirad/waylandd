#pragma once

#include <stdint.h>

// The input seam.  A source reports key events to the compositor; the
// compositor owns focus and decides which client receives them.

namespace platform {
    struct key_event {
        uint32_t key;
        uint32_t pressed;
    };

    class input_source {
        public:
        virtual ~input_source() = default;

        /// Tell a source whether any surface currently has keyboard focus.
        /// Test sources use it to inject only into a live window; real
        /// sources ignore it.
        virtual void set_focused(bool focused) {
            (void) focused;
        }

        /// Pollable descriptor, or -1 for sources that are drained directly
        /// (the test source).
        virtual int fd() const {
            return -1;
        }

        /// Non-blocking: true when an event was written to `event`.
        virtual bool next(key_event& event) = 0;
    };
} // namespace platform
