#pragma once

#include <stdint.h>

// A self-contained XKB keymap for the logical keys the kernel input core
// reports.  Keycodes are the logical key value plus 8, matching the values
// sent in wl_keyboard.key.

namespace core {
    struct keymap {
        char     data[16384];
        uint32_t length;
    };

    keymap build_keymap();
} // namespace core
