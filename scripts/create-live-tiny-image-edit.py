"""Create an untrained Qwen Image Edit fixture for live API checks."""
import pathlib
import sys

import torch
from diffusers import (AutoencoderKLQwenImage, FlowMatchEulerDiscreteScheduler,
                       QwenImageEditPipeline, QwenImageTransformer2DModel)
from transformers import (Qwen2_5_VLConfig, Qwen2_5_VLForConditionalGeneration,
                          Qwen2VLImageProcessor, Qwen2VLProcessor, Qwen2VLVideoProcessor, Qwen2Tokenizer)

target, tokenizer_path = map(pathlib.Path, sys.argv[1:3])
torch.manual_seed(0)
torch.set_num_threads(4)
tokenizer = Qwen2Tokenizer.from_pretrained(tokenizer_path, local_files_only=True)
text = {"vocab_size": len(tokenizer), "hidden_size": 64, "intermediate_size": 128,
        "num_hidden_layers": 1, "num_attention_heads": 4, "num_key_value_heads": 2,
        "rope_parameters": {"rope_type": "default", "rope_theta": 10000, "mrope_section": [2, 3, 3]}}
vision = {"depth": 1, "hidden_size": 32, "intermediate_size": 64, "num_heads": 4,
          "out_hidden_size": 64, "fullatt_block_indexes": [0], "patch_size": 14}
encoder = Qwen2_5_VLForConditionalGeneration(Qwen2_5_VLConfig(text_config=text, vision_config=vision))
processor = Qwen2VLProcessor(image_processor=Qwen2VLImageProcessor(), tokenizer=tokenizer,
                             video_processor=Qwen2VLVideoProcessor())
vae = AutoencoderKLQwenImage(base_dim=8, dim_mult=[1, 2, 4, 4], num_res_blocks=1)
transformer = QwenImageTransformer2DModel(num_layers=1, attention_head_dim=64,
    num_attention_heads=2, joint_attention_dim=64, axes_dims_rope=(16, 24, 24))
pipeline = QwenImageEditPipeline(scheduler=FlowMatchEulerDiscreteScheduler(), vae=vae,
    text_encoder=encoder, tokenizer=tokenizer, processor=processor, transformer=transformer)
pipeline.save_pretrained(target, safe_serialization=True)
print("Untrained Qwen Image Edit fixture saved")
