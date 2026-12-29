#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int wayland_vulkan_render(uint8_t* pixels, uint32_t width, uint32_t height,
                          uint32_t stride);

#ifdef __cplusplus
}
#endif
