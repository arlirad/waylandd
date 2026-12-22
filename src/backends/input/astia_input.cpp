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

    bool astia_input::next(platform::key_event& event) {
        while (true) {
            while (_length >= sizeof(astia_input_event)) {
                astia_input_event record{};

                memcpy(&record, _buffer, sizeof record);
                memmove(_buffer, _buffer + sizeof record, _length - sizeof record);

                _length -= sizeof record;

                if (record.type != ASTIA_INPUT_KEY)
                    continue;

                event.key     = record.code;
                event.pressed = record.value != 0;

                return true;
            }

            const long received = read(_fd, _buffer + _length, sizeof _buffer - _length);
            if (received <= 0)
                return false;

            _length += static_cast<uint32_t>(received);
        }
    }
} // namespace backend
