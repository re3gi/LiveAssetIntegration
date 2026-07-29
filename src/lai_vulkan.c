/*
 * LiveAssetIntegration — lai_vulkan.c
 *
 * Vulkan instance and device creation with external memory extensions.
 * Creates VMA allocator configured for external memory export.
 */

#define VMA_EXTERNAL_MEMORY 1
#include "lai_vulkan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* g_instance_exts[] = {
    VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME,
    VK_KHR_EXTERNAL_SEMAPHORE_CAPABILITIES_EXTENSION_NAME,
};

static const char* g_device_exts[] = {
    VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
    VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,
    VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
    VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
    VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
};

#define VK_CHECK(call, msg) do {                      \
    VkResult _r = (call);                             \
    if (_r != VK_SUCCESS) {                           \
        fprintf(stderr, "[LAI-VK] %s: %d\n", msg, _r); \
        return LAI_ERROR_VULKAN_INIT;                 \
    }                                                 \
} while(0)

LaiResult lai_vulkan_init(const LaiVulkanCreateInfo* ci, LaiVulkanContext* ctx)
{
    if (!ci || !ctx) return LAI_ERROR_INVALID_PARAM;
    memset(ctx, 0, sizeof(*ctx));

    /* Instance */
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "LAI", .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &ai,
        .enabledExtensionCount = 3, .ppEnabledExtensionNames = g_instance_exts };
    VK_CHECK(vkCreateInstance(&ici, NULL, &ctx->instance), "vkCreateInstance");

    /* Physical device */
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(ctx->instance, &n, NULL);
    if (!n) return LAI_ERROR_VULKAN_INIT;
    VkPhysicalDevice* gpus = calloc(n, sizeof(VkPhysicalDevice));
    vkEnumeratePhysicalDevices(ctx->instance, &n, gpus);
    uint32_t sel = (ci->preferred_device_index < n) ? ci->preferred_device_index : 0;
    ctx->physical_device = gpus[sel];
    free(gpus);

    /* Device UUID */
    VkPhysicalDeviceIDProperties idp = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
    VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &idp };
    PFN_vkGetPhysicalDeviceProperties2 gp2 = (PFN_vkGetPhysicalDeviceProperties2)
        vkGetInstanceProcAddr(ctx->instance, "vkGetPhysicalDeviceProperties2");
    if (gp2) { gp2(ctx->physical_device, &p2); memcpy(ctx->device_uuid, idp.deviceUUID, VK_UUID_SIZE); }

    /* Queue family */
    uint32_t qc = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(ctx->physical_device, &qc, NULL);
    VkQueueFamilyProperties* qp = calloc(qc, sizeof(VkQueueFamilyProperties));
    vkGetPhysicalDeviceQueueFamilyProperties(ctx->physical_device, &qc, qp);
    ctx->graphics_queue_family = UINT32_MAX;
    for (uint32_t i = 0; i < qc; i++)
        if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { ctx->graphics_queue_family = i; break; }
    free(qp);
    if (ctx->graphics_queue_family == UINT32_MAX) return LAI_ERROR_VULKAN_INIT;

    /* Logical device */
    float prio = 1.0f;
    VkDeviceQueueCreateInfo dqci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = ctx->graphics_queue_family, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &dqci,
        .enabledExtensionCount = 6, .ppEnabledExtensionNames = g_device_exts };
    VK_CHECK(vkCreateDevice(ctx->physical_device, &dci, NULL, &ctx->device), "vkCreateDevice");
    vkGetDeviceQueue(ctx->device, ctx->graphics_queue_family, 0, &ctx->graphics_queue);

    /* Extension function pointers */
    ctx->vkGetMemoryFdKHR = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(ctx->device, "vkGetMemoryFdKHR");
    ctx->vkGetMemoryFdPropertiesKHR = (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(ctx->device, "vkGetMemoryFdPropertiesKHR");
    ctx->vkGetSemaphoreFdKHR = (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(ctx->device, "vkGetSemaphoreFdKHR");
    ctx->vkImportSemaphoreFdKHR = (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(ctx->device, "vkImportSemaphoreFdKHR");

    /* Memory properties */
    vkGetPhysicalDeviceMemoryProperties(ctx->physical_device, &ctx->mem_properties);

    /* VMA with external memory */
    VkExternalMemoryHandleTypeFlagsKHR ext[VK_MAX_MEMORY_TYPES] = {0};
    if (ci->enable_export)
        for (uint32_t i = 0; i < ctx->mem_properties.memoryTypeCount; i++)
            ext[i] = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

    VmaAllocatorCreateInfo vci = { .physicalDevice = ctx->physical_device,
        .device = ctx->device, .instance = ctx->instance,
        .vulkanApiVersion = VK_API_VERSION_1_1,
        .pTypeExternalMemoryHandleTypes = ci->enable_export ? ext : NULL };
    VK_CHECK(vmaCreateAllocator(&vci, &ctx->vma_allocator), "vmaCreateAllocator");

    /* Command pool */
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = ctx->graphics_queue_family };
    VK_CHECK(vkCreateCommandPool(ctx->device, &cpci, NULL, &ctx->command_pool), "vkCreateCommandPool");

    printf("[LAI-VK] Init OK (export=%s)\n", ci->enable_export ? "yes" : "no");
    return LAI_SUCCESS;
}

void lai_vulkan_destroy(LaiVulkanContext* ctx)
{
    if (!ctx) return;
    if (ctx->device) {
        vkDeviceWaitIdle(ctx->device);
        if (ctx->command_pool) vkDestroyCommandPool(ctx->device, ctx->command_pool, NULL);
        if (ctx->vma_allocator) vmaDestroyAllocator(ctx->vma_allocator);
        vkDestroyDevice(ctx->device, NULL);
    }
    if (ctx->instance) vkDestroyInstance(ctx->instance, NULL);
    memset(ctx, 0, sizeof(*ctx));
}

int32_t lai_find_memory_type(const LaiVulkanContext* ctx, uint32_t filter, VkMemoryPropertyFlags props)
{
    for (uint32_t i = 0; i < ctx->mem_properties.memoryTypeCount; i++)
        if ((filter & (1u << i)) && (ctx->mem_properties.memoryTypes[i].propertyFlags & props) == props)
            return (int32_t)i;
    return -1;
}

LaiResult lai_begin_single_command(const LaiVulkanContext* ctx, VkCommandBuffer* out)
{
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    if (vkAllocateCommandBuffers(ctx->device, &ai, out) != VK_SUCCESS) return LAI_ERROR_VULKAN_INIT;
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(*out, &bi);
    return LAI_SUCCESS;
}

LaiResult lai_submit_single_command(const LaiVulkanContext* ctx, VkCommandBuffer cmd)
{
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    VkFence fence;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vkCreateFence(ctx->device, &fci, NULL, &fence);
    vkQueueSubmit(ctx->graphics_queue, 1, &si, fence);
    vkWaitForFences(ctx->device, 1, &fence, VK_TRUE, UINT64_MAX);
    vkDestroyFence(ctx->device, fence, NULL);
    vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
    return LAI_SUCCESS;
}

void lai_transition_image_layout(VkCommandBuffer cmd, VkImage image,
                                 VkImageLayout old_l, VkImageLayout new_l)
{
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = old_l, .newLayout = new_l,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkPipelineStageFlags ss = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ds = ss;
    if (old_l == VK_IMAGE_LAYOUT_UNDEFINED && new_l == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ss = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT; ds = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (old_l == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && new_l == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        ss = VK_PIPELINE_STAGE_TRANSFER_BIT; ds = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }
    vkCmdPipelineBarrier(cmd, ss, ds, 0, 0, NULL, 0, NULL, 1, &b);
}
