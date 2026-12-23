"""Create an untrained Stable Audio fixture for the Omni audio API."""
import pathlib
import sys

import torch
from diffusers import (AutoencoderOobleck, CosineDPMSolverMultistepScheduler,
                       StableAudioDiTModel, StableAudioPipeline, StableAudioProjectionModel)
from transformers import T5Config, T5EncoderModel, T5TokenizerFast

target, tokenizer_path = map(pathlib.Path, sys.argv[1:3])
torch.manual_seed(0)
torch.set_num_threads(4)
tokenizer = T5TokenizerFast.from_pretrained(tokenizer_path, local_files_only=True)
tokenizer.model_max_length = 128
encoder = T5EncoderModel(T5Config(vocab_size=len(tokenizer), d_model=32, d_ff=64,
                                  d_kv=8, num_heads=4, num_layers=1))
vae = AutoencoderOobleck(encoder_hidden_size=8, downsampling_ratios=[2, 2],
                         channel_multiples=[1, 2], decoder_channels=8,
                         decoder_input_channels=4, sampling_rate=48000)
transformer = StableAudioDiTModel(sample_size=1024, in_channels=4, out_channels=4,
    num_layers=1, attention_head_dim=16, num_attention_heads=2,
    num_key_value_attention_heads=2, cross_attention_dim=32, time_proj_dim=16,
    global_states_input_dim=64, cross_attention_input_dim=32)
projection = StableAudioProjectionModel(text_encoder_dim=32, conditioning_dim=32,
                                       min_value=0, max_value=100)
pipeline = StableAudioPipeline(vae=vae, text_encoder=encoder, tokenizer=tokenizer,
    transformer=transformer, projection_model=projection,
    scheduler=CosineDPMSolverMultistepScheduler())
pipeline.save_pretrained(target, safe_serialization=True)
print("Untrained Stable Audio fixture saved")
