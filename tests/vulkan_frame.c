// Render an offscreen triangle through the Vulkan stack and copy the pixels
// into a Wayland SHM pool buffer for the Vulkan presentation smoke test.

#include "vulkan_frame.h"

#include "vulkan_triangle_spv.h"
#include <vulkan/vulkan.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(const char* what, long value) {
    printf("VULKAN_FRAME_FAIL: %s (%ld)\n", what, value);

    return 1;
}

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

int wayland_vulkan_render(uint8_t* destination, uint32_t width, uint32_t height,
                          uint32_t stride) {
    if (destination == NULL || width == 0 || height == 0 || stride < width * 4)
        return fail("wayland_vulkan_render arguments", 0);

    VkApplicationInfo app_info = {
        .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName   = "astia-vulkan-probe",
        .applicationVersion = 1,
        .pEngineName        = "astia",
        .engineVersion      = 1,
        .apiVersion         = VK_API_VERSION_1_0,
    };
    VkInstanceCreateInfo instance_info = {
        .sType            = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app_info,
    };
    VkInstance instance = VK_NULL_HANDLE;
    VkResult   result   = vkCreateInstance(&instance_info, NULL, &instance);

    if (result != VK_SUCCESS)
        return fail("vkCreateInstance", result);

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

    VkPhysicalDeviceProperties props = {};

    vkGetPhysicalDeviceProperties(devices[0], &props);

    uint32_t family_count = 0;

    vkGetPhysicalDeviceQueueFamilyProperties(devices[0], &family_count, NULL);

    if (family_count == 0)
        return fail("vkGetPhysicalDeviceQueueFamilyProperties", 0);

    VkQueueFamilyProperties families[16] = {};
    uint32_t                family_limit = family_count > 16 ? 16 : family_count;

    vkGetPhysicalDeviceQueueFamilyProperties(devices[0], &family_limit, families);

    uint32_t family = UINT32_MAX;

    for (uint32_t i = 0; i < family_limit; i++) {
        if (families[i].queueCount > 0 && family == UINT32_MAX)
            family = i;
    }

    if (family == UINT32_MAX)
        return fail("no queue family", family_count);

    float priority = 1.0f;

    VkDeviceQueueCreateInfo queue_info = {
        .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family,
        .queueCount       = 1,
        .pQueuePriorities = &priority,
    };
    VkDeviceCreateInfo device_info = {
        .sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos    = &queue_info,
    };
    VkDevice device = VK_NULL_HANDLE;

    result = vkCreateDevice(devices[0], &device_info, NULL, &device);
    if (result != VK_SUCCESS)
        return fail("vkCreateDevice", result);

    VkQueue queue = VK_NULL_HANDLE;

    vkGetDeviceQueue(device, family, 0, &queue);

    if (queue == VK_NULL_HANDLE)
        return fail("vkGetDeviceQueue", 0);

    VkPhysicalDeviceMemoryProperties memory_props = {};

    vkGetPhysicalDeviceMemoryProperties(devices[0], &memory_props);

    const VkDeviceSize buffer_size = (VkDeviceSize) width * height * 4;
    VkImageCreateInfo  image_info  = {
          .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
          .imageType   = VK_IMAGE_TYPE_2D,
          .format      = VK_FORMAT_R8G8B8A8_UNORM,
          .extent      = {width, height, 1},
          .mipLevels   = 1,
          .arrayLayers = 1,
          .samples     = VK_SAMPLE_COUNT_1_BIT,
          .tiling      = VK_IMAGE_TILING_OPTIMAL,
          .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
          .sharingMode   = VK_SHARING_MODE_EXCLUSIVE,
          .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage image = VK_NULL_HANDLE;

    result = vkCreateImage(device, &image_info, NULL, &image);
    if (result != VK_SUCCESS)
        return fail("vkCreateImage", result);

    VkMemoryRequirements image_reqs = {};

    vkGetImageMemoryRequirements(device, image, &image_reqs);

    const uint32_t image_type = find_memory_type(&memory_props, image_reqs.memoryTypeBits,
                                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (image_type == UINT32_MAX)
        return fail("image memory type", image_reqs.memoryTypeBits);

    VkMemoryAllocateInfo image_alloc = {
        .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize  = image_reqs.size,
        .memoryTypeIndex = image_type,
    };
    VkDeviceMemory image_memory = VK_NULL_HANDLE;

    result = vkAllocateMemory(device, &image_alloc, NULL, &image_memory);
    if (result != VK_SUCCESS)
        return fail("vkAllocateMemory(image)", result);

    result = vkBindImageMemory(device, image, image_memory, 0);
    if (result != VK_SUCCESS)
        return fail("vkBindImageMemory", result);

    VkBufferCreateInfo buffer_info = {
        .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size        = buffer_size,
        .usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer buffer = VK_NULL_HANDLE;

    result = vkCreateBuffer(device, &buffer_info, NULL, &buffer);
    if (result != VK_SUCCESS)
        return fail("vkCreateBuffer", result);

    VkMemoryRequirements buffer_reqs = {};

    vkGetBufferMemoryRequirements(device, buffer, &buffer_reqs);

    const uint32_t buffer_type = find_memory_type(
        &memory_props, buffer_reqs.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (buffer_type == UINT32_MAX)
        return fail("buffer memory type", buffer_reqs.memoryTypeBits);

    VkMemoryAllocateInfo buffer_alloc = {
        .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize  = buffer_reqs.size,
        .memoryTypeIndex = buffer_type,
    };
    VkDeviceMemory buffer_memory = VK_NULL_HANDLE;

    result = vkAllocateMemory(device, &buffer_alloc, NULL, &buffer_memory);
    if (result != VK_SUCCESS)
        return fail("vkAllocateMemory(buffer)", result);

    result = vkBindBufferMemory(device, buffer, buffer_memory, 0);
    if (result != VK_SUCCESS)
        return fail("vkBindBufferMemory", result);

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

    const VkImageSubresourceRange range = {
        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = 1,
    };
    const VkImageMemoryBarrier to_transfer_dst = {
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask       = 0,
        .dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image,
        .subresourceRange    = range,
    };

    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                         &to_transfer_dst);

    const VkClearColorValue clear_color = {.float32 = {0.0f, 1.0f, 0.0f, 1.0f}};

    vkCmdClearColorImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         &clear_color, 1, &range);

    const VkImageMemoryBarrier to_transfer_src = {
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image,
        .subresourceRange    = range,
    };

    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                         &to_transfer_src);

    const VkBufferImageCopy copy_region = {
        .imageSubresource =
            {
                .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel       = 0,
                .baseArrayLayer = 0,
                .layerCount     = 1,
            },
        .imageExtent = {width, height, 1},
    };

    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer,
                           1, &copy_region);

    const VkImageMemoryBarrier to_host = {
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask       = VK_ACCESS_HOST_READ_BIT,
        .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image,
        .subresourceRange    = range,
    };

    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 0, NULL, 1, &to_host);

    result = vkEndCommandBuffer(command);
    if (result != VK_SUCCESS)
        return fail("vkEndCommandBuffer", result);

    VkSubmitInfo submit_info = {
        .sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers    = &command,
    };

    result = vkQueueSubmit(queue, 1, &submit_info, VK_NULL_HANDLE);
    if (result != VK_SUCCESS)
        return fail("vkQueueSubmit", result);

    result = vkQueueWaitIdle(queue);
    if (result != VK_SUCCESS)
        return fail("vkQueueWaitIdle", result);

    void* mapped = NULL;

    result = vkMapMemory(device, buffer_memory, 0, buffer_size, 0, &mapped);
    if (result != VK_SUCCESS)
        return fail("vkMapMemory", result);

    const uint8_t* pixels = mapped;

    int mismatch = -1;

    for (uint32_t i = 0; i < width * height; i++) {
        const uint8_t* pixel = pixels + (size_t) i * 4;

        if (pixel[0] != 0 || pixel[1] != 255 || pixel[2] != 0 || pixel[3] != 255) {
            mismatch = (int) i;

            break;
        }
    }

    if (mismatch >= 0) {
        const uint8_t* pixel = pixels + (size_t) mismatch * 4;

        return fail("offscreen clear readback", mismatch);
    }

    vkUnmapMemory(device, buffer_memory);

    VkImageViewCreateInfo view_info = {
        .sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image    = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format   = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange =
            {
                .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel   = 0,
                .levelCount     = 1,
                .baseArrayLayer = 0,
                .layerCount     = 1,
            },
    };
    VkImageView image_view = VK_NULL_HANDLE;

    result = vkCreateImageView(device, &view_info, NULL, &image_view);
    if (result != VK_SUCCESS)
        return fail("vkCreateImageView", result);

    const VkAttachmentDescription color_attachment = {
        .format         = VK_FORMAT_R8G8B8A8_UNORM,
        .samples        = VK_SAMPLE_COUNT_1_BIT,
        .loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp        = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout    = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };
    const VkAttachmentReference color_reference = {
        .attachment = 0,
        .layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    const VkSubpassDescription subpass = {
        .pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments    = &color_reference,
    };
    const VkSubpassDependency dependency = {
        .srcSubpass    = VK_SUBPASS_EXTERNAL,
        .dstSubpass    = 0,
        .srcStageMask  = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };
    const VkRenderPassCreateInfo render_pass_info = {
        .sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments    = &color_attachment,
        .subpassCount    = 1,
        .pSubpasses      = &subpass,
        .dependencyCount = 1,
        .pDependencies   = &dependency,
    };
    VkRenderPass render_pass = VK_NULL_HANDLE;

    result = vkCreateRenderPass(device, &render_pass_info, NULL, &render_pass);
    if (result != VK_SUCCESS)
        return fail("vkCreateRenderPass", result);

    const VkFramebufferCreateInfo framebuffer_info = {
        .sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass      = render_pass,
        .attachmentCount = 1,
        .pAttachments    = &image_view,
        .width           = width,
        .height          = height,
        .layers          = 1,
    };
    VkFramebuffer framebuffer = VK_NULL_HANDLE;

    result = vkCreateFramebuffer(device, &framebuffer_info, NULL, &framebuffer);
    if (result != VK_SUCCESS)
        return fail("vkCreateFramebuffer", result);

    const VkShaderModuleCreateInfo vertex_shader_info = {
        .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(triangle_vertex_shader),
        .pCode    = triangle_vertex_shader,
    };
    const VkShaderModuleCreateInfo fragment_shader_info = {
        .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(triangle_fragment_shader),
        .pCode    = triangle_fragment_shader,
    };
    VkShaderModule vertex_shader   = VK_NULL_HANDLE;
    VkShaderModule fragment_shader = VK_NULL_HANDLE;

    result = vkCreateShaderModule(device, &vertex_shader_info, NULL, &vertex_shader);
    if (result != VK_SUCCESS)
        return fail("vkCreateShaderModule(vertex)", result);

    result = vkCreateShaderModule(device, &fragment_shader_info, NULL, &fragment_shader);
    if (result != VK_SUCCESS)
        return fail("vkCreateShaderModule(fragment)", result);

    const VkPipelineShaderStageCreateInfo shader_stages[2] = {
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
    const VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    const VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    const VkViewport viewport = {
        .x        = 0.0f,
        .y        = 0.0f,
        .width    = (float) width,
        .height   = (float) height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    const VkRect2D scissor = {
        .offset = {0, 0},
        .extent = {width, height},
    };
    const VkPipelineViewportStateCreateInfo viewport_state = {
        .sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .pViewports    = &viewport,
        .scissorCount  = 1,
        .pScissors     = &scissor,
    };
    const VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode    = VK_CULL_MODE_NONE,
        .frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth   = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo multisample = {
        .sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineColorBlendAttachmentState color_blend_attachment = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    const VkPipelineColorBlendStateCreateInfo color_blend = {
        .sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments    = &color_blend_attachment,
    };
    const VkPipelineLayoutCreateInfo pipeline_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
    };
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;

    result =
        vkCreatePipelineLayout(device, &pipeline_layout_info, NULL, &pipeline_layout);
    if (result != VK_SUCCESS)
        return fail("vkCreatePipelineLayout", result);

    const VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount          = 2,
        .pStages             = shader_stages,
        .pVertexInputState   = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState      = &viewport_state,
        .pRasterizationState = &rasterization,
        .pMultisampleState   = &multisample,
        .pColorBlendState    = &color_blend,
        .layout              = pipeline_layout,
        .renderPass          = render_pass,
        .subpass             = 0,
    };
    VkPipeline pipeline = VK_NULL_HANDLE;

    result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, NULL,
                                       &pipeline);
    if (result != VK_SUCCESS)
        return fail("vkCreateGraphicsPipelines", result);

    result = vkResetCommandBuffer(command, 0);
    if (result != VK_SUCCESS)
        return fail("vkResetCommandBuffer", result);

    result = vkBeginCommandBuffer(command, &begin_info);
    if (result != VK_SUCCESS)
        return fail("vkBeginCommandBuffer(triangle)", result);

    const VkClearValue render_clear = {
        .color = {.float32 = {0.0f, 0.0f, 0.0f, 1.0f}},
    };
    const VkRenderPassBeginInfo render_pass_begin = {
        .sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass      = render_pass,
        .framebuffer     = framebuffer,
        .renderArea      = {.offset = {0, 0}, .extent = {width, height}},
        .clearValueCount = 1,
        .pClearValues    = &render_clear,
    };

    vkCmdBeginRenderPass(command, &render_pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);

    const VkImageMemoryBarrier render_to_copy = {
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask       = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image,
        .subresourceRange    = range,
    };

    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                         &render_to_copy);
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer,
                           1, &copy_region);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 0, NULL, 1, &to_host);

    result = vkEndCommandBuffer(command);
    if (result != VK_SUCCESS)
        return fail("vkEndCommandBuffer(triangle)", result);

    result = vkQueueSubmit(queue, 1, &submit_info, VK_NULL_HANDLE);
    if (result != VK_SUCCESS)
        return fail("vkQueueSubmit(triangle)", result);

    result = vkQueueWaitIdle(queue);
    if (result != VK_SUCCESS)
        return fail("vkQueueWaitIdle(triangle)", result);

    result = vkMapMemory(device, buffer_memory, 0, buffer_size, 0, &mapped);
    if (result != VK_SUCCESS)
        return fail("vkMapMemory(triangle)", result);

    const uint8_t* triangle_pixels = mapped;
    const uint8_t* center_pixel =
        triangle_pixels + ((size_t) (height / 2) * width + width / 2) * 4;
    const uint8_t* corner_pixel = triangle_pixels;

    if (center_pixel[0] != 0 || center_pixel[1] != 255 || center_pixel[2] != 0 ||
        center_pixel[3] != 255)
        return fail("triangle center pixel", center_pixel[1]);

    if (corner_pixel[0] != 0 || corner_pixel[1] != 0 || corner_pixel[2] != 0 ||
        corner_pixel[3] != 255)
        return fail("triangle corner pixel", corner_pixel[1]);

    for (uint32_t row = 0; row < height; row++) {
        memcpy(destination + (size_t) row * stride,
               triangle_pixels + (size_t) row * width * 4, (size_t) width * 4);
    }

    vkUnmapMemory(device, buffer_memory);
    printf("VULKAN_FRAME_RENDERED\n");

    vkDestroyPipeline(device, pipeline, NULL);
    vkDestroyPipelineLayout(device, pipeline_layout, NULL);
    vkDestroyShaderModule(device, fragment_shader, NULL);
    vkDestroyShaderModule(device, vertex_shader, NULL);
    vkDestroyFramebuffer(device, framebuffer, NULL);
    vkDestroyRenderPass(device, render_pass, NULL);
    vkDestroyImageView(device, image_view, NULL);
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, buffer_memory, NULL);
    vkDestroyImage(device, image, NULL);
    vkFreeMemory(device, image_memory, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);

    return 0;
}
