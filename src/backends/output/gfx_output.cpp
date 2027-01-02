#include "backends/output/gfx_output.hpp"

#include <astia/api/gfx.h>

#include <sys/ioctl.h>
#include <sys/mman.h>

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef GFX_IOCTL_IMPORT_DMABUF
#define GFX_IOCTL_IMPORT_DMABUF 0xC040670Cu

struct gfx_dmabuf_import {
    int32_t                fd;
    uint32_t               offset;
    uint32_t               width;
    uint32_t               height;
    uint32_t               stride;
    uint32_t               format;
    uint32_t               flags;
    uint32_t               reserved;
    struct gfx_buffer_info info;
};
#endif

namespace backend {
    namespace {
        constexpr uint32_t drm_format_xrgb8888 = 0x34325258u;

        bool gfx_format_for(uint32_t drm_format, uint32_t& gfx_format) {
            if (drm_format != drm_format_xrgb8888)
                return false;

            gfx_format = GFX_FORMAT_XRGB8888;

            return true;
        }
    } // namespace

    gfx_output::~gfx_output() {
        stop();
    }

    bool gfx_output::start(platform::display_mode& mode) {
        _fd = open("/dev/gfx", O_RDWR);
        if (_fd < 0) {
            printf("compositor: /dev/gfx unavailable\n");

            return false;
        }

        gfx_info hardware{};

        if (ioctl(_fd, GFX_IOCTL_GET_INFO, &hardware) < 0 ||
            ioctl(_fd, GFX_IOCTL_TAKE_MASTER) < 0) {
            printf("compositor: gfx master failed\n");

            return false;
        }

        gfx_scanout_desc scanout{};

        scanout.width          = hardware.width;
        scanout.visible_height = hardware.height;
        scanout.pitch          = hardware.pitch;
        scanout.format         = hardware.format;

        for (uint32_t index = 0; index < 2; ++index) {
            gfx_alloc allocation{};

            allocation.desc.width  = hardware.width;
            allocation.desc.height = hardware.height;
            allocation.desc.pitch  = hardware.pitch;
            allocation.desc.format = hardware.format;
            allocation.desc.usage  = GFX_USAGE_CPU_WRITE | GFX_USAGE_SCANOUT;

            if (ioctl(_fd, GFX_IOCTL_ALLOC_BUFFER, &allocation) < 0) {
                printf("compositor: buffer allocation failed\n");

                return false;
            }

            _buffer_handles[index] = allocation.info.handle;
            _mapping_size          = allocation.info.size;
        }

        scanout.buffer.handle = _buffer_handles[0];

        if (ioctl(_fd, GFX_IOCTL_CREATE_SCANOUT, &scanout) < 0) {
            printf("compositor: scanout failed\n");

            return false;
        }

        _mappings[0] =
            mmap(nullptr, _mapping_size, PROT_READ | PROT_WRITE, MAP_SHARED, _fd, 0);

        if (_mappings[0] == MAP_FAILED) {
            _mappings[0] = nullptr;

            printf("compositor: gfx mmap failed\n");

            return false;
        }

        gfx_flip prime{};

        prime.buffer.handle = _buffer_handles[1];
        prime.flags         = GFX_FLIP_BLOCK;

        if (ioctl(_fd, GFX_IOCTL_PAGE_FLIP, &prime) < 0) {
            printf("compositor: gfx prime flip failed\n");

            return false;
        }

        _mappings[1] =
            mmap(nullptr, _mapping_size, PROT_READ | PROT_WRITE, MAP_SHARED, _fd, 0);

        if (_mappings[1] == MAP_FAILED) {
            _mappings[1] = nullptr;

            printf("compositor: gfx mmap failed\n");

            return false;
        }

        _front = 1;
        _back  = 0;

        _mode = platform::display_mode{hardware.width, hardware.height, hardware.pitch,
                                       hardware.format};

        mode = _mode;

        printf("compositor: display %ux%u\n", _mode.width, _mode.height);

        return true;
    }

    bool gfx_output::present(const platform::frame_view& frame) {
        if (_mappings[_back] == nullptr || frame.pixels == nullptr || _pending)
            return false;

        const uint32_t rows = frame.height < _mode.height ? frame.height : _mode.height;
        const uint32_t columns =
            frame.width < _mode.width ? frame.width * 4 : _mode.pitch;
        const uint32_t bytes = columns < frame.stride ? columns : frame.stride;

        for (uint32_t row = 0; row < rows; ++row) {
            const uint8_t* from = frame.pixels + static_cast<size_t>(row) * frame.stride;
            uint8_t*       to   = static_cast<uint8_t*>(_mappings[_back]) +
                          static_cast<size_t>(row) * _mode.pitch;

            memcpy(to, from, bytes);
        }

        if (msync(_mappings[_back], _mapping_size, MS_SYNC) != 0) {
            printf("compositor: gfx msync failed\n");

            return false;
        }

        gfx_flip flip{};

        flip.buffer.handle = _buffer_handles[_back];
        flip.flags         = GFX_FLIP_EVENT;

        if (ioctl(_fd, GFX_IOCTL_PAGE_FLIP, &flip) < 0) {
            printf("compositor: page flip failed\n");

            return false;
        }

        _pending = true;

        return true;
    }

    bool gfx_output::present_dmabuf(const platform::dmabuf_view& view) {
        if (_fd < 0 || _pending || view.fd < 0 || view.width == 0 || view.height == 0 ||
            view.stride < view.width * 4)
            return false;

        uint32_t format = 0;

        if (!gfx_format_for(view.format, format))
            return false;

        gfx_dmabuf_import imported{};

        imported.fd     = view.fd;
        imported.offset = view.offset;
        imported.width  = view.width;
        imported.height = view.height;
        imported.stride = view.stride;
        imported.format = format;

        if (ioctl(_fd, GFX_IOCTL_IMPORT_DMABUF, &imported) < 0)
            return false;

        gfx_flip flip{};

        flip.buffer.handle = imported.info.handle;
        flip.flags         = GFX_FLIP_EVENT;

        const int result = ioctl(_fd, GFX_IOCTL_PAGE_FLIP, &flip);

        gfx_handle release{};

        release.handle = imported.info.handle;

        (void) ioctl(_fd, GFX_IOCTL_FREE_BUFFER, &release);

        if (result < 0)
            return false;

        _pending = true;

        return true;
    }

    void gfx_output::complete() {
        if (!_pending)
            return;

        gfx_event event{};

        if (read(_fd, &event, sizeof event) == static_cast<long>(sizeof event)) {
            _pending = false;

            const uint32_t presented = _back;

            _back  = _front;
            _front = presented;
        }
    }

    void gfx_output::stop() {
        // The plane may still be reading the mapping: finish the flip first.
        complete();

        for (uint32_t index = 0; index < 2; ++index) {
            if (_mappings[index] != nullptr)
                munmap(_mappings[index], _mapping_size);

            _mappings[index] = nullptr;
        }

        if (_fd >= 0) {
            (void) ioctl(_fd, GFX_IOCTL_DESTROY_SCANOUT);

            for (uint32_t index = 0; index < 2; ++index) {
                if (_buffer_handles[index] != 0) {
                    gfx_handle handle{};

                    handle.handle = _buffer_handles[index];

                    (void) ioctl(_fd, GFX_IOCTL_FREE_BUFFER, &handle);
                }

                _buffer_handles[index] = 0;
            }

            (void) ioctl(_fd, GFX_IOCTL_DROP_MASTER);
            close(_fd);
        }

        _fd           = -1;
        _mapping_size = 0;
    }
} // namespace backend
