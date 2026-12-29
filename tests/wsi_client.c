// XDG-shell Vulkan WSI demo: creates an xdg toplevel window, renders a
// triangle on a dmabuf-backed swapchain, cycles present modes, waits for
// frame callbacks and handles an interactive resize with swapchain
// recreation.

#define VK_USE_PLATFORM_WAYLAND_KHR
#include "vulkan_triangle_spv.h"
#include <vulkan/vulkan.h>
#include <wayland-client.h>
#include <wayland-protocols/xdg-shell-client-protocol.h>

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_IMAGES 8
#define MAX_FRAMES 2
#define DEFAULT_WIDTH 160
#define DEFAULT_HEIGHT 120
#define BUTTON_LEFT 0x110
#define RESIZE_EDGES (XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM | XDG_TOPLEVEL_RESIZE_EDGE_RIGHT)

struct app {
    struct wl_display*    display;
    struct wl_registry*   registry;
    struct wl_compositor* compositor;
    struct wl_surface*    surface;
    struct xdg_wm_base*   xdg_wm_base;
    struct xdg_surface*   xdg_surface;
    struct xdg_toplevel*  xdg_toplevel;
    struct wl_seat*       seat;
    struct wl_pointer*    pointer;
    struct wl_output*     output;
    int                   output_width;
    int                   output_height;

    VkInstance         instance;
    VkPhysicalDevice   physical;
    VkDevice           device;
    VkQueue            queue;
    uint32_t           queue_family;
    VkSurfaceKHR       vk_surface;
    VkSurfaceFormatKHR surface_format;
    VkRenderPass       render_pass;
    VkPipelineLayout   pipeline_layout;
    VkPipeline         pipeline;
    VkCommandPool      command_pool;
    VkCommandBuffer    command_buffers[MAX_FRAMES];
    VkSemaphore        image_available[MAX_FRAMES];
    VkSemaphore        render_finished[MAX_FRAMES];
    VkFence            in_flight[MAX_FRAMES];
    uint32_t           frame_slot;

    VkSwapchainKHR   swapchain;
    VkPresentModeKHR present_mode;
    VkExtent2D       extent;
    VkFormat         format;
    uint32_t         image_count;
    VkImage          images[MAX_IMAGES];
    VkImageView      image_views[MAX_IMAGES];
    VkFramebuffer    framebuffers[MAX_IMAGES];
    VkBuffer         readback_buffer;
    VkDeviceMemory   readback_memory;
    void*            readback_mapped;
    VkDeviceSize     readback_size;
    int              readback_verified;

    int      configured_count;
    int      configured_width;
    int      configured_height;
    int      configured_maximized;
    int      configured_fullscreen;
    int      pending_width;
    int      pending_height;
    int      pending_maximized;
    int      pending_fullscreen;
    int      fullscreen;
    int      states_test;
    int      resize_test;
    int      resizing;
    int      resize_requested;
    uint32_t frame_callback_count;
    int      frame_callback_waiting;
};

static int fail(const char* what, long value) {
    printf("WSI_CLIENT_FAIL: %s (%ld)\n", what, value);

    return 1;
}

static int wait_event(struct wl_display* display, int timeout_ms) {
    while (wl_display_prepare_read(display) != 0) {
        if (wl_display_dispatch_pending(display) < 0)
            return -1;
    }

    if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(display);

        return -1;
    }

    struct pollfd descriptor = {
        .fd     = wl_display_get_fd(display),
        .events = POLLIN,
    };

    const int ready = poll(&descriptor, 1, timeout_ms);

    if (ready > 0) {
        if (wl_display_read_events(display) < 0) {
            wl_display_cancel_read(display);

            return -1;
        }

        if (wl_display_dispatch_pending(display) < 0)
            return -1;

        return 1;
    }

    wl_display_cancel_read(display);

    if (ready == 0)
        return 0;

    return -1;
}

static void pump_events(struct app* app) {
    for (int i = 0; i < 4; ++i) {
        if (wait_event(app->display, 0) <= 0)
            break;
    }
}

static int wait_until(struct app* app, int (*ready)(const struct app*), int timeout_ms) {
    int timeouts = 0;

    while (!ready(app)) {
        const int result = wait_event(app->display, timeout_ms);
        if (result < 0)
            return -1;

        if (result == 0) {
            if (++timeouts >= 4)
                return 0;
        }
        else {
            timeouts = 0;
        }
    }

    return 1;
}

static const struct wl_seat_listener   seat_listener;
static const struct wl_output_listener output_listener;

static void registry_global(void* data, struct wl_registry* registry, uint32_t name,
                            const char* interface, uint32_t version) {
    struct app* app = data;

    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 1);
    }
    else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        app->xdg_wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
    }
    else if (strcmp(interface, wl_seat_interface.name) == 0) {
        app->seat = wl_registry_bind(registry, name, &wl_seat_interface,
                                     version > 4 ? 4 : version);

        wl_seat_add_listener(app->seat, &seat_listener, app);
    }
    else if (strcmp(interface, wl_output_interface.name) == 0) {
        app->output = wl_registry_bind(registry, name, &wl_output_interface, 1);

        wl_output_add_listener(app->output, &output_listener, app);
    }
}

static void registry_global_remove(void* data, struct wl_registry* registry,
                                   uint32_t name) {
    (void) data;
    (void) registry;
    (void) name;
}

static const struct wl_registry_listener registry_listener = {
    .global        = registry_global,
    .global_remove = registry_global_remove,
};

static void xdg_wm_base_ping(void* data, struct xdg_wm_base* xdg_wm_base,
                             uint32_t serial) {
    (void) data;
    xdg_wm_base_pong(xdg_wm_base, serial);
}

