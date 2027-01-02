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

    core::render::viewport viewport{};

    viewport.source_set    = true;
    viewport.source_x      = 8 << 8;
    viewport.source_y      = 4 << 8;
    viewport.source_width  = 16 << 8;
    viewport.source_height = 8 << 8;

    const extent crop = core::render::viewport_extent(64, 32, 0, 1, viewport);

    check(crop.width == 16 && crop.height == 8, "viewport crop extent");

    uint32_t vsx = 0;
    uint32_t vsy = 0;

    check(core::render::viewport_destination_to_source(0, 0, 64, 32, 0, 1, viewport, vsx,
                                                       vsy) &&
              vsx == 8 && vsy == 4,
          "viewport crop origin sample");
    check(core::render::viewport_destination_to_source(15, 7, 64, 32, 0, 1, viewport, vsx,
                                                       vsy) &&
              vsx == 23 && vsy == 11,
          "viewport crop end sample");

    viewport.destination_set    = true;
    viewport.destination_width  = 32;
    viewport.destination_height = 16;

    const extent scaled_viewport = core::render::viewport_extent(64, 32, 0, 1, viewport);

    check(scaled_viewport.width == 32 && scaled_viewport.height == 16,
          "viewport scale extent");
    check(core::render::viewport_destination_to_source(31, 15, 64, 32, 0, 1, viewport,
                                                       vsx, vsy) &&
              vsx == 23 && vsy == 11,
          "viewport scaled end sample");

    core::render::viewport destination_only{};

    destination_only.destination_set    = true;
    destination_only.destination_width  = 20;
    destination_only.destination_height = 10;

    const extent dest_extent =
        core::render::viewport_extent(64, 32, 0, 1, destination_only);

    check(dest_extent.width == 20 && dest_extent.height == 10,
          "viewport destination-only extent");
    check(core::render::viewport_destination_to_source(19, 9, 64, 32, 0, 1,
                                                       destination_only, vsx, vsy) &&
              vsx == 60 && vsy == 28,
          "viewport destination-only sample");

    core::render::viewport scaled_buffer{};

    scaled_buffer.destination_set    = true;
    scaled_buffer.destination_width  = 16;
    scaled_buffer.destination_height = 8;

    check(core::render::viewport_destination_to_source(1, 0, 64, 32, 0, 2, scaled_buffer,
                                                       vsx, vsy) &&
              vsx == 4 && vsy == 0,
          "viewport buffer scale sample");

    if (failures != 0) {
        printf("render_test: %d failure(s)\n", failures);

        return 1;
    }

    printf("render_test: PASS\n");

    return 0;
}
