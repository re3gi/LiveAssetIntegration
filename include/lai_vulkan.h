/*
 * LiveAssetIntegration — lai_vulkan.h
 *
 * Vulkan instance/device creation helpers that enable all
 * required external memory and external semaphore extensions.
 */

#ifndef LAI_VULKAN_H
#define LAI_VULKAN_H

#include "lai_types.h"
#include "vk_mem_alloc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ──────────────────── Vulkan Context ──────────────────── */

/**
 * Encapsulates the Vulkan state for either the Producer or Consumer.
 * 
 * If you are an Engine Developer using `lai_consumer_create_with_context()`,
 * you only need to populate the fields marked as "[Consumer Required]".
 * Other fields can be left NULL/0.
 */
typedef struct LaiVulkanContext {
    /* [Consumer Required] Core Vulkan handles */
    VkInstance               instance;
    VkPhysicalDevice         physical_device;
    VkDevice                 device;

    /* [Producer Required] Graphics queue family index */
    uint32_t                 graphics_queue_family;
    
    /* [Consumer Required] Queue for submitting wait commands */
    VkQueue                  graphics_queue;

    /* Function pointers for external memory/semaphore ops */
    /* [Producer Required] Export functions */
    PFN_vkGetMemoryFdKHR              vkGetMemoryFdKHR;
    PFN_vkGetMemoryFdPropertiesKHR    vkGetMemoryFdPropertiesKHR;
    PFN_vkGetSemaphoreFdKHR           vkGetSemaphoreFdKHR;
    
    /* [Consumer Required] Import functions */
    PFN_vkImportSemaphoreFdKHR        vkImportSemaphoreFdKHR;

    /* [Producer Required] VMA allocator configured for export. 
       Consumers can leave this NULL as import uses standard vkAllocateMemory. */
    VmaAllocator             vma_allocator;

    /* [Producer Required] Command pool for transfer operations.
       Consumers can leave this NULL. */
    VkCommandPool            command_pool;

    /* [Consumer Required] Device UUID for cross-process GPU verification.
       Query this using VkPhysicalDeviceIDProperties. */
    uint8_t                  device_uuid[VK_UUID_SIZE];

    /* [Consumer Required] Memory properties for mapping memory type indices. */
    VkPhysicalDeviceMemoryProperties mem_properties;
} LaiVulkanContext;

/* ──────────────────── Initialization ──────────────────── */

typedef struct LaiVulkanCreateInfo {
    /* If true, configure VMA for external memory export (producer mode).
     * If false, only import capabilities are needed (consumer mode). */
    VkBool32 enable_export;

    /* Optional: preferred physical device index. Set to UINT32_MAX for auto-select. */
    uint32_t preferred_device_index;
} LaiVulkanCreateInfo;

/**
 * Initialize a complete Vulkan context with all extensions needed
 * for external memory operations.
 */
LaiResult lai_vulkan_init(const LaiVulkanCreateInfo* create_info,
                          LaiVulkanContext* out_ctx);

/**
 * Destroy all Vulkan resources in the context.
 */
void lai_vulkan_destroy(LaiVulkanContext* ctx);

/* ──────────────────── Utility ──────────────────── */

/**
 * Find a memory type index that satisfies the given requirements.
 */
int32_t lai_find_memory_type(const LaiVulkanContext* ctx,
                             uint32_t type_filter,
                             VkMemoryPropertyFlags properties);

/**
 * Submit a single-use command buffer and wait for completion.
 */
LaiResult lai_submit_single_command(const LaiVulkanContext* ctx,
                                    VkCommandBuffer cmd);

/**
 * Begin a single-use command buffer.
 */
LaiResult lai_begin_single_command(const LaiVulkanContext* ctx,
                                   VkCommandBuffer* out_cmd);

/**
 * Transition an image between layouts.
 */
void lai_transition_image_layout(VkCommandBuffer cmd,
                                 VkImage image,
                                 VkImageLayout old_layout,
                                 VkImageLayout new_layout);

#ifdef __cplusplus
}
#endif

#endif /* LAI_VULKAN_H */