static const struct xdg_wm_base_listener xdg_wm_base_listener = {
    .ping = xdg_wm_base_ping,
};

static void xdg_surface_configure(void* data, struct xdg_surface* xdg_surface,
                                  uint32_t serial) {
    struct app* app = data;

    xdg_surface_ack_configure(xdg_surface, serial);

    app->configured_count++;

    app->configured_width      = app->pending_width;
    app->configured_height     = app->pending_height;
    app->configured_maximized  = app->pending_maximized;
    app->configured_fullscreen = app->pending_fullscreen;
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

static void xdg_toplevel_configure(void* data, struct xdg_toplevel* xdg_toplevel,
                                   int32_t width, int32_t height,
                                   struct wl_array* states) {
    (void) xdg_toplevel;

    struct app* app = data;

    app->pending_width      = width;
    app->pending_height     = height;
    app->pending_maximized  = 0;
    app->pending_fullscreen = 0;

    if (states == NULL)
        return;

    const uint32_t* values = states->data;
    const uint32_t  count  = states->size / sizeof(uint32_t);

    for (uint32_t i = 0; i < count; ++i) {
        if (values[i] == XDG_TOPLEVEL_STATE_MAXIMIZED)
            app->pending_maximized = 1;
        else if (values[i] == XDG_TOPLEVEL_STATE_FULLSCREEN)
            app->pending_fullscreen = 1;
    }
}

static void xdg_toplevel_close(void* data, struct xdg_toplevel* xdg_toplevel) {
    (void) data;
    (void) xdg_toplevel;
}

static const struct xdg_toplevel_listener xdg_toplevel_listener = {
    .configure = xdg_toplevel_configure,
    .close     = xdg_toplevel_close,
};

static void pointer_enter(void* data, struct wl_pointer* pointer, uint32_t serial,
                          struct wl_surface* surface, wl_fixed_t sx, wl_fixed_t sy) {
    (void) data;
    (void) pointer;
    (void) serial;
    (void) surface;
    (void) sx;
    (void) sy;
}

static void pointer_leave(void* data, struct wl_pointer* pointer, uint32_t serial,
                          struct wl_surface* surface) {
    (void) data;
    (void) pointer;
    (void) serial;
    (void) surface;
}

static void pointer_motion(void* data, struct wl_pointer* pointer, uint32_t time,
                           wl_fixed_t sx, wl_fixed_t sy) {
    (void) data;
    (void) pointer;
    (void) time;
    (void) sx;
    (void) sy;
}

static void pointer_button(void* data, struct wl_pointer* pointer, uint32_t serial,
                           uint32_t time, uint32_t button, uint32_t state) {
    (void) pointer;
    (void) time;

    struct app* app = data;

    if (button != BUTTON_LEFT)
        return;

    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (!app->resize_test || app->resizing)
            return;

        app->resizing         = 1;
        app->resize_requested = 1;

        xdg_toplevel_resize(app->xdg_toplevel, app->seat, serial, RESIZE_EDGES);
        wl_display_flush(app->display);
    }
    else {
        app->resizing = 0;
    }
}

static void pointer_axis(void* data, struct wl_pointer* pointer, uint32_t time,
                         uint32_t axis, wl_fixed_t value) {
    (void) data;
    (void) pointer;
    (void) time;
    (void) axis;
    (void) value;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter  = pointer_enter,
    .leave  = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis   = pointer_axis,
};

static void seat_capabilities(void* data, struct wl_seat* seat, uint32_t capabilities) {
    struct app* app = data;

    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0 && app->pointer == NULL) {
        app->pointer = wl_seat_get_pointer(seat);

        wl_pointer_add_listener(app->pointer, &pointer_listener, app);
    }
}

static void seat_name(void* data, struct wl_seat* seat, const char* name) {
    (void) data;
    (void) seat;
    (void) name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name         = seat_name,
};

static void output_geometry(void* data, struct wl_output* output, int32_t x, int32_t y,
                            int32_t physical_width, int32_t physical_height,
                            int32_t subpixel, const char* make, const char* model,
                            int32_t transform) {
    (void) data;
    (void) output;
    (void) x;
    (void) y;
    (void) physical_width;
    (void) physical_height;
    (void) subpixel;
    (void) make;
    (void) model;
    (void) transform;
}

static void output_mode(void* data, struct wl_output* output, uint32_t flags,
                        int32_t width, int32_t height, int32_t refresh) {
    (void) output;
    (void) flags;
    (void) refresh;

    struct app* app = data;

    if (width > 0 && height > 0) {
        app->output_width  = width;
        app->output_height = height;
    }
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode     = output_mode,
};

static void frame_callback_done(void* data, struct wl_callback* callback, uint32_t time) {
    (void) time;

    struct app* app = data;

    wl_callback_destroy(callback);

    app->frame_callback_waiting = 0;

    app->frame_callback_count++;
}

static const struct wl_callback_listener frame_callback_listener = {
    .done = frame_callback_done,
};

static uint32_t find_memory_type(const VkPhysicalDeviceMemoryProperties* props,
                                 uint32_t type_bits, VkMemoryPropertyFlags required) {
    for (uint32_t i = 0; i < props->memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) == 0)
            continue;

        if ((props->memoryTypes[i].propertyFlags & required) == required)
            return i;
    }

    return UINT32_MAX;
}

static VkResult create_shader(struct app* app, const uint32_t* code, size_t size,
                              VkShaderModule* module) {
    VkShaderModuleCreateInfo info = {
        .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = size,
        .pCode    = code,
    };

    return vkCreateShaderModule(app->device, &info, NULL, module);
}

