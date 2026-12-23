"""Prepare the licensed LeRobot π0 checkpoint and OpenPI tokenizer locally."""
import hashlib
import json
import pathlib
import subprocess
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
TARGET = ROOT / ".tools/live-backends/models/transformers/pi0-base"
REVISION = "6e245399ad403ccf02b8112b73cfdc2633068f38"
MODEL_SHA = "8229fd9a7c3c2aafc1e223567b61b5fe3e25eef873bb4233928dbee4bd836303"
TOKENIZER_SHA = "8986bb4f423f07f8c7f70d0dbe3526fb2316056c17bae71b1ea975e77a168fc6"


def verify(path, expected):
    if not path.is_file():
        return False
    with path.open("rb") as source:
        if hashlib.file_digest(source, "sha256").hexdigest() != expected:
            raise RuntimeError("Existing artifact checksum mismatch")
    return True


def main():
    TARGET.mkdir(parents=True, exist_ok=True)
    base = f"https://huggingface.co/lerobot/pi0_base/resolve/{REVISION}"
    weights = TARGET / "model.safetensors"
    if not verify(weights, MODEL_SHA):
        subprocess.run([sys.executable, str(ROOT / "scripts/download-ranged.py"),
                        f"{base}/model.safetensors", str(weights), MODEL_SHA], check=True)
    for name in ("config.json", "policy_preprocessor.json", "policy_postprocessor.json"):
        target = TARGET / name
        if not target.exists():
            with urllib.request.urlopen(f"{base}/{name}", timeout=60) as response:
                data = response.read()
            json.loads(data)
            target.write_bytes(data)
    tokenizer = TARGET / "tokenizer.model"
    if not verify(tokenizer, TOKENIZER_SHA):
        with urllib.request.urlopen("https://storage.googleapis.com/big_vision/paligemma_tokenizer.model", timeout=60) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != TOKENIZER_SHA:
            raise RuntimeError("Tokenizer checksum mismatch")
        tokenizer.write_bytes(data)
    print("Checkpoint verified; convert the tokenizer in the vLLM environment before testing.")


if __name__ == "__main__":
    main()
