/*
 * LiveAssetIntegration — lai_producer.c
 *
 * Producer: decode PNG → upload to VMA-allocated GPU memory
 * with external export → export FD + semaphore FD.
 */

#include "lai_producer.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct LaiProducer {
    LaiVulkanContext vk;
};

LaiResult lai_producer_create(LaiProducer** out)
{
    if (!out) return LAI_ERROR_INVALID_PARAM;
    LaiProducer* p = calloc(1, sizeof(LaiProducer));
    if (!p) return LAI_ERROR_ALLOCATION_FAILED;

    LaiVulkanCreateInfo ci = { .enable_export = VK_TRUE, .preferred_device_index = UINT32_MAX };
    LaiResult r = lai_vulkan_init(&ci, &p->vk);
    if (r != LAI_SUCCESS) { free(p); return r; }

    *out = p;
    return LAI_SUCCESS;
}

/*
 * Core export logic: given raw RGBA pixels, create a VkImage backed by
 * exportable VMA memory, upload via staging buffer, export the FD.
 */
LaiResult lai_producer_export_rgba(LaiProducer* p, const uint8_t* pixels,
                                   uint32_t w, uint32_t h, const char* id,
                                   LaiExportedAsset* out)
{
    if (!p || !pixels || !w || !h || !id || !out) return LAI_ERROR_INVALID_PARAM;
    memset(out, 0, sizeof(*out));
    out->memory_fd = -1;
    out->semaphore_fd = -1;

    LaiVulkanContext* vk = &p->vk;
    VkDeviceSize img_size = (VkDeviceSize)w * h * 4;

    /* ── 1. Create staging buffer (host-visible) ── */
    VkBuffer staging_buf;
    VmaAllocation staging_alloc;
    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = img_size, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
    VmaAllocationCreateInfo saci = { .usage = VMA_MEMORY_USAGE_AUTO,
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                 VMA_ALLOCATION_CREATE_MAPPED_BIT };

    VmaAllocationInfo sai;
    VkResult vr = vmaCreateBuffer(vk->vma_allocator, &bci, &saci,
                                   &staging_buf, &staging_alloc, &sai);
    if (vr != VK_SUCCESS) return LAI_ERROR_ALLOCATION_FAILED;

    memcpy(sai.pMappedData, pixels, img_size);
    vmaFlushAllocation(vk->vma_allocator, staging_alloc, 0, VK_WHOLE_SIZE);

    /* ── 2. Create exportable VkImage via VMA ── */
    VkExternalMemoryImageCreateInfo ext_img = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };

    VkImageCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &ext_img,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_SRGB,
        .extent = { w, h, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };

    VmaAllocationCreateInfo iaci = {
        .flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE };

    VmaAllocationInfo iai;
    vr = vmaCreateImage(vk->vma_allocator, &ici, &iaci,
                         &out->image, &out->allocation, &iai);
    if (vr != VK_SUCCESS) {
        vmaDestroyBuffer(vk->vma_allocator, staging_buf, staging_alloc);
        return LAI_ERROR_IMAGE_CREATION_FAILED;
    }

    /* ── 3. Upload: transition → copy → transition ── */
    VkCommandBuffer cmd;
    lai_begin_single_command(vk, &cmd);

    lai_transition_image_layout(cmd, out->image,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { w, h, 1 } };
    vkCmdCopyBufferToImage(cmd, staging_buf, out->image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    lai_transition_image_layout(cmd, out->image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    lai_submit_single_command(vk, cmd);

    /* Cleanup staging */
    vmaDestroyBuffer(vk->vma_allocator, staging_buf, staging_alloc);

    /* ── 4. Export memory FD ── */
    VkMemoryGetFdInfoKHR fd_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
        .memory = iai.deviceMemory,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
    vr = vk->vkGetMemoryFdKHR(vk->device, &fd_info, &out->memory_fd);
    if (vr != VK_SUCCESS) {
        out->memory_fd = -1;
        return LAI_ERROR_FD_EXPORT_FAILED;
    }

    /* ── 5. Create + export semaphore ── */
    VkExportSemaphoreCreateInfo exp_sem = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT };
    VkSemaphoreCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &exp_sem };
    vr = vkCreateSemaphore(vk->device, &sci, NULL, &out->semaphore);
    if (vr != VK_SUCCESS) {
        close(out->memory_fd); out->memory_fd = -1;
        return LAI_ERROR_SYNC_FAILED;
    }

    /* Signal the semaphore via an empty submit */
    VkSubmitInfo sig = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .signalSemaphoreCount = 1, .pSignalSemaphores = &out->semaphore };
    vkQueueSubmit(vk->graphics_queue, 1, &sig, VK_NULL_HANDLE);
    vkQueueWaitIdle(vk->graphics_queue);

    VkSemaphoreGetFdInfoKHR sem_fd_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = out->semaphore,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT };
    vr = vk->vkGetSemaphoreFdKHR(vk->device, &sem_fd_info, &out->semaphore_fd);
    if (vr != VK_SUCCESS) {
        close(out->memory_fd); out->memory_fd = -1;
        out->semaphore_fd = -1;
        return LAI_ERROR_SYNC_FAILED;
    }

    /* ── 6. Fill descriptor ── */
    out->descriptor.protocol_version = LAI_PROTOCOL_VERSION;
    strncpy(out->descriptor.asset_id, id, LAI_ASSET_ID_MAX_LEN - 1);
    out->descriptor.width = w;
    out->descriptor.height = h;
    out->descriptor.format = VK_FORMAT_R8G8B8A8_SRGB;
    out->descriptor.tiling = VK_IMAGE_TILING_OPTIMAL;
    out->descriptor.allocation_size = iai.size;
    out->descriptor.memory_type_index = iai.memoryType;
    memcpy(out->descriptor.device_uuid, vk->device_uuid, VK_UUID_SIZE);

    printf("[LAI-PROD] Exported '%s' %ux%u (fd=%d, sem_fd=%d, %lu bytes)\n",
           id, w, h, out->memory_fd, out->semaphore_fd,
           (unsigned long)iai.size);
    return LAI_SUCCESS;
}

