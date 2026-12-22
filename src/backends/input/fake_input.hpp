#pragma once

#include "platform/input.hpp"

namespace backend {
    /// Test input: once a surface is focused, reports one key press and one
    /// release.  The bring-up image has no real input device yet.
    class fake_input final : public platform::input_source {
        public:
        explicit fake_input(bool inject) : _inject(inject) {}

        void set_focused(bool focused) override {
            _focused = focused;
        }

        bool next(platform::key_event& event) override;

        private:
        bool     _inject  = false;
        bool     _focused = false;
        uint32_t _stage   = 0;
    };
} // namespace backend