static int create_vulkan_pipeline(struct app* app) {
    VkShaderModule vertex_shader   = VK_NULL_HANDLE;
    VkShaderModule fragment_shader = VK_NULL_HANDLE;
    VkResult       result          = create_shader(app, triangle_vertex_shader,
                                                   sizeof(triangle_vertex_shader), &vertex_shader);

    if (result != VK_SUCCESS)
        return fail("vkCreateShaderModule(vertex)", result);

    result = create_shader(app, triangle_fragment_shader,
                           sizeof(triangle_fragment_shader), &fragment_shader);
    if (result != VK_SUCCESS)
        return fail("vkCreateShaderModule(fragment)", result);

    VkAttachmentDescription attachment = {
        .format         = app->format,
        .samples        = VK_SAMPLE_COUNT_1_BIT,
        .loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp        = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout    = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
    };
    VkAttachmentReference color_reference = {
        .attachment = 0,
        .layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkSubpassDescription subpass = {
        .pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments    = &color_reference,
    };
    VkSubpassDependency dependency = {
        .srcSubpass    = VK_SUBPASS_EXTERNAL,
        .dstSubpass    = 0,
        .srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };
    VkRenderPassCreateInfo render_pass_info = {
        .sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments    = &attachment,
        .subpassCount    = 1,
        .pSubpasses      = &subpass,
        .dependencyCount = 1,
        .pDependencies   = &dependency,
    };

    result = vkCreateRenderPass(app->device, &render_pass_info, NULL, &app->render_pass);
    if (result != VK_SUCCESS)
        return fail("vkCreateRenderPass", result);

    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage  = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertex_shader,
            .pName  = "main",
        },
        {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage  = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = fragment_shader,
            .pName  = "main",
        },
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount  = 1,
    };
    VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode    = VK_CULL_MODE_NONE,
        .frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth   = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo color_blend = {
        .sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments    = &blend_attachment,
    };
    VkDynamicState                   dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                                         VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic_state    = {
           .sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
           .dynamicStateCount = 2,
           .pDynamicStates    = dynamic_states,
    };
    VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
    };

    result =
        vkCreatePipelineLayout(app->device, &layout_info, NULL, &app->pipeline_layout);
    if (result != VK_SUCCESS)
        return fail("vkCreatePipelineLayout", result);

    VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount          = 2,
        .pStages             = stages,
        .pVertexInputState   = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState      = &viewport_state,
        .pRasterizationState = &rasterization,
        .pMultisampleState   = &multisample,
        .pColorBlendState    = &color_blend,
        .pDynamicState       = &dynamic_state,
        .layout              = app->pipeline_layout,
        .renderPass          = app->render_pass,
        .subpass             = 0,
    };

    result = vkCreateGraphicsPipelines(app->device, VK_NULL_HANDLE, 1, &pipeline_info,
                                       NULL, &app->pipeline);
    if (result != VK_SUCCESS)
        return fail("vkCreateGraphicsPipelines", result);

    vkDestroyShaderModule(app->device, fragment_shader, NULL);
    vkDestroyShaderModule(app->device, vertex_shader, NULL);

    return 0;
}

