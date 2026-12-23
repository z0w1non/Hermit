"""Create a local sparse patch that preserves one checkpoint value."""
import argparse
from pathlib import Path

import torch
from safetensors import safe_open
from vllm.distributed.weight_transfer.sparse_disk_engine import save_sparse_patches
from vllm.distributed.weight_transfer.sparse_nccl_engine import SparseWeightPatch

parser = argparse.ArgumentParser()
parser.add_argument("model", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
args.output.mkdir(parents=True, exist_ok=True)
patch = args.output / "patch-000000000001.safetensors"
if not patch.exists():
    for checkpoint in sorted(args.model.glob("*.safetensors")):
        with safe_open(checkpoint, framework="pt", device="cpu") as tensors:
            if "model.embed_tokens.weight" not in tensors.keys():
                continue
            tensor = tensors.get_tensor("model.embed_tokens.weight")
            save_sparse_patches([SparseWeightPatch("model.embed_tokens.weight",
                torch.tensor([0]), tensor.reshape(-1)[:1].clone(), tuple(tensor.shape))], args.output, 1)
            break
    else:
        raise RuntimeError("Embedding tensor not found in fixture checkpoint")
