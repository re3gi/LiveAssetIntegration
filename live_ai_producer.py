import os
import ctypes
import time
import torch
from diffusers import StableDiffusionPipeline
from PIL import Image

# ────────────────────────────────────────────────────────────
# 1. CTypes Definitions for LiveAssetIntegration
# ────────────────────────────────────────────────────────────

lib = ctypes.CDLL(os.path.abspath("build/liblai_core.so"))

class LaiAssetDescriptor(ctypes.Structure):
    _fields_ = [
        ("protocol_version", ctypes.c_uint32),
        ("asset_id", ctypes.c_char * 64),
        ("width", ctypes.c_uint32),
        ("height", ctypes.c_uint32),
        ("format", ctypes.c_int32),
        ("tiling", ctypes.c_int32),
        ("allocation_size", ctypes.c_uint64),
        ("memory_type_index", ctypes.c_uint32),
        ("device_uuid", ctypes.c_uint8 * 16),
    ]

class LaiExportedAsset(ctypes.Structure):
    _fields_ = [
        ("descriptor", LaiAssetDescriptor),
        ("memory_fd", ctypes.c_int),
        ("semaphore_fd", ctypes.c_int),
        ("image", ctypes.c_void_p),
        ("allocation", ctypes.c_void_p),
        ("semaphore", ctypes.c_void_p),
    ]

class LaiMessage(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int32),
        ("descriptor", LaiAssetDescriptor),
    ]

# Function signatures
lib.lai_producer_create.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
lib.lai_producer_create.restype = ctypes.c_int

lib.lai_producer_export_rgba.argtypes = [
    ctypes.c_void_p,                 # producer
    ctypes.POINTER(ctypes.c_uint8),  # pixels
    ctypes.c_uint32,                 # width
    ctypes.c_uint32,                 # height
    ctypes.c_char_p,                 # asset_id
    ctypes.POINTER(LaiExportedAsset) # out_asset
]
lib.lai_producer_export_rgba.restype = ctypes.c_int

lib.lai_producer_release_asset.argtypes = [ctypes.c_void_p, ctypes.POINTER(LaiExportedAsset)]
lib.lai_producer_destroy.argtypes = [ctypes.c_void_p]

lib.lai_ipc_server_create.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)]
lib.lai_ipc_server_create.restype = ctypes.c_int

lib.lai_ipc_server_accept.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
lib.lai_ipc_server_accept.restype = ctypes.c_int

lib.lai_ipc_send_asset.argtypes = [ctypes.c_int, ctypes.POINTER(LaiMessage), ctypes.POINTER(ctypes.c_int), ctypes.c_int]
lib.lai_ipc_send_asset.restype = ctypes.c_int

lib.lai_ipc_recv_response.argtypes = [ctypes.c_int, ctypes.POINTER(LaiMessage)]
lib.lai_ipc_recv_response.restype = ctypes.c_int

# ────────────────────────────────────────────────────────────
# 2. Python AI Producer
# ────────────────────────────────────────────────────────────

def main():
    print("[AI-PRODUCER] Initializing C Vulkan Producer Context...")
    producer_ptr = ctypes.c_void_p()
    res = lib.lai_producer_create(ctypes.byref(producer_ptr))
    if res != 0:
        print(f"Failed to create producer: {res}")
        return

    print("[AI-PRODUCER] Loading Stable Diffusion 1.5...")
    pipe = StableDiffusionPipeline.from_pretrained(
        "runwayml/stable-diffusion-v1-5", 
        torch_dtype=torch.float16
    ).to("cuda")

    print("[AI-PRODUCER] Starting Unix Socket IPC Server...")
    server_ptr = ctypes.c_void_p()
    socket_path = b"/tmp/lai_asset_bridge.sock"
    
    # Ensure previous socket file is removed
    if os.path.exists(socket_path):
        os.remove(socket_path)
        
    res = lib.lai_ipc_server_create(socket_path, ctypes.byref(server_ptr))
    if res != 0:
        print(f"Failed to create IPC server: {res}")
        return

    print("[AI-PRODUCER] Persistent Generation Server Online. Waiting for Engine...")
    
    while True:
        client_fd = ctypes.c_int()
        res = lib.lai_ipc_server_accept(server_ptr, ctypes.byref(client_fd))
        if res != 0:
            continue
            
        print("[AI-PRODUCER] Engine connected! Waiting for prompt...")
        
        req_msg = LaiMessage()
        res = lib.lai_ipc_recv_response(client_fd.value, ctypes.byref(req_msg))
        if res != 0 or req_msg.type != 4: # 4 = LAI_MSG_ASSET_REQUEST
            print("[AI-PRODUCER] Client disconnected without sending a valid request.")
            os.close(client_fd.value)
            continue
            
        prompt = req_msg.descriptor.asset_id.decode('utf-8', errors='ignore').strip('\x00')
        print(f"[AI-PRODUCER] Received Prompt: {prompt}")
        
        # Generate directly into memory
        start_time = time.time()
        image = pipe(
            prompt, 
            negative_prompt="shadows, gradients, photorealistic, 3d, rendering, blurry, noise, textured background", 
            num_inference_steps=25,
            guidance_scale=8.0
        ).images[0]
        
        # Downsample trick for pixel art!
        pixel_img = image.resize((64, 64), Image.Resampling.NEAREST)
        final_img = pixel_img.resize((512, 512), Image.Resampling.NEAREST)
        final_img = final_img.convert("RGBA")
        print(f"[AI-PRODUCER] Generation finished in {time.time() - start_time:.2f}s")
        
        # Convert PIL Image to raw C bytes
        raw_bytes = final_img.tobytes()
        c_pixels = (ctypes.c_uint8 * len(raw_bytes)).from_buffer_copy(raw_bytes)
        
        exported_asset = LaiExportedAsset()
        res = lib.lai_producer_export_rgba(
            producer_ptr,
            c_pixels,
            final_img.width,
            final_img.height,
            prompt.encode('utf-8')[:63],
            ctypes.byref(exported_asset)
        )
        if res != 0:
            print(f"Failed to export RGBA to Vulkan: {res}")
            os.close(client_fd.value)
            continue
            
        print(f"[AI-PRODUCER] Exported successfully! Memory FD: {exported_asset.memory_fd}")
        
        # Prepare message
        msg = LaiMessage()
        msg.type = 1 # LAI_MSG_ASSET_READY
        msg.descriptor = exported_asset.descriptor
        
        # Duplicate FDs using os.dup so the producer doesn't lose them if send fails
        fd_array = (ctypes.c_int * 2)(os.dup(exported_asset.memory_fd), os.dup(exported_asset.semaphore_fd))
        
        res = lib.lai_ipc_send_asset(client_fd.value, ctypes.byref(msg), fd_array, 2)
        if res == 0:
            resp = LaiMessage()
            lib.lai_ipc_recv_response(client_fd.value, ctypes.byref(resp))
        
        # Close our duplicated FDs since sendmsg copied them to the kernel
        os.close(fd_array[0])
        os.close(fd_array[1])
        os.close(client_fd.value)
        
        # Cleanup the VMA allocation for this asset after passing it off
        # Wait, if we release it immediately, the engine might not have imported it? 
        # The consumer wait_ready ensures it's imported!
        lib.lai_producer_release_asset(producer_ptr, ctypes.byref(exported_asset))

if __name__ == "__main__":
    main()
