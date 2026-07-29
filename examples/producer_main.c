/*
 * LiveAssetIntegration — producer_main.c
 *
 * Demo: loads a PNG, exports it as a GPU-shared asset,
 * and serves it to consumers over a Unix socket.
 *
 * Usage: ./lai_producer <path_to_png> [asset_id] [socket_path]
 */

#include "lai_producer.h"
#include "lai_ipc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

static volatile int g_running = 1;
static void on_sigint(int sig) { (void)sig; g_running = 0; }

int main(int argc, char** argv)
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <png_path> [asset_id] [socket_path]\n", argv[0]);
        return 1;
    }

    const char* png_path    = argv[1];
    const char* asset_id    = argc > 2 ? argv[2] : "live_texture_0";
    const char* socket_path = argc > 3 ? argv[3] : NULL;

    signal(SIGINT, on_sigint);
    signal(SIGPIPE, SIG_IGN);

    /* ── Create producer ── */
    LaiProducer* producer = NULL;
    LaiResult r = lai_producer_create(&producer);
    if (r != LAI_SUCCESS) {
        fprintf(stderr, "Failed to create producer: %s\n", lai_result_string(r));
        return 1;
    }

    /* ── Export the PNG as a shared GPU asset ── */
    LaiExportedAsset asset = {0};
    r = lai_producer_export_png(producer, png_path, asset_id, &asset);
    if (r != LAI_SUCCESS) {
        fprintf(stderr, "Failed to export PNG: %s\n", lai_result_string(r));
        lai_producer_destroy(producer);
        return 1;
    }

    printf("Asset exported successfully. Waiting for consumers...\n");

    /* ── Start IPC server ── */
    LaiIpcServer* server = NULL;
    r = lai_ipc_server_create(socket_path, &server);
    if (r != LAI_SUCCESS) {
        fprintf(stderr, "Failed to create IPC server: %s\n", lai_result_string(r));
        lai_producer_release_asset(producer, &asset);
        lai_producer_destroy(producer);
        return 1;
    }

    /* ── Accept consumers and send the asset ── */
    while (g_running) {
        printf("Waiting for consumer connection...\n");

        int client_fd = -1;
        r = lai_ipc_server_accept(server, &client_fd);
        if (r != LAI_SUCCESS) {
            if (!g_running) break;
            continue;
        }

        /* Duplicate FDs so we can serve multiple consumers */
        int fds[2] = {
            dup(asset.memory_fd),
            dup(asset.semaphore_fd),
        };

        LaiMessage msg = {
            .type = LAI_MSG_ASSET_READY,
            .descriptor = asset.descriptor,
        };

        r = lai_ipc_send_asset(client_fd, &msg, fds, 2);

        /*
         * sendmsg(SCM_RIGHTS) creates kernel-level copies of fds[0]/fds[1]
         * for the receiver. Our copies are still open — close them now
         * regardless of success or failure.
         */
        close(fds[0]);
        close(fds[1]);

        if (r != LAI_SUCCESS) {
            fprintf(stderr, "Failed to send asset: %s\n", lai_result_string(r));
        } else {
            printf("Asset sent to consumer!\n");

            /* Wait for ACK */
            LaiMessage resp = {0};
            lai_ipc_recv_response(client_fd, &resp);
            printf("Consumer response: %s\n",
                   resp.type == LAI_MSG_ASSET_ACK ? "ACK" : "NACK");
        }

        close(client_fd);
    }

    /* ── Cleanup ── */
    lai_ipc_server_destroy(server);
    lai_producer_release_asset(producer, &asset);
    lai_producer_destroy(producer);

    printf("Producer shutdown.\n");
    return 0;
}