static int create_vulkan_device(struct app* app) {
    const char*       extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                                      VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app_info     = {
            .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
            .pApplicationName   = "astia-xdg-wsi-client",
            .applicationVersion = 1,
            .pEngineName        = "astia",
            .engineVersion      = 1,
            .apiVersion         = VK_API_VERSION_1_1,
    };
    VkInstanceCreateInfo instance_info = {
        .sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo        = &app_info,
        .enabledExtensionCount   = 2,
        .ppEnabledExtensionNames = extensions,
    };
    VkResult result = vkCreateInstance(&instance_info, NULL, &app->instance);

    if (result != VK_SUCCESS)
        return fail("vkCreateInstance", result);

    VkWaylandSurfaceCreateInfoKHR surface_info = {
        .sType   = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = app->display,
        .surface = app->surface,
    };

    result =
        vkCreateWaylandSurfaceKHR(app->instance, &surface_info, NULL, &app->vk_surface);
    if (result != VK_SUCCESS)
        return fail("vkCreateWaylandSurfaceKHR", result);

    uint32_t device_count = 0;

    result = vkEnumeratePhysicalDevices(app->instance, &device_count, NULL);

    if (result != VK_SUCCESS || device_count == 0)
        return fail("vkEnumeratePhysicalDevices(count)", result);

    VkPhysicalDevice devices[4] = {};

    if (device_count > 4)
        device_count = 4;

    result = vkEnumeratePhysicalDevices(app->instance, &device_count, devices);

    if (result != VK_SUCCESS || device_count == 0)
        return fail("vkEnumeratePhysicalDevices", result);

    app->physical = devices[0];

    uint32_t family_count = 0;

    vkGetPhysicalDeviceQueueFamilyProperties(app->physical, &family_count, NULL);

    VkQueueFamilyProperties families[16] = {};
    uint32_t                family_limit = family_count > 16 ? 16 : family_count;

    vkGetPhysicalDeviceQueueFamilyProperties(app->physical, &family_limit, families);

    app->queue_family = UINT32_MAX;

    for (uint32_t i = 0; i < family_limit; i++) {
        VkBool32 supported = VK_FALSE;

        vkGetPhysicalDeviceSurfaceSupportKHR(app->physical, i, app->vk_surface,
                                             &supported);

        if (families[i].queueCount > 0 &&
            (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && supported) {
            app->queue_family = i;

            break;
        }
    }

    if (app->queue_family == UINT32_MAX)
        return fail("no surface queue family", 0);

    float priority = 1.0f;

    VkDeviceQueueCreateInfo queue_info = {
        .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = app->queue_family,
        .queueCount       = 1,
        .pQueuePriorities = &priority,
    };
    const char*        device_extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo device_info         = {
                .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                .queueCreateInfoCount    = 1,
                .pQueueCreateInfos       = &queue_info,
                .enabledExtensionCount   = 1,
                .ppEnabledExtensionNames = device_extensions,
    };

    result = vkCreateDevice(app->physical, &device_info, NULL, &app->device);
    if (result != VK_SUCCESS)
        return fail("vkCreateDevice", result);

    vkGetDeviceQueue(app->device, app->queue_family, 0, &app->queue);

    uint32_t format_count = 0;

    result = vkGetPhysicalDeviceSurfaceFormatsKHR(app->physical, app->vk_surface,
                                                  &format_count, NULL);

    if (result != VK_SUCCESS || format_count == 0)
        return fail("surfaceFormats(count)", result);

    VkSurfaceFormatKHR formats[16]  = {};
    uint32_t           format_limit = format_count > 16 ? 16 : format_count;

    result = vkGetPhysicalDeviceSurfaceFormatsKHR(app->physical, app->vk_surface,
                                                  &format_limit, formats);

    if (result != VK_SUCCESS || format_limit == 0)
        return fail("surfaceFormats", result);

    app->surface_format = formats[0];

    for (uint32_t i = 0; i < format_limit; i++) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM)
            app->surface_format = formats[i];
    }

    app->format = app->surface_format.format;

    VkCommandPoolCreateInfo pool_info = {
        .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = app->queue_family,
    };

    result = vkCreateCommandPool(app->device, &pool_info, NULL, &app->command_pool);
    if (result != VK_SUCCESS)
        return fail("vkCreateCommandPool", result);

    VkCommandBufferAllocateInfo cmd_info = {
        .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool        = app->command_pool,
        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = MAX_FRAMES,
    };

    result = vkAllocateCommandBuffers(app->device, &cmd_info, app->command_buffers);
    if (result != VK_SUCCESS)
        return fail("vkAllocateCommandBuffers", result);

    VkSemaphoreCreateInfo semaphore_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    VkFenceCreateInfo fence_info = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };

    for (uint32_t i = 0; i < MAX_FRAMES; i++) {
        result = vkCreateSemaphore(app->device, &semaphore_info, NULL,
                                   &app->image_available[i]);
        if (result != VK_SUCCESS)
            return fail("vkCreateSemaphore(image)", result);

        result = vkCreateSemaphore(app->device, &semaphore_info, NULL,
                                   &app->render_finished[i]);
        if (result != VK_SUCCESS)
            return fail("vkCreateSemaphore(render)", result);

        result = vkCreateFence(app->device, &fence_info, NULL, &app->in_flight[i]);
        if (result != VK_SUCCESS)
            return fail("vkCreateFence", result);
    }

    return create_vulkan_pipeline(app);
}

static void destroy_swapchain(struct app* app) {
    if (app->device != VK_NULL_HANDLE)
        (void) vkDeviceWaitIdle(app->device);

    for (uint32_t i = 0; i < app->image_count; i++) {
        if (app->framebuffers[i] != VK_NULL_HANDLE)
            vkDestroyFramebuffer(app->device, app->framebuffers[i], NULL);

        if (app->image_views[i] != VK_NULL_HANDLE)
            vkDestroyImageView(app->device, app->image_views[i], NULL);

        app->framebuffers[i] = VK_NULL_HANDLE;
        app->image_views[i]  = VK_NULL_HANDLE;
    }

    app->image_count = 0;

    if (app->readback_buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(app->device, app->readback_buffer, NULL);

        app->readback_buffer = VK_NULL_HANDLE;
    }

    if (app->readback_memory != VK_NULL_HANDLE) {
        vkFreeMemory(app->device, app->readback_memory, NULL);

        app->readback_memory = VK_NULL_HANDLE;
    }

    app->readback_mapped   = NULL;
    app->readback_size     = 0;
    app->readback_verified = 0;

    if (app->swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(app->device, app->swapchain, NULL);

        app->swapchain = VK_NULL_HANDLE;
    }

    app->frame_slot = 0;
}

