/*
 * LiveAssetIntegration — lai_consumer.c
 *
 * Consumer: import a Vulkan memory FD, reconstruct VkImage,
 * create VkImageView + VkSampler for game engine use.
 *
 * FD OWNERSHIP RULES:
 *   - mem_fd / sem_fd are CONSUMED by the Vulkan driver on successful import.
 *     Do NOT close them after a successful vkAllocateMemory/vkImportSemaphoreFdKHR.
 *   - On FAILURE, the FDs are NOT consumed — the caller must close them.
 */

#include "lai_consumer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct LaiConsumer {
    LaiVulkanContext vk;
    VkBool32         owns_context;
};

LaiResult lai_consumer_create(LaiConsumer** out)
{
    if (!out) return LAI_ERROR_INVALID_PARAM;
    LaiConsumer* c = calloc(1, sizeof(LaiConsumer));
    if (!c) return LAI_ERROR_ALLOCATION_FAILED;

    LaiVulkanCreateInfo ci = { .enable_export = VK_FALSE, .preferred_device_index = UINT32_MAX };
    LaiResult r = lai_vulkan_init(&ci, &c->vk);
    if (r != LAI_SUCCESS) { free(c); return r; }

    c->owns_context = VK_TRUE;
    *out = c;
    return LAI_SUCCESS;
}

LaiResult lai_consumer_create_with_context(const LaiVulkanContext* ctx, LaiConsumer** out)
{
    if (!ctx || !out) return LAI_ERROR_INVALID_PARAM;
    LaiConsumer* c = calloc(1, sizeof(LaiConsumer));
    if (!c) return LAI_ERROR_ALLOCATION_FAILED;

    c->vk = *ctx; /* shallow copy — consumer does NOT own these resources */
    c->owns_context = VK_FALSE;
    *out = c;
    return LAI_SUCCESS;
}

