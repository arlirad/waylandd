#pragma once

#include <stdint.h>

// Pure pixel and buffer-transform helpers shared by the compositor and host
// tests.  The renderer uses little-endian 32-bit pixels: XRGB/ARGB with the
// alpha or pad byte highest and R:G:B in bits 23:0.

namespace core::render {
    inline constexpr uint32_t drm_argb8888 = 0x34325241u;
    inline constexpr uint32_t shm_argb8888 = 0u;

    inline bool is_argb(uint32_t format) {
        return format == shm_argb8888 || format == drm_argb8888;
    }

    struct extent {
        uint32_t width;
        uint32_t height;
    };

    inline extent surface_extent(uint32_t width, uint32_t height, uint32_t transform,
                                 uint32_t scale, uint32_t visible_width,
                                 uint32_t visible_height) {
        const uint32_t divisor = scale != 0 ? scale : 1;

        const bool swap = (transform & 1u) != 0;

        const uint32_t scaled_width  = swap ? height : width;
        const uint32_t scaled_height = swap ? width : height;

        uint32_t result_width  = (scaled_width + divisor - 1) / divisor;
        uint32_t result_height = (scaled_height + divisor - 1) / divisor;

        if (visible_width != 0 && visible_width < result_width)
            result_width = visible_width;

        if (visible_height != 0 && visible_height < result_height)
            result_height = visible_height;

        return extent{result_width, result_height};
    }

    inline void destination_to_source(uint32_t tx, uint32_t ty, uint32_t width,
                                      uint32_t height, uint32_t transform, uint32_t& sx,
                                      uint32_t& sy) {
        const bool flipped = transform >= 4;

        const uint32_t quarter = transform & 3u;

        const bool swap = (quarter & 1u) != 0;

        const uint32_t extent_width = swap ? height : width;

        if (flipped)
            tx = extent_width - 1 - tx;

        switch (quarter) {
        case 0:
            sx = tx;
            sy = ty;

            break;
        case 1:
            sx = ty;
            sy = height - 1 - tx;

            break;
        case 2:
            sx = width - 1 - tx;
            sy = height - 1 - ty;

            break;
        default:
            sx = width - 1 - ty;
            sy = tx;

            break;
        }
    }

    inline uint32_t blend_pixel(uint32_t destination, uint32_t source, bool argb) {
        if (!argb)
            return source & 0x00ffffffu;

        const uint32_t alpha = source >> 24;
        if (alpha == 0)
            return destination;

        if (alpha == 255)
            return source & 0x00ffffffu;

        const uint32_t inverse = 255 - alpha;
        const uint32_t sr      = (source >> 16) & 0xffu;
        const uint32_t sg      = (source >> 8) & 0xffu;
        const uint32_t sb      = source & 0xffu;
        const uint32_t dr      = (destination >> 16) & 0xffu;
        const uint32_t dg      = (destination >> 8) & 0xffu;
        const uint32_t db      = destination & 0xffu;

        uint32_t r = sr + (dr * inverse + 127) / 255;
        uint32_t g = sg + (dg * inverse + 127) / 255;
        uint32_t b = sb + (db * inverse + 127) / 255;

        if (r > 255)
            r = 255;

        if (g > 255)
            g = 255;

        if (b > 255)
            b = 255;

        return (r << 16) | (g << 8) | b;
    }
} // namespace core::render
