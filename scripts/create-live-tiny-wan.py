"""Create a deterministic, untrained Wan fixture for live server contract tests."""
import pathlib
import sys

import torch
from diffusers import AutoencoderKLWan, UniPCMultistepScheduler, WanPipeline, WanTransformer3DModel
from transformers import T5TokenizerFast, UMT5Config, UMT5EncoderModel

target = pathlib.Path(sys.argv[1])
tokenizer_path = target.parent / "wan21-t2v-1.3b" / "tokenizer"
torch.manual_seed(0)
torch.set_num_threads(4)
tokenizer = T5TokenizerFast.from_pretrained(tokenizer_path, local_files_only=True)
encoder = UMT5EncoderModel(UMT5Config(
    vocab_size=len(tokenizer), d_model=32, d_ff=64, d_kv=16, num_heads=2,
    num_layers=1, dropout_rate=0.0, feed_forward_proj="gated-gelu"))
transformer = WanTransformer3DModel(
    num_attention_heads=2, attention_head_dim=16, in_channels=16, out_channels=16,
    text_dim=32, freq_dim=32, ffn_dim=64, num_layers=1, rope_max_seq_len=128)
vae = AutoencoderKLWan(base_dim=8, dim_mult=[1, 2, 4, 4], num_res_blocks=1, z_dim=16)
pipeline = WanPipeline(tokenizer=tokenizer, text_encoder=encoder, transformer=transformer,
                       vae=vae, scheduler=UniPCMultistepScheduler())
pipeline.save_pretrained(target, safe_serialization=True)
print("Untrained Wan fixture saved")
