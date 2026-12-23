"""Import the pinned public Ollama audio manifest using verified local GGUF blobs."""
import hashlib
import json
import pathlib
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent / ".tools/live-backends"
STORE = ROOT / "models/ollama"
BASE = "https://registry.ollama.ai/v2/library/lfm3-audio"
TAG = "2b-q4_K_M"
EXPECTED = {
    "sha256:9a773289bd321ed879cd3a76545f6aca506e403851a45fb315420aee45625be2",
    "sha256:c20fced222c6b7e7bcd32eb0480fad5108f9ea26cadca4f106fac37747868ed9",
}


def main():
    request = urllib.request.Request(f"{BASE}/manifests/{TAG}",
        headers={"Accept": "application/vnd.docker.distribution.manifest.v2+json"})
    with urllib.request.urlopen(request, timeout=60) as response:
        raw = response.read()
    manifest = json.loads(raw)
    layers = manifest["layers"]
    actual = {layer["digest"] for layer in layers
              if layer["mediaType"].endswith((".model", ".projector"))}
    if actual != EXPECTED:
        raise RuntimeError("Public model revision changed")
    blobs = STORE / "blobs"
    blobs.mkdir(parents=True, exist_ok=True)
    for layer in [manifest["config"], *layers]:
        digest = layer["digest"]
        if not digest.startswith("sha256:") or len(digest) != 71:
            raise ValueError("Invalid digest")
        target = blobs / digest.replace(":", "-")
        if not target.exists():
            if layer["size"] > 16 * 1024 * 1024:
                raise RuntimeError("Import the matching local GGUF first")
            with urllib.request.urlopen(f"{BASE}/blobs/{digest}", timeout=60) as response:
                data = response.read()
            if hashlib.sha256(data).hexdigest() != digest[7:]:
                raise RuntimeError("Blob checksum mismatch")
            target.write_bytes(data)
        with target.open("rb") as source:
            if hashlib.file_digest(source, "sha256").hexdigest() != digest[7:]:
                raise RuntimeError("Blob checksum mismatch")
    destination = STORE / "manifests/registry.ollama.ai/library/lfm3-audio" / TAG
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(raw)
    print("Ollama audio model ready.")


if __name__ == "__main__":
    main()