static int create_swapchain(struct app* app, VkPresentModeKHR mode, VkExtent2D extent) {
    destroy_swapchain(app);

    if (extent.width == 0 || extent.height == 0) {
        extent.width  = DEFAULT_WIDTH;
        extent.height = DEFAULT_HEIGHT;
    }

    VkSurfaceCapabilitiesKHR caps = {};

    VkResult result =
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(app->physical, app->vk_surface, &caps);

    if (result != VK_SUCCESS)
        return fail("surfaceCapabilities", result);

    VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;

    if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0) {
        if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) !=
            0)
            composite = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        else if ((caps.supportedCompositeAlpha &
                  VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0)
            composite = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
        else
            composite = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }

    VkImageUsageFlags usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    if ((caps.supportedUsageFlags & usage) != usage)
        return fail("swapchain usage", caps.supportedUsageFlags);

    VkSwapchainCreateInfoKHR info = {
        .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface          = app->vk_surface,
        .minImageCount    = caps.minImageCount,
        .imageFormat      = app->format,
        .imageColorSpace  = app->surface_format.colorSpace,
        .imageExtent      = extent,
        .imageArrayLayers = 1,
        .imageUsage       = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform     = caps.currentTransform,
        .compositeAlpha   = composite,
        .presentMode      = mode,
        .clipped          = VK_TRUE,
    };

    result = vkCreateSwapchainKHR(app->device, &info, NULL, &app->swapchain);
    if (result != VK_SUCCESS)
        return fail("vkCreateSwapchainKHR", result);

    app->present_mode = mode;
    app->extent       = extent;

    uint32_t image_count = 0;

    result = vkGetSwapchainImagesKHR(app->device, app->swapchain, &image_count, NULL);

    if (result != VK_SUCCESS || image_count == 0)
        return fail("vkGetSwapchainImagesKHR(count)", result);

    if (image_count > MAX_IMAGES)
        return fail("swapchain image count", image_count);

    result =
        vkGetSwapchainImagesKHR(app->device, app->swapchain, &image_count, app->images);
    if (result != VK_SUCCESS)
        return fail("vkGetSwapchainImagesKHR", result);

    app->image_count = image_count;

    for (uint32_t i = 0; i < image_count; i++) {
        VkImageViewCreateInfo view_info = {
            .sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image    = app->images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format   = app->format,
            .subresourceRange =
                {
                    .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel   = 0,
                    .levelCount     = 1,
                    .baseArrayLayer = 0,
                    .layerCount     = 1,
                },
        };

        result = vkCreateImageView(app->device, &view_info, NULL, &app->image_views[i]);
        if (result != VK_SUCCESS)
            return fail("vkCreateImageView", result);

        VkFramebufferCreateInfo framebuffer_info = {
            .sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass      = app->render_pass,
            .attachmentCount = 1,
            .pAttachments    = &app->image_views[i],
            .width           = extent.width,
            .height          = extent.height,
            .layers          = 1,
        };

        result = vkCreateFramebuffer(app->device, &framebuffer_info, NULL,
                                     &app->framebuffers[i]);
        if (result != VK_SUCCESS)
            return fail("vkCreateFramebuffer", result);
    }

    app->readback_size = (VkDeviceSize) extent.width * extent.height * 4;

    VkBufferCreateInfo buffer_info = {
        .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size        = app->readback_size,
        .usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    result = vkCreateBuffer(app->device, &buffer_info, NULL, &app->readback_buffer);
    if (result != VK_SUCCESS)
        return fail("vkCreateBuffer(readback)", result);

    VkMemoryRequirements requirements = {};

    vkGetBufferMemoryRequirements(app->device, app->readback_buffer, &requirements);

    VkPhysicalDeviceMemoryProperties memory_props = {};

    vkGetPhysicalDeviceMemoryProperties(app->physical, &memory_props);

    const uint32_t memory_type = find_memory_type(
        &memory_props, requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memory_type == UINT32_MAX)
        return fail("readback memory type", requirements.memoryTypeBits);

    VkMemoryAllocateInfo alloc_info = {
        .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize  = requirements.size,
        .memoryTypeIndex = memory_type,
    };

    result = vkAllocateMemory(app->device, &alloc_info, NULL, &app->readback_memory);
    if (result != VK_SUCCESS)
        return fail("vkAllocateMemory(readback)", result);

    result =
        vkBindBufferMemory(app->device, app->readback_buffer, app->readback_memory, 0);
    if (result != VK_SUCCESS)
        return fail("vkBindBufferMemory(readback)", result);

    result = vkMapMemory(app->device, app->readback_memory, 0, VK_WHOLE_SIZE, 0,
                         &app->readback_mapped);
    if (result != VK_SUCCESS)
        return fail("vkMapMemory(readback)", result);

    app->readback_verified = 0;
    app->frame_slot        = 0;

    return 0;
}

static int verify_readback(struct app* app) {
    const uint8_t* pixels = app->readback_mapped;
    if (pixels == NULL)
        return fail("readback mapping", 0);

    const size_t center_offset =
        ((size_t) (app->extent.height / 2) * app->extent.width + app->extent.width / 2) *
        4;

    const uint8_t* center = pixels + center_offset;
    const uint8_t* corner = pixels;

    if (center[0] != 0 || center[1] != 255 || center[2] != 0 || center[3] != 255)
        return fail("triangle center pixel", center[1]);

    if (corner[0] != 0 || corner[1] != 0 || corner[2] != 0 || corner[3] != 255)
        return fail("triangle corner pixel", corner[1]);

    return 0;
}

