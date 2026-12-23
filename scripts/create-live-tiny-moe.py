"""Create an untrained Qwen3 MoE checkpoint for isolated vLLM rank tests."""
import pathlib
import sys

import torch
from transformers import AutoTokenizer, Qwen3MoeConfig, Qwen3MoeForCausalLM

source, target = map(pathlib.Path, sys.argv[1:3])
target.mkdir(parents=True, exist_ok=True)
torch.manual_seed(0)
torch.set_num_threads(4)
tokenizer = AutoTokenizer.from_pretrained(source, local_files_only=True)
tokenizer.save_pretrained(target)
config = Qwen3MoeConfig(vocab_size=len(tokenizer), hidden_size=64, intermediate_size=128,
    moe_intermediate_size=32, num_hidden_layers=2, num_attention_heads=4,
    num_key_value_heads=2, head_dim=16, num_experts=4, num_experts_per_tok=2,
    max_position_embeddings=2048, tie_word_embeddings=True)
Qwen3MoeForCausalLM(config).save_pretrained(target, safe_serialization=True)
print("Untrained Qwen3 MoE fixture saved")
