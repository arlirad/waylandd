#include "backends/input/fake_input.hpp"

namespace backend {
    bool fake_input::next(platform::key_event& event) {
        if (!_inject || !_focused || _stage >= 2)
            return false;

        event.key     = 16; // KEY_Q
        event.pressed = _stage == 0 ? 1 : 0;

        ++_stage;

        return true;
    }
} // namespace backend
