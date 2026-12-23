#include "backends/input/astia_input.hpp"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#if __has_include(<astia/api/input.h>)
#include <astia/api/input.h>
#else
// Mirrors astia/api/input.h (astialibc #191) so the component also builds
// against a sysroot that predates the header.
enum astia_input_event_type {
    ASTIA_INPUT_KEY      = 1,
    ASTIA_INPUT_OVERFLOW = 2,
};

struct astia_input_event {
    uint32_t type;
    uint32_t code;
    uint32_t value;
    uint32_t modifiers;
    uint64_t sequence;
};
#endif

namespace {
    // Values from the ps2-mouse ABI (astiakrn 9485e30a).  Kept local so an
    // older sysroot header still builds.
    constexpr uint32_t pointer_type    = 3;
    constexpr uint32_t pointer_x       = 1;
    constexpr uint32_t pointer_y       = 2;
    constexpr uint32_t pointer_wheel   = 3;
    constexpr uint32_t pointer_buttons = 4;
} // namespace

namespace backend {
    astia_input::~astia_input() {
        if (_fd >= 0)
            close(_fd);
    }

    bool astia_input::open(const char* path) {
        if (_fd >= 0)
            close(_fd);

        _fd     = ::open(path, O_RDONLY | O_NONBLOCK);
        _length = 0;

        return _fd >= 0;
    }

    int astia_input::fd() const {
        return _fd;
    }

    bool astia_input::next(platform::input_event& event) {
        while (true) {
            while (_length >= sizeof(astia_input_event)) {
                astia_input_event record{};

                memcpy(&record, _buffer, sizeof record);
                memmove(_buffer, _buffer + sizeof record, _length - sizeof record);

                _length -= sizeof record;

                if (record.type == ASTIA_INPUT_KEY) {
                    event               = platform::input_event{};
                    event.kind          = platform::input_kind::key;
                    event.key.key       = record.code;
                    event.key.pressed   = record.value != 0;
                    event.key.modifiers = record.modifiers;

                    return true;
                }

                if (record.type != pointer_type)
                    continue;

                switch (record.code) {
                case pointer_x:
                    _pointer_x = static_cast<int32_t>(record.value);

                    break;
                case pointer_y:
                    _pointer_y = static_cast<int32_t>(record.value);

                    break;
                case pointer_wheel:
                    _pointer_wheel = static_cast<int32_t>(record.value);

                    break;
                case pointer_buttons:
                    event                 = platform::input_event{};
                    event.kind            = platform::input_kind::pointer;
                    event.pointer.dx      = _pointer_x;
                    event.pointer.dy      = _pointer_y;
                    event.pointer.wheel   = _pointer_wheel;
                    event.pointer.buttons = record.value;

                    _pointer_x     = 0;
                    _pointer_y     = 0;
                    _pointer_wheel = 0;

                    return true;
                default:
                    break;
                }
            }

            const long received = read(_fd, _buffer + _length, sizeof _buffer - _length);
            if (received <= 0)
                return false;

            _length += static_cast<uint32_t>(received);
        }
    }
} // namespace backend
