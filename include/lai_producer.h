/*
 * LiveAssetIntegration — lai_producer.h
 *
 * Producer API: decodes PNG images, uploads them to VMA-allocated
 * Vulkan GPU memory with external export enabled, and exports the
 * backing file descriptor for cross-process sharing.
 */

#ifndef LAI_PRODUCER_H
#define LAI_PRODUCER_H

#include "lai_types.h"
#include "lai_vulkan.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ──────────────────── Exported Asset ──────────────────── */

typedef struct LaiExportedAsset {
    /* The asset descriptor ready to send over IPC */
    LaiAssetDescriptor descriptor;

    /* Exported file descriptors */
    int memory_fd;       /* Opaque FD for the VkDeviceMemory         */
    int semaphore_fd;    /* Opaque FD for the completion semaphore    */

    /* Vulkan resources (owned by producer, for lifecycle management) */
    VkImage              image;
    VmaAllocation        allocation;
    VkSemaphore          semaphore;
} LaiExportedAsset;

/* ──────────────────── Producer Context ──────────────────── */

typedef struct LaiProducer LaiProducer;

/**
 * Create a producer instance with its own Vulkan context.
 */
LaiResult lai_producer_create(LaiProducer** out_producer);

/**
 * Load a PNG file from disk, upload to GPU, and export as a shared asset.
 *
 * @param producer   Producer handle
 * @param png_path   Path to the PNG file
 * @param asset_id   Unique identifier for this asset (max 63 chars)
 * @param out_asset  Receives the exported asset with FDs ready to send
 */
LaiResult lai_producer_export_png(LaiProducer* producer,
                                  const char* png_path,
                                  const char* asset_id,
                                  LaiExportedAsset* out_asset);

/**
 * Load raw RGBA pixel data, upload to GPU, and export as a shared asset.
 *
 * @param producer    Producer handle
 * @param pixels      RGBA pixel data (row-major, tightly packed)
 * @param width       Image width in pixels
 * @param height      Image height in pixels
 * @param asset_id    Unique identifier for this asset
 * @param out_asset   Receives the exported asset with FDs ready to send
 */
LaiResult lai_producer_export_rgba(LaiProducer* producer,
                                   const uint8_t* pixels,
                                   uint32_t width,
                                   uint32_t height,
                                   const char* asset_id,
                                   LaiExportedAsset* out_asset);

/**
 * Release producer-side resources for an exported asset.
 * Call this AFTER the consumer has confirmed import (ACK).
 *
 * Note: The FDs have already been transferred to the consumer by this point.
 * This only cleans up the producer's local VkImage/VmaAllocation/VkSemaphore.
 */
void lai_producer_release_asset(LaiProducer* producer, LaiExportedAsset* asset);

/**
 * Destroy the producer and all its resources.
 */
void lai_producer_destroy(LaiProducer* producer);

/**
 * Get the underlying Vulkan context (for advanced usage).
 */
const LaiVulkanContext* lai_producer_get_vulkan_context(const LaiProducer* producer);

#ifdef __cplusplus
}
#endif

#endif /* LAI_PRODUCER_H */
