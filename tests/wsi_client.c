#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>
#include <wayland-client.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct wl_compositor* compositor = NULL;
static struct wl_surface*    surface    = NULL;

static void registry_global(void* data, struct wl_registry* registry, uint32_t name,
                            const char* interface, uint32_t version) {
    (void) data;
    (void) version;

    if (strcmp(interface, wl_compositor_interface.name) == 0)
        compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 1);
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

static int fail(const char* what, long value) {
    printf("WSI_CLIENT_FAIL: %s (%ld)\n", what, value);

    return 1;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);

    const char* socket = argc > 1 ? argv[1] : "/tmp/wayland-0";

    struct wl_display* display = wl_display_connect(socket);
    if (display == NULL)
        return fail("wl_display_connect", 0);

    struct wl_registry* registry = wl_display_get_registry(display);

    wl_registry_add_listener(registry, &registry_listener, NULL);

    if (wl_display_roundtrip(display) < 0)
        return fail("wl_display_roundtrip", 0);

    if (compositor == NULL)
        return fail("no wl_compositor", 0);

    surface = wl_compositor_create_surface(compositor);
    if (surface == NULL)
        return fail("wl_compositor_create_surface", 0);

    if (wl_display_roundtrip(display) < 0)
        return fail("wl_display_roundtrip surface", 0);

    const char*       extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                                      VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app_info     = {
            .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
            .pApplicationName   = "astia-wsi-client",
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
    VkInstance instance = VK_NULL_HANDLE;
    VkResult   result   = vkCreateInstance(&instance_info, NULL, &instance);
    if (result != VK_SUCCESS)
        return fail("vkCreateInstance", result);

    VkWaylandSurfaceCreateInfoKHR surface_info = {
        .sType   = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = display,
        .surface = surface,
    };
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;

    result = vkCreateWaylandSurfaceKHR(instance, &surface_info, NULL, &vk_surface);
    if (result != VK_SUCCESS)
        return fail("vkCreateWaylandSurfaceKHR", result);

    printf("wsi: surface created\n");

    uint32_t device_count = 0;

    result = vkEnumeratePhysicalDevices(instance, &device_count, NULL);

    if (result != VK_SUCCESS || device_count == 0)
        return fail("vkEnumeratePhysicalDevices(count)", result);

    VkPhysicalDevice devices[4] = {};

    if (device_count > 4)
        device_count = 4;

    result = vkEnumeratePhysicalDevices(instance, &device_count, devices);

    if (result != VK_SUCCESS || device_count == 0)
        return fail("vkEnumeratePhysicalDevices", result);

    VkPhysicalDevice physical = devices[0];

    uint32_t family_count = 0;

    vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, NULL);

    VkQueueFamilyProperties families[16] = {};
    uint32_t                family_limit = family_count > 16 ? 16 : family_count;

    vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_limit, families);

    uint32_t family = UINT32_MAX;

    for (uint32_t i = 0; i < family_limit; i++) {
        VkBool32 supported = VK_FALSE;

        vkGetPhysicalDeviceSurfaceSupportKHR(physical, i, vk_surface, &supported);

        if (families[i].queueCount > 0 &&
            (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && supported) {
            family = i;

            break;
        }
    }

    if (family == UINT32_MAX)
        return fail("no surface queue family", 0);

    float priority = 1.0f;

    VkDeviceQueueCreateInfo queue_info = {
        .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family,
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
    VkDevice device = VK_NULL_HANDLE;

    result = vkCreateDevice(physical, &device_info, NULL, &device);
    if (result != VK_SUCCESS)
        return fail("vkCreateDevice", result);

    VkQueue queue = VK_NULL_HANDLE;

    vkGetDeviceQueue(device, family, 0, &queue);

    uint32_t format_count = 0;

    result =
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical, vk_surface, &format_count, NULL);

    if (result != VK_SUCCESS || format_count == 0)
        return fail("surfaceFormats(count)", result);

    VkSurfaceFormatKHR formats[16]  = {};
    uint32_t           format_limit = format_count > 16 ? 16 : format_count;

    result = vkGetPhysicalDeviceSurfaceFormatsKHR(physical, vk_surface, &format_limit,
                                                  formats);

    if (result != VK_SUCCESS || format_limit == 0)
        return fail("surfaceFormats", result);

    VkSurfaceFormatKHR chosen = formats[0];

    for (uint32_t i = 0; i < format_limit; i++) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM)
            chosen = formats[i];
    }

    VkSurfaceCapabilitiesKHR caps = {};

    result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, vk_surface, &caps);
    if (result != VK_SUCCESS)
        return fail("surfaceCapabilities", result);

    VkExtent2D extent = caps.currentExtent;

    if (extent.width == UINT32_MAX || extent.width == 0 || extent.height == 0) {
        extent.width  = 64;
        extent.height = 64;
    }

    VkSwapchainCreateInfoKHR swapchain_info = {
        .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface          = vk_surface,
        .minImageCount    = caps.minImageCount,
        .imageFormat      = chosen.format,
        .imageColorSpace  = chosen.colorSpace,
        .imageExtent      = extent,
        .imageArrayLayers = 1,
        .imageUsage       = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform     = caps.currentTransform,
        .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode      = VK_PRESENT_MODE_FIFO_KHR,
        .clipped          = VK_TRUE,
    };
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;

    result = vkCreateSwapchainKHR(device, &swapchain_info, NULL, &swapchain);
    if (result != VK_SUCCESS)
        return fail("vkCreateSwapchainKHR", result);

    printf("wsi: swapchain created\n");

    uint32_t image_count = 0;

    result = vkGetSwapchainImagesKHR(device, swapchain, &image_count, NULL);

    if (result != VK_SUCCESS || image_count == 0)
        return fail("vkGetSwapchainImagesKHR(count)", result);

    VkImage images[8] = {};

    if (image_count > 8)
        image_count = 8;

    result = vkGetSwapchainImagesKHR(device, swapchain, &image_count, images);
    if (result != VK_SUCCESS)
        return fail("vkGetSwapchainImagesKHR", result);

    VkSemaphoreCreateInfo semaphore_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    VkSemaphore image_ready = VK_NULL_HANDLE;
    VkSemaphore render_done = VK_NULL_HANDLE;

    result = vkCreateSemaphore(device, &semaphore_info, NULL, &image_ready);
    if (result != VK_SUCCESS)
        return fail("vkCreateSemaphore(image_ready)", result);

    result = vkCreateSemaphore(device, &semaphore_info, NULL, &render_done);
    if (result != VK_SUCCESS)
        return fail("vkCreateSemaphore(render_done)", result);

    uint32_t image_index = 0;

    result = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, image_ready,
                                   VK_NULL_HANDLE, &image_index);
    if (result != VK_SUCCESS)
        return fail("vkAcquireNextImageKHR", result);

    VkCommandPoolCreateInfo pool_info = {
        .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = family,
    };
    VkCommandPool pool = VK_NULL_HANDLE;

    result = vkCreateCommandPool(device, &pool_info, NULL, &pool);
    if (result != VK_SUCCESS)
        return fail("vkCreateCommandPool", result);

    VkCommandBufferAllocateInfo cmd_info = {
        .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool        = pool,
        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkCommandBuffer command = VK_NULL_HANDLE;

    result = vkAllocateCommandBuffers(device, &cmd_info, &command);
    if (result != VK_SUCCESS)
        return fail("vkAllocateCommandBuffers", result);

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };

    result = vkBeginCommandBuffer(command, &begin_info);
    if (result != VK_SUCCESS)
        return fail("vkBeginCommandBuffer", result);

    VkImageSubresourceRange range = {
        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = 1,
    };
    VkImageMemoryBarrier barrier = {
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask       = 0,
        .dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = images[image_index],
        .subresourceRange    = range,
    };

    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                         &barrier);

    VkClearColorValue clear_color = {.float32 = {0.0f, 1.0f, 0.0f, 1.0f}};

    vkCmdClearColorImage(command, images[image_index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_color, 1, &range);

    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1,
                         &barrier);

    result = vkEndCommandBuffer(command);
    if (result != VK_SUCCESS)
        return fail("vkEndCommandBuffer", result);

    VkPipelineStageFlags wait_stage  = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo         submit_info = {
                .sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .waitSemaphoreCount   = 1,
                .pWaitSemaphores      = &image_ready,
                .pWaitDstStageMask    = &wait_stage,
                .commandBufferCount   = 1,
                .pCommandBuffers      = &command,
                .signalSemaphoreCount = 1,
                .pSignalSemaphores    = &render_done,
    };

    result = vkQueueSubmit(queue, 1, &submit_info, VK_NULL_HANDLE);
    if (result != VK_SUCCESS)
        return fail("vkQueueSubmit", result);

    VkPresentInfoKHR present_info = {
        .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores    = &render_done,
        .swapchainCount     = 1,
        .pSwapchains        = &swapchain,
        .pImageIndices      = &image_index,
    };

    result = vkQueuePresentKHR(queue, &present_info);
    if (result != VK_SUCCESS)
        return fail("vkQueuePresentKHR", result);

    result = vkQueueWaitIdle(queue);
    if (result != VK_SUCCESS)
        return fail("vkQueueWaitIdle", result);

    printf("wsi: presented\n");

    if (wl_display_roundtrip(display) < 0)
        return fail("wl_display_roundtrip present", 0);

    vkDestroyCommandPool(device, pool, NULL);
    vkDestroySemaphore(device, render_done, NULL);
    vkDestroySemaphore(device, image_ready, NULL);
    vkDestroySwapchainKHR(device, swapchain, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, vk_surface, NULL);
    vkDestroyInstance(instance, NULL);
    wl_surface_destroy(surface);
    wl_compositor_destroy(compositor);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);

    printf("VK_WSI_OK\n");

    return 0;
}
