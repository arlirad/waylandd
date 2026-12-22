#pragma once

#include "platform/output.hpp"

namespace backend {
    /// In-memory output for host tests: keeps the last frame and counts
    /// presentations.
    class headless_output final : public platform::output {
        public:
        bool start(platform::display_mode& mode) override;
        bool present(const platform::frame_view& frame) override;
        void stop() override;

        uint32_t presented() const {
            return _presented;
        }

        private:
        uint8_t  _frame[640 * 480 * 4] = {};
        uint32_t _presented            = 0;
    };
} // namespace backend
