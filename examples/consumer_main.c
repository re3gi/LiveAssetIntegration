/*
 * LiveAssetIntegration — consumer_main.c
 *
 * Demo: connects to the producer, receives a GPU-shared asset,
 * imports it as a VkImage, and prints its properties.
 *
 * Usage: ./lai_consumer [socket_path]
 */

#include "lai_consumer.h"
#include "lai_ipc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv)
{
    const char* socket_path = argc > 1 ? argv[1] : NULL;

    /* ── Create consumer ── */
    LaiConsumer* consumer = NULL;
    LaiResult r = lai_consumer_create(&consumer);
    if (r != LAI_SUCCESS) {
        fprintf(stderr, "Failed to create consumer: %s\n", lai_result_string(r));
        return 1;
    }

    /* ── Connect to producer ── */
    LaiIpcClient* client = NULL;
    r = lai_ipc_client_connect(socket_path, &client);
    if (r != LAI_SUCCESS) {
        fprintf(stderr, "Failed to connect: %s\n", lai_result_string(r));
        lai_consumer_destroy(consumer);
        return 1;
    }

    /* ── Receive asset ── */
    LaiMessage msg = {0};
    int fds[2] = {-1, -1};
    int fd_count = 0;

    r = lai_ipc_recv_asset(client, &msg, fds, &fd_count);
    if (r != LAI_SUCCESS || msg.type != LAI_MSG_ASSET_READY) {
        fprintf(stderr, "Failed to receive asset: %s\n", lai_result_string(r));
        lai_ipc_client_destroy(client);
        lai_consumer_destroy(consumer);
        return 1;
    }

    printf("Received asset descriptor:\n");
    printf("  ID:     %s\n", msg.descriptor.asset_id);
    printf("  Size:   %ux%u\n", msg.descriptor.width, msg.descriptor.height);
    printf("  Format: %d\n", msg.descriptor.format);
    printf("  Alloc:  %lu bytes\n", (unsigned long)msg.descriptor.allocation_size);
    printf("  FDs:    memory=%d, semaphore=%d\n", fds[0], fds[1]);

    /* ── Import into Vulkan ── */
    LaiImportedAsset asset = {0};
    r = lai_consumer_import(consumer, &msg.descriptor, fds[0], fds[1], &asset);

    LaiMessage resp = {0};
    if (r == LAI_SUCCESS) {
        printf("\n=== IMPORT SUCCESSFUL ===\n");
        printf("  VkImage:     %p\n", (void*)asset.image);
        printf("  VkImageView: %p\n", (void*)asset.image_view);
        printf("  VkSampler:   %p\n", (void*)asset.sampler);
        printf("  VkMemory:    %p\n", (void*)asset.memory);
        printf("\nTexture is ready for rendering!\n");
        printf("In a game engine, this would now be bound to a material.\n");

        resp.type = LAI_MSG_ASSET_ACK;

        /* Wait for producer to finish upload */
        lai_consumer_wait_ready(consumer, &asset);
    } else {
        fprintf(stderr, "Import failed: %s\n", lai_result_string(r));
        resp.type = LAI_MSG_ASSET_NACK;
    }

    /* ── Send ACK/NACK ── */
    lai_ipc_send_response(client, &resp);

    /* ── Cleanup ── */
    if (r == LAI_SUCCESS) {
        lai_consumer_release_asset(consumer, &asset);
    }

    lai_ipc_client_destroy(client);
    lai_consumer_destroy(consumer);

    printf("Consumer shutdown.\n");
    return 0;
}