LaiResult lai_producer_export_png(LaiProducer* p, const char* path,
                                  const char* id, LaiExportedAsset* out)
{
    if (!path) return LAI_ERROR_INVALID_PARAM;

    int w, h, ch;
    uint8_t* pixels = stbi_load(path, &w, &h, &ch, 4); /* force RGBA */
    if (!pixels) {
        fprintf(stderr, "[LAI-PROD] Failed to load PNG: %s\n", path);
        return LAI_ERROR_PNG_DECODE;
    }

    LaiResult r = lai_producer_export_rgba(p, pixels, (uint32_t)w, (uint32_t)h, id, out);
    stbi_image_free(pixels);
    return r;
}

void lai_producer_release_asset(LaiProducer* p, LaiExportedAsset* a)
{
    if (!p || !a) return;
    LaiVulkanContext* vk = &p->vk;

    /*
     * Close the exported FDs. These were obtained from vkGetMemoryFdKHR /
     * vkGetSemaphoreFdKHR and are owned by the application per Vulkan spec.
     * The FDs we sent to consumers via sendmsg(SCM_RIGHTS) are kernel-level
     * duplicates — closing ours does NOT affect the consumer's copies.
     */
    if (a->memory_fd >= 0)    { close(a->memory_fd);    a->memory_fd = -1; }
    if (a->semaphore_fd >= 0) { close(a->semaphore_fd);  a->semaphore_fd = -1; }

    if (a->semaphore) vkDestroySemaphore(vk->device, a->semaphore, NULL);
    if (a->image) vmaDestroyImage(vk->vma_allocator, a->image, a->allocation);
    memset(a, 0, sizeof(*a));
}

void lai_producer_destroy(LaiProducer* p)
{
    if (!p) return;
    lai_vulkan_destroy(&p->vk);
    free(p);
}

const LaiVulkanContext* lai_producer_get_vulkan_context(const LaiProducer* p)
{
    return p ? &p->vk : NULL;
}
