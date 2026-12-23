#pragma once

#include <stdint.h>

// The input seam.  A source reports normalized events to the compositor; the
// compositor owns focus and decides which client receives them.

namespace platform {
    struct key_event {
        uint32_t key;
        uint32_t pressed;
        uint32_t modifiers;
    };

    struct pointer_event {
        int32_t  dx;
        int32_t  dy;
        int32_t  wheel;
        uint32_t buttons;
    };

    enum class input_kind : uint8_t {
        key,
        pointer,
    };

    struct input_event {
        input_kind    kind;
        key_event     key;
        pointer_event pointer;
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
        virtual bool next(input_event& event) = 0;
    };
} // namespace platform
