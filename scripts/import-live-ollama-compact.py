"""Import a pinned public Qwen3 model into the isolated Ollama store."""
import hashlib
import json
import pathlib
import subprocess
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
STORE = ROOT / ".tools/live-backends/models/ollama"
BASE = "https://registry.ollama.ai/v2/library/qwen3"
MODEL_HASH = "3e4cb14174460404e7a233e531675303b2fbf7749c02f91864fe311ab6344e4f"


def main():
    request = urllib.request.Request(BASE + "/manifests/4b", headers={
        "Accept": "application/vnd.docker.distribution.manifest.v2+json"})
    with urllib.request.urlopen(request, timeout=60) as response:
        raw = response.read()
    manifest = json.loads(raw)
    models = [layer for layer in manifest["layers"] if layer["mediaType"].endswith(".model")]
    if len(models) != 1 or models[0]["digest"] != "sha256:" + MODEL_HASH:
        raise RuntimeError("Public model revision changed")
    blobs = STORE / "blobs"
    blobs.mkdir(parents=True, exist_ok=True)
    for layer in [manifest["config"], *manifest["layers"]]:
        digest = layer["digest"]
        if not digest.startswith("sha256:") or len(digest) != 71:
            raise ValueError("Invalid digest")
        target = blobs / digest.replace(":", "-")
        if not target.exists():
            url = f"{BASE}/blobs/{digest}"
            if layer["size"] > 16 * 1024 * 1024:
                subprocess.run([sys.executable, str(ROOT / "scripts/download-ranged.py"),
                                url, str(target), digest[7:]], check=True)
            else:
                with urllib.request.urlopen(url, timeout=60) as response:
                    data = response.read()
                if hashlib.sha256(data).hexdigest() != digest[7:]:
                    raise RuntimeError("Blob checksum mismatch")
                target.write_bytes(data)
        with target.open("rb") as source:
            if hashlib.file_digest(source, "sha256").hexdigest() != digest[7:]:
                raise RuntimeError("Blob checksum mismatch")
    target = STORE / "manifests/registry.ollama.ai/library/qwen3/4b"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(raw)


if __name__ == "__main__":
    main()
