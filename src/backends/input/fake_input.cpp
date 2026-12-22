#include "backends/input/fake_input.hpp"

namespace backend {
    bool fake_input::next(platform::input_event& event) {
        if (!_inject || !_focused)
            return false;

        if (_stage < 2) {
            event             = platform::input_event{};
            event.kind        = platform::input_kind::key;
            event.key.key     = 16; // KEY_Q
            event.key.pressed = _stage == 0 ? 1 : 0;

            ++_stage;

            return true;
        }

        if (!_inject_pointer || _pointer_sent)
            return false;

        _pointer_sent         = true;
        event                 = platform::input_event{};
        event.kind            = platform::input_kind::pointer;
        event.pointer.dx      = 5;
        event.pointer.dy      = 7;
        event.pointer.wheel   = -1;
        event.pointer.buttons = 1;

        return true;
    }
} // namespace backend
