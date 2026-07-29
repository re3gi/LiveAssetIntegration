/*
 * LiveAssetIntegration — lai_ipc.h
 *
 * Unix domain socket IPC layer for passing asset descriptors
 * and file descriptors (via SCM_RIGHTS) between producer and consumer.
 */

#ifndef LAI_IPC_H
#define LAI_IPC_H

#include "lai_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ──────────────────── Server (Producer side) ──────────────────── */

typedef struct LaiIpcServer LaiIpcServer;

/**
 * Create and bind a Unix domain socket server.
 * @param socket_path  Path for the socket (NULL → LAI_SOCKET_PATH_DEFAULT)
 * @param out_server   Receives the opaque server handle
 */
LaiResult lai_ipc_server_create(const char* socket_path, LaiIpcServer** out_server);

/**
 * Block until a consumer connects. Returns the client socket fd.
 * @param server     Server handle
 * @param out_client_fd  Receives connected client socket fd
 */
LaiResult lai_ipc_server_accept(LaiIpcServer* server, int* out_client_fd);

/**
 * Send an asset descriptor + file descriptors to a connected consumer.
 * @param client_fd    Connected client socket fd
 * @param msg          Message containing the asset descriptor
 * @param fds          Array of file descriptors to pass (memory_fd, semaphore_fd)
 * @param fd_count     Number of FDs (typically 2)
 */
LaiResult lai_ipc_send_asset(int client_fd, const LaiMessage* msg,
                             const int* fds, int fd_count);

/**
 * Receive an ACK/NACK from the consumer.
 */
LaiResult lai_ipc_recv_response(int client_fd, LaiMessage* out_msg);

/**
 * Destroy the server and remove the socket file.
 */
void lai_ipc_server_destroy(LaiIpcServer* server);


/* ──────────────────── Client (Consumer side) ──────────────────── */

typedef struct LaiIpcClient LaiIpcClient;

/**
 * Connect to the producer's Unix domain socket.
 * @param socket_path  Path to connect to (NULL → LAI_SOCKET_PATH_DEFAULT)
 * @param out_client   Receives the opaque client handle
 */
LaiResult lai_ipc_client_connect(const char* socket_path, LaiIpcClient** out_client);

/**
 * Receive an asset descriptor + file descriptors from the producer.
 * @param client     Client handle
 * @param out_msg    Receives the message
 * @param out_fds    Buffer to receive FDs (must be at least 2 ints)
 * @param out_fd_count  Receives number of FDs actually received
 */
LaiResult lai_ipc_recv_asset(LaiIpcClient* client, LaiMessage* out_msg,
                             int* out_fds, int* out_fd_count);

/**
 * Send ACK/NACK back to the producer.
 */
LaiResult lai_ipc_send_response(LaiIpcClient* client, const LaiMessage* msg);

/**
 * Disconnect and clean up.
 */
void lai_ipc_client_destroy(LaiIpcClient* client);

#ifdef __cplusplus
}
#endif

#endif /* LAI_IPC_H */
