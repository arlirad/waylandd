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

        if (!_inject_pointer || _pointer_stage >= 5)
            return false;

        event                 = platform::input_event{};
        event.kind            = platform::input_kind::pointer;
        event.pointer.buttons = _pointer_stage < 4 ? 1 : 0;

        if (_pointer_stage == 0) {
            event.pointer.dx    = 5;
            event.pointer.dy    = 7;
            event.pointer.wheel = -1;
        }
        else if (_pointer_stage < 4) {
            event.pointer.dx = 10;
            event.pointer.dy = 10;
        }

        ++_pointer_stage;

        return true;
    }
} // namespace backend
