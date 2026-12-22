#pragma once

#include "platform/input.hpp"

namespace backend {
    /// Test input: once a surface is focused, reports one key press/release
    /// and, when enabled, one pointer sample.  The bring-up image has no real
    /// input device in the deterministic path.
    class fake_input final : public platform::input_source {
        public:
        explicit fake_input(bool inject, bool inject_pointer = false)
            : _inject(inject), _inject_pointer(inject_pointer) {}

        void set_focused(bool focused) override {
            _focused = focused;
        }

        bool next(platform::input_event& event) override;

        private:
        bool     _inject         = false;
        bool     _inject_pointer = false;
        bool     _focused        = false;
        bool     _pointer_sent   = false;
        uint32_t _stage          = 0;
    };
} // namespace backend
