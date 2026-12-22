#pragma once

#include "platform/input.hpp"
#include "platform/output.hpp"

// The Wayland server core.  It owns protocol state and policy but knows
// nothing about the operating system: presentation goes through
// platform::output and key events come from platform::input_source.

namespace core {
    /// Serve `socket_path` until every client is gone.  Returns 0 on a clean
    /// shutdown.
    int run(const char* socket_path, platform::output& display,
            platform::input_source& input);
} // namespace core