static int render_frame(struct app* app, int verify) {
    const uint32_t slot  = app->frame_slot;
    const VkFence  fence = app->in_flight[slot];

    VkResult result = vkWaitForFences(app->device, 1, &fence, VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS)
        return fail("vkWaitForFences", result);

    uint32_t image_index = 0;

    result =
        vkAcquireNextImageKHR(app->device, app->swapchain, UINT64_MAX,
                              app->image_available[slot], VK_NULL_HANDLE, &image_index);

    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        return fail("vkAcquireNextImageKHR", result);

    result = vkResetFences(app->device, 1, &fence);
    if (result != VK_SUCCESS)
        return fail("vkResetFences", result);

    VkCommandBuffer command = app->command_buffers[slot];

    result = vkResetCommandBuffer(command, 0);
    if (result != VK_SUCCESS)
        return fail("vkResetCommandBuffer", result);

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };

    result = vkBeginCommandBuffer(command, &begin_info);
    if (result != VK_SUCCESS)
        return fail("vkBeginCommandBuffer", result);

    VkClearValue clear = {
        .color = {.float32 = {0.0f, 0.0f, 0.0f, 1.0f}},
    };
    VkRenderPassBeginInfo pass_begin = {
        .sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass      = app->render_pass,
        .framebuffer     = app->framebuffers[image_index],
        .renderArea      = {.offset = {0, 0}, .extent = app->extent},
        .clearValueCount = 1,
        .pClearValues    = &clear,
    };

    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport = {
        .x        = 0.0f,
        .y        = 0.0f,
        .width    = (float) app->extent.width,
        .height   = (float) app->extent.height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = {0, 0},
        .extent = app->extent,
    };

    vkCmdSetViewport(command, 0, 1, &viewport);
    vkCmdSetScissor(command, 0, 1, &scissor);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, app->pipeline);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);

    VkImageSubresourceRange range = {
        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = 1,
    };

    if (verify) {
        VkImageMemoryBarrier to_transfer = {
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask       = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = app->images[image_index],
            .subresourceRange    = range,
        };
        VkBufferImageCopy copy = {
            .bufferOffset      = 0,
            .bufferRowLength   = 0,
            .bufferImageHeight = 0,
            .imageSubresource =
                {
                    .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel       = 0,
                    .baseArrayLayer = 0,
                    .layerCount     = 1,
                },
            .imageOffset = {0, 0, 0},
            .imageExtent = {app->extent.width, app->extent.height, 1},
        };

        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                             &to_transfer);
        vkCmdCopyImageToBuffer(command, app->images[image_index],
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, app->readback_buffer,
                               1, &copy);

        VkImageMemoryBarrier to_present = {
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask       = 0,
            .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = app->images[image_index],
            .subresourceRange    = range,
        };

        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1,
                             &to_present);
    }

    result = vkEndCommandBuffer(command);
    if (result != VK_SUCCESS)
        return fail("vkEndCommandBuffer", result);

    VkPipelineStageFlags wait_stage  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo         submit_info = {
                .sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .waitSemaphoreCount   = 1,
                .pWaitSemaphores      = &app->image_available[slot],
                .pWaitDstStageMask    = &wait_stage,
                .commandBufferCount   = 1,
                .pCommandBuffers      = &command,
                .signalSemaphoreCount = 1,
                .pSignalSemaphores    = &app->render_finished[slot],
    };

    result = vkQueueSubmit(app->queue, 1, &submit_info, fence);
    if (result != VK_SUCCESS)
        return fail("vkQueueSubmit", result);

    if (verify) {
        result = vkWaitForFences(app->device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (result != VK_SUCCESS)
            return fail("vkWaitForFences(verify)", result);

        if (verify_readback(app) != 0)
            return 1;

        app->readback_verified = 1;

        printf("wsi: triangle verified %ux%u\n", app->extent.width, app->extent.height);
    }

    VkPresentInfoKHR present_info = {
        .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores    = &app->render_finished[slot],
        .swapchainCount     = 1,
        .pSwapchains        = &app->swapchain,
        .pImageIndices      = &image_index,
    };

    result = vkQueuePresentKHR(app->queue, &present_info);

    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        return fail("vkQueuePresentKHR", result);

    wl_display_flush(app->display);

    app->frame_slot = (slot + 1) % MAX_FRAMES;

    return 0;
}

static const char* present_mode_name(VkPresentModeKHR mode) {
    switch (mode) {
    case VK_PRESENT_MODE_FIFO_KHR:
        return "FIFO";
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return "MAILBOX";
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return "IMMEDIATE";
    default:
        return "OTHER";
    }
}

static int initial_configure_ready(const struct app* app) {
    return app->configured_count > 0;
}

static int frame_callback_ready(const struct app* app) {
    return app->frame_callback_count > 0 && !app->frame_callback_waiting;
}

static int resize_ready(const struct app* app) {
    return app->resize_requested && !app->resizing && app->configured_width > 0 &&
           app->configured_height > 0 &&
           ((uint32_t) app->configured_width != app->extent.width ||
            (uint32_t) app->configured_height != app->extent.height);
}

static int wait_for_configure_state(struct app* app, uint32_t before, int maximized,
                                    int fullscreen, uint32_t width, uint32_t height) {
    for (int attempt = 0; attempt < 500; ++attempt) {
        if (app->configured_count > before && app->configured_maximized == maximized &&
            app->configured_fullscreen == fullscreen &&
            (uint32_t) app->configured_width == width &&
            (uint32_t) app->configured_height == height)
            return 1;

        const int result = wait_event(app->display, 10);
        if (result < 0)
            return -1;
    }

    return 0;
}

static int run_present_modes(struct app* app, const VkPresentModeKHR* modes,
                             uint32_t mode_count) {
    const VkPresentModeKHR preferred[] = {VK_PRESENT_MODE_FIFO_KHR,
                                          VK_PRESENT_MODE_MAILBOX_KHR,
                                          VK_PRESENT_MODE_IMMEDIATE_KHR};

    for (uint32_t i = 0; i < sizeof(preferred) / sizeof(preferred[0]); i++) {
        int supported = 0;

        for (uint32_t j = 0; j < mode_count; j++) {
            if (modes[j] == preferred[i])
                supported = 1;
        }

        if (!supported)
            continue;

        if (create_swapchain(app, preferred[i], app->extent) != 0)
            return 1;

        printf("wsi: present mode %s\n", present_mode_name(preferred[i]));

        const int frames = 3;

        for (int frame = 0; frame < frames; frame++) {
            const int verify = frame == 0 && !app->readback_verified;

            if (frame == 0 && i == 0 && app->frame_callback_count == 0) {
                struct wl_callback* callback = wl_surface_frame(app->surface);

                wl_callback_add_listener(callback, &frame_callback_listener, app);

                app->frame_callback_waiting = 1;
            }

            if (render_frame(app, verify) != 0)
                return 1;

            if (app->frame_callback_waiting) {
                if (wait_until(app, frame_callback_ready, 5000) != 1)
                    return fail("frame callback timeout", 0);

                printf("wsi: frame callback ok\n");
            }

            pump_events(app);
        }
    }

    return 0;
}

