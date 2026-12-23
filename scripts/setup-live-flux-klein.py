"""Prepare the Apache-2.0 FLUX.2 Klein 4B Diffusers checkpoint."""
import hashlib
import json
import pathlib
import subprocess
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
TARGET = ROOT / ".tools/live-backends/models/transformers/flux-klein-4b"
REVISION = "e7b7dc27f91deacad38e78976d1f2b499d76a294"
WEIGHTS = {
    "transformer/diffusion_pytorch_model.safetensors": "9f29f9edcfdae452a653ffb51a534ca4decd389952c225724ff3b94042612a6e",
    "text_encoder/model-00001-of-00002.safetensors": "8c0506e7f4936fa7e26183a4fd8da4e2bdbc5990ba64ae441f965d51228f36ea",
    "text_encoder/model-00002-of-00002.safetensors": "82f2bd839378541b0557bfabaf37c7d3d637071fdcb73302dedd7cf61162ce07",
    "vae/diffusion_pytorch_model.safetensors": "ca70d2202afe6415bdbcb8793ba8cd99fd159cfe6192381504d6c4d3036e0f04",
    "tokenizer/tokenizer.json": "aeb13307a71acd8fe81861d94ad54ab689df773318809eed3cbe794b4492dae4",
}
CONFIGS = ("model_index.json", "scheduler/scheduler_config.json", "text_encoder/config.json",
           "text_encoder/generation_config.json", "text_encoder/model.safetensors.index.json",
           "tokenizer/added_tokens.json", "tokenizer/chat_template.jinja", "tokenizer/merges.txt",
           "tokenizer/special_tokens_map.json", "tokenizer/tokenizer_config.json",
           "tokenizer/vocab.json", "transformer/config.json", "vae/config.json")


def main():
    for name in (*CONFIGS, *WEIGHTS):
        target = TARGET / name
        target.parent.mkdir(parents=True, exist_ok=True)
        url = f"https://huggingface.co/black-forest-labs/FLUX.2-klein-4B/resolve/{REVISION}/{name}"
        if not target.exists():
            if name in WEIGHTS:
                subprocess.run([sys.executable, str(ROOT / "scripts/download-ranged.py"),
                                url, str(target), WEIGHTS[name]], check=True)
            else:
                with urllib.request.urlopen(url, timeout=60) as response:
                    target.write_bytes(response.read())
        if name in WEIGHTS:
            with target.open("rb") as source:
                if hashlib.file_digest(source, "sha256").hexdigest() != WEIGHTS[name]:
                    raise RuntimeError("FLUX artifact checksum mismatch")
    print("FLUX.2 Klein checkpoint verified")


if __name__ == "__main__":
    main()
