#pragma once

#include "platform/output.hpp"

#include <stddef.h>

namespace backend {
    /// Presents frames through an Astia /dev/gfx scanout.
    class gfx_output final : public platform::output {
        public:
        ~gfx_output() override;

        bool start(platform::display_mode& mode) override;

        platform::display_mode mode() const override {
            return _mode;
        }

        bool present(const platform::frame_view& frame) override;
        void stop() override;

        private:
        int                    _fd            = -1;
        platform::display_mode _mode          = {};
        uint32_t               _buffer_handle = 0;
        void*                  _mapping       = nullptr;
        size_t                 _mapping_size  = 0;
    };
} // namespace backend