LaiResult lai_consumer_import(LaiConsumer* c, const LaiAssetDescriptor* desc,
                              int mem_fd, int sem_fd, LaiImportedAsset* out)
{
    if (!c || !desc || !out) return LAI_ERROR_INVALID_PARAM;
    memset(out, 0, sizeof(*out));
    out->descriptor = *desc;

    LaiVulkanContext* vk = &c->vk;

    /* ── 0. Validate inputs ── */

    /* Verify device UUID — memory type indices are only valid on the same GPU */
    if (memcmp(desc->device_uuid, vk->device_uuid, VK_UUID_SIZE) != 0) {
        fprintf(stderr, "[LAI-CON] Device UUID mismatch!\n");
        close(mem_fd);
        close(sem_fd);
        return LAI_ERROR_DEVICE_MISMATCH;
    }

    /* Validate memory type index is in range */
    if (desc->memory_type_index >= vk->mem_properties.memoryTypeCount) {
        fprintf(stderr, "[LAI-CON] memory_type_index %u >= memoryTypeCount %u\n",
                desc->memory_type_index, vk->mem_properties.memoryTypeCount);
        close(mem_fd);
        close(sem_fd);
        return LAI_ERROR_NO_SUITABLE_MEMORY;
    }

    /* ── 1. Import memory from FD ── */
    VkImportMemoryFdInfoKHR import_fd = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
        .fd = mem_fd
    };
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &import_fd,
        .allocationSize = desc->allocation_size,
        .memoryTypeIndex = desc->memory_type_index
    };
    VkResult vr = vkAllocateMemory(vk->device, &mai, NULL, &out->memory);
    if (vr != VK_SUCCESS) {
        fprintf(stderr, "[LAI-CON] vkAllocateMemory import failed: %d\n", vr);
        /* Vulkan spec: FD is NOT consumed on failure — we must close it */
        close(mem_fd);
        close(sem_fd);
        return LAI_ERROR_FD_IMPORT_FAILED;
    }
    /* mem_fd is now owned by the driver — do NOT close it */

    /* ── 2. Create VkImage matching producer's format ── */
    /*
     * CRITICAL: We MUST chain VkExternalMemoryImageCreateInfo here too.
     * The producer created its image with this chain, which affects the
     * driver's internal memory requirements (alignment, memoryTypeBits).
     * Without it, vkBindImageMemory may fail because the image wasn't
     * declared as externally-backed, and its memory requirements won't
     * match the imported allocation.
     */
    VkExternalMemoryImageCreateInfo ext_img = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT
    };
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &ext_img,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = desc->format,
        .extent = { desc->width, desc->height, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = desc->tiling,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
    };
    vr = vkCreateImage(vk->device, &ici, NULL, &out->image);
    if (vr != VK_SUCCESS) {
        vkFreeMemory(vk->device, out->memory, NULL);
        close(sem_fd);
        return LAI_ERROR_IMAGE_CREATION_FAILED;
    }

    /* ── 3. Bind imported memory to image ── */
    vr = vkBindImageMemory(vk->device, out->image, out->memory, 0);
    if (vr != VK_SUCCESS) {
        fprintf(stderr, "[LAI-CON] vkBindImageMemory failed: %d\n", vr);
        vkDestroyImage(vk->device, out->image, NULL);
        vkFreeMemory(vk->device, out->memory, NULL);
        close(sem_fd);
        return LAI_ERROR_FD_IMPORT_FAILED;
    }

    /* ── 4. Create VkImageView ── */
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = out->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = desc->format,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
    };
    vr = vkCreateImageView(vk->device, &ivci, NULL, &out->image_view);
    if (vr != VK_SUCCESS) {
        vkDestroyImage(vk->device, out->image, NULL);
        vkFreeMemory(vk->device, out->memory, NULL);
        close(sem_fd);
        return LAI_ERROR_IMAGE_CREATION_FAILED;
    }

    /* ── 5. Create VkSampler ── */
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = 1.0f
    };
    vkCreateSampler(vk->device, &sci, NULL, &out->sampler);

    /* ── 6. Import semaphore from FD ── */
    VkSemaphoreCreateInfo semci = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    vkCreateSemaphore(vk->device, &semci, NULL, &out->semaphore);

    VkImportSemaphoreFdInfoKHR imp_sem = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
        .semaphore = out->semaphore,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
        .fd = sem_fd
    };
    vr = vk->vkImportSemaphoreFdKHR(vk->device, &imp_sem);
    if (vr != VK_SUCCESS) {
        fprintf(stderr, "[LAI-CON] Semaphore import failed: %d\n", vr);
        /* Vulkan spec: FD is NOT consumed on failure — we must close it */
        close(sem_fd);
        /* Non-fatal — texture still usable, just no sync guarantee */
    }
    /* On success, sem_fd is now owned by the driver — do NOT close it */

    printf("[LAI-CON] Imported '%s' %ux%u (%lu bytes)\n",
           desc->asset_id, desc->width, desc->height,
           (unsigned long)desc->allocation_size);
    return LAI_SUCCESS;
}

LaiResult lai_consumer_wait_ready(LaiConsumer* c, const LaiImportedAsset* a)
{
    if (!c || !a || !a->semaphore) return LAI_ERROR_INVALID_PARAM;

    /* Wait by submitting a dummy command that waits on the semaphore */
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &a->semaphore,
        .pWaitDstStageMask = (VkPipelineStageFlags[]){ VK_PIPELINE_STAGE_ALL_COMMANDS_BIT }
    };
    vkQueueSubmit(c->vk.graphics_queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(c->vk.graphics_queue);
    return LAI_SUCCESS;
}

void lai_consumer_release_asset(LaiConsumer* c, LaiImportedAsset* a)
{
    if (!c || !a) return;
    VkDevice d = c->vk.device;
    if (a->sampler) vkDestroySampler(d, a->sampler, NULL);
    if (a->image_view) vkDestroyImageView(d, a->image_view, NULL);
    if (a->image) vkDestroyImage(d, a->image, NULL);
    /*
     * vkFreeMemory releases THIS process's reference to the underlying DMA-BUF.
     * The GPU memory is only truly freed when ALL references (producer + all
     * consumers) have been released. No double-free risk.
     */
    if (a->memory) vkFreeMemory(d, a->memory, NULL);
    if (a->semaphore) vkDestroySemaphore(d, a->semaphore, NULL);
    memset(a, 0, sizeof(*a));
}

void lai_consumer_destroy(LaiConsumer* c)
{
    if (!c) return;
    if (c->owns_context) lai_vulkan_destroy(&c->vk);
    free(c);
}

const LaiVulkanContext* lai_consumer_get_vulkan_context(const LaiConsumer* c)
{
    return c ? &c->vk : NULL;
}