static int finish_wayland(struct app* app) {
    if (app->pointer != NULL) {
        wl_pointer_release(app->pointer);

        app->pointer = NULL;
    }

    if (app->seat != NULL) {
        wl_seat_destroy(app->seat);

        app->seat = NULL;
    }

    if (app->output != NULL) {
        wl_output_destroy(app->output);

        app->output = NULL;
    }

    if (app->xdg_toplevel != NULL) {
        xdg_toplevel_destroy(app->xdg_toplevel);

        app->xdg_toplevel = NULL;
    }

    if (app->xdg_surface != NULL) {
        xdg_surface_destroy(app->xdg_surface);

        app->xdg_surface = NULL;
    }

    if (app->xdg_wm_base != NULL) {
        xdg_wm_base_destroy(app->xdg_wm_base);

        app->xdg_wm_base = NULL;
    }

    if (app->surface != NULL) {
        wl_surface_destroy(app->surface);

        app->surface = NULL;
    }

    if (app->compositor != NULL) {
        wl_compositor_destroy(app->compositor);

        app->compositor = NULL;
    }

    if (app->registry != NULL) {
        wl_registry_destroy(app->registry);

        app->registry = NULL;
    }

    if (app->display != NULL) {
        (void) wl_display_roundtrip(app->display);
        wl_display_disconnect(app->display);

        app->display = NULL;
    }

    return 0;
}

static void destroy_vulkan(struct app* app) {
    if (app->device != VK_NULL_HANDLE) {
        (void) vkDeviceWaitIdle(app->device);

        destroy_swapchain(app);

        if (app->pipeline != VK_NULL_HANDLE)
            vkDestroyPipeline(app->device, app->pipeline, NULL);

        if (app->pipeline_layout != VK_NULL_HANDLE)
            vkDestroyPipelineLayout(app->device, app->pipeline_layout, NULL);

        if (app->render_pass != VK_NULL_HANDLE)
            vkDestroyRenderPass(app->device, app->render_pass, NULL);

        for (uint32_t i = 0; i < MAX_FRAMES; i++) {
            if (app->image_available[i] != VK_NULL_HANDLE)
                vkDestroySemaphore(app->device, app->image_available[i], NULL);

            if (app->render_finished[i] != VK_NULL_HANDLE)
                vkDestroySemaphore(app->device, app->render_finished[i], NULL);

            if (app->in_flight[i] != VK_NULL_HANDLE)
                vkDestroyFence(app->device, app->in_flight[i], NULL);
        }

        if (app->command_pool != VK_NULL_HANDLE)
            vkDestroyCommandPool(app->device, app->command_pool, NULL);

        vkDestroyDevice(app->device, NULL);

        app->device = VK_NULL_HANDLE;
    }

    if (app->vk_surface != VK_NULL_HANDLE && app->instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(app->instance, app->vk_surface, NULL);

        app->vk_surface = VK_NULL_HANDLE;
    }

    if (app->instance != VK_NULL_HANDLE) {
        vkDestroyInstance(app->instance, NULL);

        app->instance = VK_NULL_HANDLE;
    }
}

