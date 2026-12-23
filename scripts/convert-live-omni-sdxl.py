"""Convert the locally available SDXL checkpoint to Diffusers format."""
import os
import sys
from pathlib import Path

os.environ["HF_HUB_DISABLE_TELEMETRY"] = "1"
from diffusers import StableDiffusionXLPipeline
import torch

checkpoint, destination = map(Path, sys.argv[1:3])
pipeline = StableDiffusionXLPipeline.from_single_file(
    str(checkpoint), torch_dtype=torch.float16, use_safetensors=True,
)
pipeline.save_pretrained(str(destination), safe_serialization=True)
