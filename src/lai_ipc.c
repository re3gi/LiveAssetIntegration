/*
 * LiveAssetIntegration — lai_ipc.c
 *
 * Unix domain socket IPC with SCM_RIGHTS file descriptor passing.
 * This is the transport layer that moves AssetDescriptors and their
 * associated Vulkan memory/semaphore FDs between processes.
 */

#define _GNU_SOURCE
#include "lai_ipc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>

/* ──────────────────── Internal Structures ──────────────────── */

struct LaiIpcServer {
    int         socket_fd;
    char        socket_path[108]; /* sizeof(sun_path) */
};

struct LaiIpcClient {
    int         socket_fd;
};

/* ──────────────────── Helpers ──────────────────── */

/*
 * Send a message with ancillary data containing file descriptors.
 * Uses sendmsg() with SCM_RIGHTS control message.
 */
static LaiResult send_msg_with_fds(int sockfd, const void* data, size_t data_len,
                                   const int* fds, int fd_count)
{
    struct msghdr   msg   = {0};
    struct iovec    iov   = {0};
    char            cmsg_buf[CMSG_SPACE(sizeof(int) * 2)] = {0};

    /* Data payload */
    iov.iov_base = (void*)data;
    iov.iov_len  = data_len;
    msg.msg_iov    = &iov;
    msg.msg_iovlen = 1;

    /* Ancillary data: file descriptors */
    if (fds && fd_count > 0) {
        size_t fd_payload_size = sizeof(int) * (size_t)fd_count;
        msg.msg_control    = cmsg_buf;
        msg.msg_controllen = CMSG_SPACE(fd_payload_size);

        struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type  = SCM_RIGHTS;
        cmsg->cmsg_len   = CMSG_LEN(fd_payload_size);
        memcpy(CMSG_DATA(cmsg), fds, fd_payload_size);
    }

    ssize_t sent = sendmsg(sockfd, &msg, 0);
    if (sent < 0) {
        fprintf(stderr, "[LAI-IPC] sendmsg failed: %s\n", strerror(errno));
        return LAI_ERROR_IPC_SEND;
    }
    if ((size_t)sent != data_len) {
        fprintf(stderr, "[LAI-IPC] sendmsg short write: %zd / %zu\n", sent, data_len);
        return LAI_ERROR_IPC_SEND;
    }

    return LAI_SUCCESS;
}

/*
 * Receive a message with ancillary data containing file descriptors.
 */
static LaiResult recv_msg_with_fds(int sockfd, void* data, size_t data_len,
                                   int* out_fds, int* out_fd_count)
{
    struct msghdr   msg   = {0};
    struct iovec    iov   = {0};
    char            cmsg_buf[CMSG_SPACE(sizeof(int) * 2)] = {0};

    iov.iov_base   = data;
    iov.iov_len    = data_len;
    msg.msg_iov    = &iov;
    msg.msg_iovlen = 1;

    msg.msg_control    = cmsg_buf;
    msg.msg_controllen = sizeof(cmsg_buf);

    ssize_t received = recvmsg(sockfd, &msg, 0);
    if (received <= 0) {
        if (received == 0) {
            fprintf(stderr, "[LAI-IPC] Connection closed by peer\n");
        } else {
            fprintf(stderr, "[LAI-IPC] recvmsg failed: %s\n", strerror(errno));
        }
        return LAI_ERROR_IPC_RECV;
    }

    /* Extract file descriptors from ancillary data */
    *out_fd_count = 0;
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    while (cmsg != NULL) {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
            size_t fd_payload_size = cmsg->cmsg_len - CMSG_LEN(0);
            int    n_fds = (int)(fd_payload_size / sizeof(int));
            memcpy(out_fds, CMSG_DATA(cmsg), fd_payload_size);
            *out_fd_count = n_fds;
            break;
        }
        cmsg = CMSG_NXTHDR(&msg, cmsg);
    }

    return LAI_SUCCESS;
}

/* ──────────────────── Server Implementation ──────────────────── */

