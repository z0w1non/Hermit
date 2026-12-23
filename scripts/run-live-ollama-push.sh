#!/usr/bin/env bash
set -euo pipefail
port=${1:?port required}
root=${2:?root required}
registry_port=${3:?registry port required}
store=/opt/hermit-live-profiles/ollama-push
source="$root/.tools/live-backends/ollama-models"
mkdir -p "$store/blobs" "$store/manifests/registry.ollama.ai/library/smollm2"
manifest="$source/manifests/registry.ollama.ai/library/smollm2/135m"
cp "$manifest" "$store/manifests/registry.ollama.ai/library/smollm2/135m"
mkdir -p "$store/manifests/127.0.0.1:$registry_port/library/hermit-live"
cp "$manifest" "$store/manifests/127.0.0.1:$registry_port/library/hermit-live/latest"
while read -r digest; do
    [[ $digest =~ ^sha256:[a-f0-9]{64}$ ]] || exit 1
    blob=${digest/:/-}
    [[ -f "$store/blobs/$blob" ]] || cp "$source/blobs/$blob" "$store/blobs/$blob"
done < <(/opt/hermit-venv/bin/python -c 'import json,sys; m=json.load(open(sys.argv[1])); print("\n".join(x["digest"] for x in [m["config"],*m["layers"]]))' "$manifest")
export OLLAMA_HOST="127.0.0.1:$port" OLLAMA_MODELS="$store" OLLAMA_NO_CLOUD=1 OLLAMA_NO_PRUNE=1
export SSL_CERT_FILE=/opt/hermit-live-profiles/oci-registry/localhost.crt
printf '%s\n' "$$" > "/tmp/hermit-ollama-$port.pid"
exec "$root/.tools/live-backends/ollama-linux-v0.40.24/bin/ollama" serve
