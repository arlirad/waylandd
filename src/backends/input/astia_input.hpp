#pragma once

#include "platform/input.hpp"

#include <stdint.h>

namespace backend {
    /// Reads normalized key edges from Astia's /dev/input/event0.
    class astia_input final : public platform::input_source {
        public:
        astia_input() = default;
        ~astia_input() override;

        astia_input(const astia_input&)            = delete;
        astia_input& operator=(const astia_input&) = delete;

        bool open(const char* path = "/dev/input/event0");

        int fd() const override;

        bool next(platform::key_event& event) override;

        private:
        int      _fd = -1;
        char     _buffer[128]{};
        uint32_t _length = 0;
    };
} // namespace backend
