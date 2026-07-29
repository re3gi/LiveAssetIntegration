import torch
from diffusers import StableDiffusionPipeline
from PIL import Image
import time

def main():
    print("Loading Stable Diffusion 1.5...")
    model_id = "runwayml/stable-diffusion-v1-5"
    
    pipe = StableDiffusionPipeline.from_pretrained(
        model_id, 
        torch_dtype=torch.float16
    ).to("cuda")

    # We prompt for a clean, flat 2D vector icon instead of "pixel art"
    prompt = "a clean flat 2D vector icon of a coffee cup, solid green background, minimal design, crisp edges, sticker style"
    negative_prompt = "shadows, gradients, photorealistic, 3d, rendering, blurry, noise, textured background"
    
    print(f"Generating base vector image...")
    image = pipe(
        prompt, 
        negative_prompt=negative_prompt, 
        num_inference_steps=25,
        guidance_scale=8.0
    ).images[0]
    
    # Save the original high-res generator output
    image.save("raw_vector_output.png")
    print("Saved raw generator output to raw_vector_output.png")

    # ── Downsampling to make perfect pixel art ──
    pixel_size = 64 # e.g. 32x32 or 64x64 pixels
    
    # Step 1: Shrink the image using NEAREST neighbor to crush the resolution into pixels
    pixel_img = image.resize((pixel_size, pixel_size), Image.Resampling.NEAREST)
    
    # Step 2: Scale it back up to 512x512 using NEAREST so it stays blocky and sharp
    final_pixel_art = pixel_img.resize((512, 512), Image.Resampling.NEAREST)
    
    final_pixel_art.save("test_sd15_output.png")
    print("Successfully generated and saved clean pixel art to test_sd15_output.png!")

if __name__ == "__main__":
    main()
