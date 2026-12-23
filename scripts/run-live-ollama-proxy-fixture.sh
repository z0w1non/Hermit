#!/usr/bin/env bash
set -euo pipefail
port=${1:?port required}
fixture_port=${2:?fixture port required}
root=${3:?project root required}
work=/opt/hermit-live-ollama-pprof
home="$work/proxy-home"
mkdir -p "$home/.ollama"
if [[ ! -f "$home/.ollama/id_ed25519" ]]; then
  umask 077
  openssl genpkey -algorithm ED25519 -out "$home/.ollama/id_ed25519"
fi
python3 "$root/scripts/fixtures/ollama-cloud-proxy.py" "$fixture_port" &
fixture_pid=$!
server_pid=
cleanup() {
  if [[ -n $server_pid ]]; then kill "$server_pid" 2>/dev/null || true; fi
  kill "$fixture_pid" 2>/dev/null || true
}
trap cleanup EXIT
trap 'exit 0' TERM INT
printf '%s\n' "$$" > "/tmp/hermit-ollama-$port.pid"
export HOME="$home" OLLAMA_HOST="127.0.0.1:$port" OLLAMA_MODELS="$work/proxy-models"
export OLLAMA_CLOUD_BASE_URL="http://127.0.0.1:$fixture_port" OLLAMA_NO_CLOUD=0 OLLAMA_NO_PRUNE=1
binary="$work/ollama-pprof"
if [[ ${4:-} == account ]]; then
  export HERMIT_LIVE_ACCOUNT_URL="http://127.0.0.1:$fixture_port"
  export OLLAMA_AUTH=1
  binary="$work/ollama-account-fixture"
fi
"$binary" serve &
server_pid=$!
wait "$server_pid"
