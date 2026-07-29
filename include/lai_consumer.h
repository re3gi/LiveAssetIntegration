/*
 * LiveAssetIntegration — lai_consumer.h
 *
 * Consumer API: imports a Vulkan memory FD received over IPC,
 * reconstructs the VkImage, and makes it available as a texture
 * for rendering in a game engine.
 */

#ifndef LAI_CONSUMER_H
#define LAI_CONSUMER_H

#include "lai_types.h"
#include "lai_vulkan.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ──────────────────── Imported Asset ──────────────────── */

typedef struct LaiImportedAsset {
    /* Metadata from the producer */
    LaiAssetDescriptor descriptor;

    /* Vulkan resources (owned by consumer) */
    VkDeviceMemory       memory;
    VkImage              image;
    VkImageView          image_view;
    VkSampler            sampler;
    VkSemaphore          semaphore;   /* Imported sync semaphore */
} LaiImportedAsset;

/* ──────────────────── Consumer Context ──────────────────── */

typedef struct LaiConsumer LaiConsumer;

/**
 * Create a consumer instance with its own Vulkan context.
 */
LaiResult lai_consumer_create(LaiConsumer** out_consumer);

/**
 * Create a consumer instance using an existing Vulkan context.
 * This is intended for game engine plugin integration where the
 * engine already has a Vulkan device.
 *
 * The consumer does NOT own the context and will not destroy it.
 */
LaiResult lai_consumer_create_with_context(const LaiVulkanContext* ctx,
                                           LaiConsumer** out_consumer);

/**
 * Import an asset from file descriptors received over IPC.
 *
 * @param consumer    Consumer handle
 * @param descriptor  Asset metadata from the producer
 * @param memory_fd   The opaque memory FD (consumed on success — do NOT close)
 * @param semaphore_fd The semaphore FD (consumed on success — do NOT close)
 * @param out_asset   Receives the imported asset with VkImage/VkImageView ready
 */
LaiResult lai_consumer_import(LaiConsumer* consumer,
                              const LaiAssetDescriptor* descriptor,
                              int memory_fd,
                              int semaphore_fd,
                              LaiImportedAsset* out_asset);

/**
 * Wait on the imported semaphore to ensure producer has finished
 * writing the asset before the consumer reads it.
 */
LaiResult lai_consumer_wait_ready(LaiConsumer* consumer,
                                  const LaiImportedAsset* asset);

/**
 * Release all Vulkan resources for an imported asset.
 */
void lai_consumer_release_asset(LaiConsumer* consumer, LaiImportedAsset* asset);

/**
 * Destroy the consumer and all its resources.
 */
void lai_consumer_destroy(LaiConsumer* consumer);

/**
 * Get the underlying Vulkan context.
 */
const LaiVulkanContext* lai_consumer_get_vulkan_context(const LaiConsumer* consumer);

#ifdef __cplusplus
}
#endif

#endif /* LAI_CONSUMER_H */
