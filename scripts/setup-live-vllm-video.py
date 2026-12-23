"""Prepare the pinned public Wan 2.1 1.3B Diffusers video model."""
import hashlib
import json
import pathlib
import subprocess
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
TARGET = ROOT / ".tools/live-backends/models/transformers/wan21-t2v-1.3b"
REPO = "Wan-AI/Wan2.1-T2V-1.3B-Diffusers"
REVISION = "0fad780a534b6463e45facd96134c9f345acfa5b"
WEIGHTS = {
    "text_encoder/model-00001-of-00005.safetensors": "c0ef3a140898e228a3520c9adec60743d2e8e5b3d229651bb37f1a3921919f99",
    "text_encoder/model-00002-of-00005.safetensors": "481c7b2b39771c44df6dd8d13ee12ed072d731b4a650bd092885d4d52db229ad",
    "text_encoder/model-00003-of-00005.safetensors": "f93148bcc04052a169e1e49bfcf6125df6cf9bf243cb9c627da75266cf8e35c3",
    "text_encoder/model-00004-of-00005.safetensors": "a451792c739c05bca4606190cc2dd16731411bac03b4cf6aacc5767321f857c9",
    "text_encoder/model-00005-of-00005.safetensors": "7e76e18d224531b8197a46231cb53daf7f2f6ca707130252becf933026ac4eea",
    "transformer/diffusion_pytorch_model-00001-of-00002.safetensors": "6d011927dbd2cc8afe53d57abab04a8fd86f615d83324770d985fb058ece3a24",
    "transformer/diffusion_pytorch_model-00002-of-00002.safetensors": "b92ec2309b1f239af6f746431815a881afcc938abb26a4f08d9a2fd6c892f872",
    "vae/diffusion_pytorch_model.safetensors": "d6e524b3fffede1787a74e81b30976dce5400c4439ba64222168e607ed19e793",
    "tokenizer/spiece.model": "e3909a67b780650b35cf529ac782ad2b6b26e6d1f849d3fbb6a872905f452458",
    "tokenizer/tokenizer.json": "20a46ac256746594ed7e1e3ef733b83fbc5a6f0922aa7480eda961743de080ef",
}
CONFIGS = ("model_index.json", "scheduler/scheduler_config.json", "text_encoder/config.json",
           "text_encoder/model.safetensors.index.json", "tokenizer/special_tokens_map.json",
           "tokenizer/tokenizer_config.json", "transformer/config.json",
           "transformer/diffusion_pytorch_model.safetensors.index.json", "vae/config.json")


def main():
    for name in (*CONFIGS, *WEIGHTS):
        target = TARGET / name
        target.parent.mkdir(parents=True, exist_ok=True)
        url = f"https://huggingface.co/{REPO}/resolve/{REVISION}/{name}"
        if not target.exists():
            if name in WEIGHTS:
                subprocess.run([sys.executable, str(ROOT / "scripts/download-ranged.py"),
                                url, str(target), WEIGHTS[name]], check=True)
            else:
                with urllib.request.urlopen(url, timeout=60) as response:
                    data = response.read()
                json.loads(data)
                target.write_bytes(data)
        if name in WEIGHTS:
            with target.open("rb") as source:
                if hashlib.file_digest(source, "sha256").hexdigest() != WEIGHTS[name]:
                    raise RuntimeError("Model checksum mismatch")
    print("Wan video model verified")


if __name__ == "__main__":
    main()
