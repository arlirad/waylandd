#include "backends/output/headless_output.hpp"

#include <string.h>

namespace backend {
    bool headless_output::start(platform::display_mode& mode) {
        mode = platform::display_mode{640, 480, 640 * 4, 1};

        return true;
    }

    bool headless_output::present(const platform::frame_view& frame) {
        if (frame.pixels == nullptr || frame.width > 640 || frame.height > 480)
            return false;

        for (uint32_t row = 0; row < frame.height; ++row) {
            memcpy(_frame + static_cast<size_t>(row) * 640 * 4,
                   frame.pixels + static_cast<size_t>(row) * frame.stride,
                   frame.width * 4);
        }

        ++_presented;

        return true;
    }

    void headless_output::stop() {}
} // namespace backend
