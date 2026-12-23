"""Create a deterministic, untrained Wan fixture for live server contract tests."""
import pathlib
import sys
import hashlib
import urllib.request

import torch
from diffusers import AutoencoderKLWan, UniPCMultistepScheduler, WanPipeline, WanTransformer3DModel
from transformers import T5TokenizerFast, UMT5Config, UMT5EncoderModel

target = pathlib.Path(sys.argv[1])
tokenizer_path = target.parent / "tiny-wan-tokenizer"
tokenizer_path.mkdir(parents=True, exist_ok=True)
base = ("https://huggingface.co/Wan-AI/Wan2.1-T2V-1.3B-Diffusers/resolve/"
        "0fad780a534b6463e45facd96134c9f345acfa5b/tokenizer/")
for name, digest in {
    "spiece.model": "e3909a67b780650b35cf529ac782ad2b6b26e6d1f849d3fbb6a872905f452458",
    "tokenizer.json": "20a46ac256746594ed7e1e3ef733b83fbc5a6f0922aa7480eda961743de080ef",
    "tokenizer_config.json": None, "special_tokens_map.json": None,
}.items():
    path = tokenizer_path / name
    if not path.exists():
        with urllib.request.urlopen(base + name, timeout=90) as response:
            path.write_bytes(response.read())
    if digest and hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise RuntimeError("Tokenizer checksum mismatch")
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
