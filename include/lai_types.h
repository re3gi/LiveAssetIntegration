/*
 * LiveAssetIntegration — lai_types.h
 *
 * Shared type definitions, constants, and the AssetDescriptor structure
 * used for cross-process GPU asset transfer.
 */

#ifndef LAI_TYPES_H
#define LAI_TYPES_H

#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ──────────────────────── Constants ──────────────────────── */

#define LAI_ASSET_ID_MAX_LEN     64
#define LAI_SOCKET_PATH_DEFAULT  "/tmp/lai_asset_bridge.sock"
#define LAI_MAX_PENDING_ASSETS   32
#define LAI_PROTOCOL_VERSION     1

/* ──────────────────────── Error Codes ──────────────────────── */

typedef enum LaiResult {
    LAI_SUCCESS                     =  0,
    LAI_ERROR_VULKAN_INIT           = -1,
    LAI_ERROR_NO_SUITABLE_MEMORY    = -2,
    LAI_ERROR_ALLOCATION_FAILED     = -3,
    LAI_ERROR_FD_EXPORT_FAILED      = -4,
    LAI_ERROR_FD_IMPORT_FAILED      = -5,
    LAI_ERROR_IMAGE_CREATION_FAILED = -6,
    LAI_ERROR_IPC_SOCKET            = -7,
    LAI_ERROR_IPC_SEND              = -8,
    LAI_ERROR_IPC_RECV              = -9,
    LAI_ERROR_IPC_FD_PASS           = -10,
    LAI_ERROR_PNG_DECODE            = -11,
    LAI_ERROR_INVALID_PARAM         = -12,
    LAI_ERROR_DEVICE_MISMATCH       = -13,
    LAI_ERROR_SYNC_FAILED           = -14,
} LaiResult;

/* ──────────────────── Asset Descriptor ──────────────────── */

/*
 * Sent over the Unix socket alongside the file descriptors.
 * Contains everything the consumer needs to reconstruct the VkImage.
 */
typedef struct LaiAssetDescriptor {
    /* Protocol */
    uint32_t protocol_version;

    /* Identity */
    char     asset_id[LAI_ASSET_ID_MAX_LEN];

    /* Image properties */
    uint32_t width;
    uint32_t height;
    VkFormat format;          /* e.g. VK_FORMAT_R8G8B8A8_SRGB  */
    VkImageTiling tiling;     /* e.g. VK_IMAGE_TILING_OPTIMAL  */

    /* Memory properties */
    uint64_t allocation_size; /* total VkDeviceMemory size in bytes */
    uint32_t memory_type_index;

    /* Device identity — consumer must verify this matches */
    uint8_t  device_uuid[VK_UUID_SIZE];

    /* The FDs are sent separately via SCM_RIGHTS ancillary data:
     *   fd[0] = memory FD   (VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)
     *   fd[1] = semaphore FD (VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT)
     */
} LaiAssetDescriptor;

/* ──────────────────── IPC Message Wrapper ──────────────────── */

typedef enum LaiMessageType {
    LAI_MSG_ASSET_READY   = 1,   /* Producer → Consumer: new asset available     */
    LAI_MSG_ASSET_ACK     = 2,   /* Consumer → Producer: asset imported OK       */
    LAI_MSG_ASSET_NACK    = 3,   /* Consumer → Producer: import failed           */
    LAI_MSG_SHUTDOWN      = 99,  /* Either side: graceful disconnect             */
} LaiMessageType;

typedef struct LaiMessage {
    LaiMessageType     type;
    LaiAssetDescriptor descriptor;  /* Only meaningful for LAI_MSG_ASSET_READY */
} LaiMessage;

/* ──────────────────── Utility ──────────────────── */

static inline const char* lai_result_string(LaiResult r) {
    switch (r) {
        case LAI_SUCCESS:                     return "LAI_SUCCESS";
        case LAI_ERROR_VULKAN_INIT:           return "LAI_ERROR_VULKAN_INIT";
        case LAI_ERROR_NO_SUITABLE_MEMORY:    return "LAI_ERROR_NO_SUITABLE_MEMORY";
        case LAI_ERROR_ALLOCATION_FAILED:     return "LAI_ERROR_ALLOCATION_FAILED";
        case LAI_ERROR_FD_EXPORT_FAILED:      return "LAI_ERROR_FD_EXPORT_FAILED";
        case LAI_ERROR_FD_IMPORT_FAILED:      return "LAI_ERROR_FD_IMPORT_FAILED";
        case LAI_ERROR_IMAGE_CREATION_FAILED: return "LAI_ERROR_IMAGE_CREATION_FAILED";
        case LAI_ERROR_IPC_SOCKET:            return "LAI_ERROR_IPC_SOCKET";
        case LAI_ERROR_IPC_SEND:              return "LAI_ERROR_IPC_SEND";
        case LAI_ERROR_IPC_RECV:              return "LAI_ERROR_IPC_RECV";
        case LAI_ERROR_IPC_FD_PASS:           return "LAI_ERROR_IPC_FD_PASS";
        case LAI_ERROR_PNG_DECODE:            return "LAI_ERROR_PNG_DECODE";
        case LAI_ERROR_INVALID_PARAM:         return "LAI_ERROR_INVALID_PARAM";
        case LAI_ERROR_DEVICE_MISMATCH:       return "LAI_ERROR_DEVICE_MISMATCH";
        case LAI_ERROR_SYNC_FAILED:           return "LAI_ERROR_SYNC_FAILED";
        default:                              return "LAI_ERROR_UNKNOWN";
    }
}

#ifdef __cplusplus
}
#endif

#endif /* LAI_TYPES_H */
