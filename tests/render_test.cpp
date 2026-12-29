// Host unit tests for the pure transform, scaling and blending helpers.

#include "core/render.hpp"

#include <stdio.h>

using core::render::blend_pixel;
using core::render::destination_to_source;
using core::render::extent;
using core::render::surface_extent;

static int failures = 0;

static void check(bool condition, const char* what) {
    if (condition)
        return;

    printf("FAIL: %s\n", what);
    ++failures;
}

int main() {
    const extent normal = surface_extent(4, 2, 0, 1, 0, 0);

    check(normal.width == 4 && normal.height == 2, "normal extent");

    const extent scaled = surface_extent(4, 2, 0, 2, 0, 0);

    check(scaled.width == 2 && scaled.height == 1, "scaled extent");

    const extent rotated = surface_extent(4, 2, 1, 1, 0, 0);

    check(rotated.width == 2 && rotated.height == 4, "rotated extent");

    const extent clipped = surface_extent(4, 2, 0, 1, 3, 1);

    check(clipped.width == 3 && clipped.height == 1, "clipped extent");

    uint32_t sx = 0;
    uint32_t sy = 0;

    destination_to_source(1, 0, 4, 2, 1, sx, sy);
    check(sx == 0 && sy == 0, "90 transform");

    destination_to_source(0, 0, 4, 2, 2, sx, sy);
    check(sx == 3 && sy == 1, "180 transform");

    destination_to_source(0, 0, 4, 2, 3, sx, sy);
    check(sx == 3 && sy == 0, "270 transform");

    destination_to_source(0, 0, 4, 2, 4, sx, sy);
    check(sx == 3 && sy == 0, "flipped transform");

    destination_to_source(0, 0, 4, 2, 5, sx, sy);
    check(sx == 0 && sy == 0, "flipped 90 transform");

    const uint32_t opaque = blend_pixel(0x00102030, 0xff405060, true);

    check(opaque == 0x00405060, "opaque argb");

    const uint32_t half = blend_pixel(0x000000ff, 0x80800000, true);

    check(half == 0x0080007f, "premultiplied half blend");

    const uint32_t transparent = blend_pixel(0x00010203, 0x00ffffff, true);

    check(transparent == 0x00010203, "transparent argb");

    const uint32_t xrgb = blend_pixel(0x00010203, 0xff405060, false);

    check(xrgb == 0x00405060, "xrgb ignores alpha");

    if (failures != 0) {
        printf("render_test: %d failure(s)\n", failures);

        return 1;
    }

    printf("render_test: PASS\n");

    return 0;
}
