#!/usr/bin/env bash
set -euo pipefail
port=${1:?port required}
runtime=${2:?runtime required}
printf '%s\n' "$$" > "/tmp/hermit-ollama-$port.pid"
export OLLAMA_HOST="127.0.0.1:$port" OLLAMA_MODELS="$runtime/models/ollama" OLLAMA_NO_CLOUD=1 OLLAMA_NO_PRUNE=1
exec /opt/hermit-live-ollama-pprof/ollama-pprof serve