static int run_state_tests(struct app* app) {
    const uint32_t restore_width  = app->extent.width;
    const uint32_t restore_height = app->extent.height;
    const uint32_t output_width =
        app->output_width > 0 ? (uint32_t) app->output_width : DEFAULT_WIDTH;
    const uint32_t output_height =
        app->output_height > 0 ? (uint32_t) app->output_height : DEFAULT_HEIGHT;

    uint32_t before = (uint32_t) app->configured_count;

    xdg_toplevel_set_maximized(app->xdg_toplevel);
    wl_display_flush(app->display);

    if (wait_for_configure_state(app, before, 1, 0, output_width, output_height) != 1)
        return fail("maximize configure timeout", app->configured_width);

    wl_display_flush(app->display);

    app->extent.width  = output_width;
    app->extent.height = output_height;

    if (create_swapchain(app, VK_PRESENT_MODE_FIFO_KHR, app->extent) != 0)
        return fail("maximized swapchain", 0);

    if (render_frame(app, 1) != 0)
        return 1;

    printf("wsi: maximized %ux%u\n", app->extent.width, app->extent.height);

    before = (uint32_t) app->configured_count;

    xdg_toplevel_unset_maximized(app->xdg_toplevel);
    wl_display_flush(app->display);

    if (wait_for_configure_state(app, before, 0, 0, restore_width, restore_height) != 1)
        return fail("unmaximize configure timeout", app->configured_width);

    wl_display_flush(app->display);

    app->extent.width  = restore_width;
    app->extent.height = restore_height;

    if (create_swapchain(app, VK_PRESENT_MODE_FIFO_KHR, app->extent) != 0)
        return fail("unmaximized swapchain", 0);

    if (render_frame(app, 1) != 0)
        return 1;

    printf("wsi: unmaximized %ux%u\n", app->extent.width, app->extent.height);

    before = (uint32_t) app->configured_count;

    xdg_toplevel_set_fullscreen(app->xdg_toplevel, NULL);
    wl_display_flush(app->display);

    if (wait_for_configure_state(app, before, 0, 1, output_width, output_height) != 1)
        return fail("fullscreen configure timeout", app->configured_width);

    wl_display_flush(app->display);

    app->extent.width  = output_width;
    app->extent.height = output_height;

    if (create_swapchain(app, VK_PRESENT_MODE_FIFO_KHR, app->extent) != 0)
        return fail("fullscreen swapchain", 0);

    if (render_frame(app, 1) != 0)
        return 1;

    printf("wsi: fullscreen %ux%u\n", app->extent.width, app->extent.height);

    before = (uint32_t) app->configured_count;

    xdg_toplevel_unset_fullscreen(app->xdg_toplevel);
    wl_display_flush(app->display);

    if (wait_for_configure_state(app, before, 0, 0, restore_width, restore_height) != 1)
        return fail("unfullscreen configure timeout", app->configured_width);

    wl_display_flush(app->display);

    app->extent.width  = restore_width;
    app->extent.height = restore_height;

    if (create_swapchain(app, VK_PRESENT_MODE_FIFO_KHR, app->extent) != 0)
        return fail("unfullscreen swapchain", 0);

    if (render_frame(app, 1) != 0)
        return 1;

    printf("wsi: unfullscreen %ux%u\n", app->extent.width, app->extent.height);

    return 0;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);

    const char* socket = "/tmp/wayland-0";
    struct app  app    = {};

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--resize-test") == 0)
            app.resize_test = 1;
        else if (strcmp(argv[i], "--states-test") == 0)
            app.states_test = 1;
        else if (strcmp(argv[i], "--fullscreen") == 0)
            app.fullscreen = 1;
        else
            socket = argv[i];
    }

    app.display = wl_display_connect(socket);

    if (app.display == NULL)
        return fail("wl_display_connect", 0);

    app.registry = wl_display_get_registry(app.display);

    wl_registry_add_listener(app.registry, &registry_listener, &app);

    if (wl_display_roundtrip(app.display) < 0)
        return fail("wl_display_roundtrip(registry)", 0);

    if (app.compositor == NULL || app.xdg_wm_base == NULL)
        return fail("missing compositor/xdg_wm_base globals", 0);

    xdg_wm_base_add_listener(app.xdg_wm_base, &xdg_wm_base_listener, &app);

    app.surface     = wl_compositor_create_surface(app.compositor);
    app.xdg_surface = xdg_wm_base_get_xdg_surface(app.xdg_wm_base, app.surface);

    xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, &app);

    app.xdg_toplevel = xdg_surface_get_toplevel(app.xdg_surface);

    xdg_toplevel_add_listener(app.xdg_toplevel, &xdg_toplevel_listener, &app);
    xdg_toplevel_set_title(app.xdg_toplevel, "astia-wsi");
    xdg_toplevel_set_app_id(app.xdg_toplevel, "astia-wsi");
    wl_surface_commit(app.surface);

    if (wait_until(&app, initial_configure_ready, 5000) != 1)
        return fail("initial configure timeout", app.configured_count);

    if (app.configured_width > 0 && app.configured_height > 0) {
        app.extent.width  = (uint32_t) app.configured_width;
        app.extent.height = (uint32_t) app.configured_height;
    }
    else if (app.fullscreen && app.output_width > 0 && app.output_height > 0) {
        app.extent.width  = (uint32_t) app.output_width;
        app.extent.height = (uint32_t) app.output_height;
    }
    else {
        app.extent.width  = DEFAULT_WIDTH;
        app.extent.height = DEFAULT_HEIGHT;
    }

    printf("wsi: xdg configure %ux%u\n", app.extent.width, app.extent.height);

    if (create_vulkan_device(&app) != 0) {
        destroy_vulkan(&app);
        finish_wayland(&app);

        return 1;
    }

    uint32_t mode_count = 0;

    VkResult result = vkGetPhysicalDeviceSurfacePresentModesKHR(
        app.physical, app.vk_surface, &mode_count, NULL);

    if (result != VK_SUCCESS || mode_count == 0)
        return fail("presentModes(count)", result);

    VkPresentModeKHR modes[8] = {};

    if (mode_count > 8)
        mode_count = 8;

    result = vkGetPhysicalDeviceSurfacePresentModesKHR(app.physical, app.vk_surface,
                                                       &mode_count, modes);

    if (result != VK_SUCCESS || mode_count == 0)
        return fail("presentModes", result);

    if (run_present_modes(&app, modes, mode_count) != 0) {
        destroy_vulkan(&app);
        finish_wayland(&app);

        return 1;
    }

    if (app.states_test && run_state_tests(&app) != 0) {
        destroy_vulkan(&app);
        finish_wayland(&app);

        return 1;
    }

    if (app.resize_test) {
        printf("wsi: waiting for resize configure\n");

        if (wait_until(&app, resize_ready, 5000) != 1) {
            destroy_vulkan(&app);
            finish_wayland(&app);

            return fail("resize configure timeout", app.configured_width);
        }

        const VkExtent2D resized_extent = {
            .width  = (uint32_t) app.configured_width,
            .height = (uint32_t) app.configured_height,
        };

        if (create_swapchain(&app, VK_PRESENT_MODE_FIFO_KHR, resized_extent) != 0) {
            destroy_vulkan(&app);
            finish_wayland(&app);

            return 1;
        }

        printf("wsi: resized %ux%u\n", resized_extent.width, resized_extent.height);

        for (int frame = 0; frame < 2; frame++) {
            if (render_frame(&app, frame == 0 && !app.readback_verified) != 0) {
                destroy_vulkan(&app);
                finish_wayland(&app);

                return 1;
            }

            pump_events(&app);
        }
    }

    if (vkDeviceWaitIdle(app.device) != VK_SUCCESS)
        return fail("vkDeviceWaitIdle", 0);

    destroy_vulkan(&app);
    finish_wayland(&app);

    printf("VK_WSI_OK\n");

    return 0;
}