LaiResult lai_ipc_server_create(const char* socket_path, LaiIpcServer** out_server)
{
    if (!out_server) return LAI_ERROR_INVALID_PARAM;

    const char* path = socket_path ? socket_path : LAI_SOCKET_PATH_DEFAULT;

    LaiIpcServer* server = calloc(1, sizeof(LaiIpcServer));
    if (!server) return LAI_ERROR_IPC_SOCKET;

    strncpy(server->socket_path, path, sizeof(server->socket_path) - 1);

    /* Remove any stale socket file */
    unlink(path);

    /* Create socket */
    server->socket_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server->socket_fd < 0) {
        fprintf(stderr, "[LAI-IPC] socket() failed: %s\n", strerror(errno));
        free(server);
        return LAI_ERROR_IPC_SOCKET;
    }

    /* Bind */
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    if (bind(server->socket_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[LAI-IPC] bind() failed: %s\n", strerror(errno));
        close(server->socket_fd);
        free(server);
        return LAI_ERROR_IPC_SOCKET;
    }

    /* Listen */
    if (listen(server->socket_fd, LAI_MAX_PENDING_ASSETS) < 0) {
        fprintf(stderr, "[LAI-IPC] listen() failed: %s\n", strerror(errno));
        close(server->socket_fd);
        unlink(path);
        free(server);
        return LAI_ERROR_IPC_SOCKET;
    }

    printf("[LAI-IPC] Server listening on %s\n", path);
    *out_server = server;
    return LAI_SUCCESS;
}

LaiResult lai_ipc_server_accept(LaiIpcServer* server, int* out_client_fd)
{
    if (!server || !out_client_fd) return LAI_ERROR_INVALID_PARAM;

    int client_fd = accept(server->socket_fd, NULL, NULL);
    if (client_fd < 0) {
        fprintf(stderr, "[LAI-IPC] accept() failed: %s\n", strerror(errno));
        return LAI_ERROR_IPC_SOCKET;
    }

    printf("[LAI-IPC] Consumer connected (fd=%d)\n", client_fd);
    *out_client_fd = client_fd;
    return LAI_SUCCESS;
}

LaiResult lai_ipc_send_asset(int client_fd, const LaiMessage* msg,
                             const int* fds, int fd_count)
{
    if (!msg) return LAI_ERROR_INVALID_PARAM;
    return send_msg_with_fds(client_fd, msg, sizeof(LaiMessage), fds, fd_count);
}

LaiResult lai_ipc_recv_response(int client_fd, LaiMessage* out_msg)
{
    if (!out_msg) return LAI_ERROR_INVALID_PARAM;
    int fds[2];
    int fd_count = 0;
    return recv_msg_with_fds(client_fd, out_msg, sizeof(LaiMessage), fds, &fd_count);
}

void lai_ipc_server_destroy(LaiIpcServer* server)
{
    if (!server) return;
    if (server->socket_fd >= 0) close(server->socket_fd);
    unlink(server->socket_path);
    free(server);
    printf("[LAI-IPC] Server destroyed\n");
}

/* ──────────────────── Client Implementation ──────────────────── */

LaiResult lai_ipc_client_connect(const char* socket_path, LaiIpcClient** out_client)
{
    if (!out_client) return LAI_ERROR_INVALID_PARAM;

    const char* path = socket_path ? socket_path : LAI_SOCKET_PATH_DEFAULT;

    LaiIpcClient* client = calloc(1, sizeof(LaiIpcClient));
    if (!client) return LAI_ERROR_IPC_SOCKET;

    client->socket_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (client->socket_fd < 0) {
        fprintf(stderr, "[LAI-IPC] socket() failed: %s\n", strerror(errno));
        free(client);
        return LAI_ERROR_IPC_SOCKET;
    }

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    if (connect(client->socket_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[LAI-IPC] connect() failed: %s\n", strerror(errno));
        close(client->socket_fd);
        free(client);
        return LAI_ERROR_IPC_SOCKET;
    }

    printf("[LAI-IPC] Connected to producer at %s\n", path);
    *out_client = client;
    return LAI_SUCCESS;
}

LaiResult lai_ipc_recv_asset(LaiIpcClient* client, LaiMessage* out_msg,
                             int* out_fds, int* out_fd_count)
{
    if (!client || !out_msg || !out_fds || !out_fd_count) {
        return LAI_ERROR_INVALID_PARAM;
    }
    return recv_msg_with_fds(client->socket_fd, out_msg, sizeof(LaiMessage),
                             out_fds, out_fd_count);
}

LaiResult lai_ipc_send_response(LaiIpcClient* client, const LaiMessage* msg)
{
    if (!client || !msg) return LAI_ERROR_INVALID_PARAM;
    return send_msg_with_fds(client->socket_fd, msg, sizeof(LaiMessage), NULL, 0);
}

void lai_ipc_client_destroy(LaiIpcClient* client)
{
    if (!client) return;
    if (client->socket_fd >= 0) close(client->socket_fd);
    free(client);
    printf("[LAI-IPC] Client disconnected\n");
}
