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

        int fd() const override {
            return _fd;
        }

        bool busy() const override {
            return _pending;
        }

        void complete() override;
        bool present(const platform::frame_view& frame) override;

        bool supports_dmabuf() const override {
            return true;
        }

        bool present_dmabuf(const platform::dmabuf_view& view) override;
        void stop() override;

        private:
        int                    _fd                = -1;
        platform::display_mode _mode              = {};
        uint32_t               _buffer_handles[2] = {};
        void*                  _mappings[2]       = {};
        size_t                 _mapping_size      = 0;
        uint32_t               _front             = 0;
        uint32_t               _back              = 1;
        bool                   _pending           = false;
    };
} // namespace backend
