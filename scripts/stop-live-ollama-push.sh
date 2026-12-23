#!/usr/bin/env bash
set -euo pipefail
root=${1:?project root required}
registry_port=${2:?registry port required}
ollama_port=${3:?ollama port required}
[[ $registry_port =~ ^[0-9]+$ && $ollama_port =~ ^[0-9]+$ ]] || exit 1
for proc in /proc/[0-9]*; do
    [[ -r "$proc/cmdline" && -r "$proc/environ" ]] || continue
    command=$(tr '\0' ' ' < "$proc/cmdline" 2>/dev/null) || continue
    if [[ $command == "/opt/hermit-live-profiles/oci-registry/registry serve $root/.tools/live-backends/oci-registry/config-$registry_port.yml " ]]; then
        kill "${proc##*/}" 2>/dev/null || true
    elif [[ $command == "$root/.tools/live-backends/ollama-linux-v0.40.24/bin/ollama serve " ]] &&
         tr '\0' '\n' < "$proc/environ" 2>/dev/null | grep -Fxq "OLLAMA_HOST=127.0.0.1:$ollama_port"; then
        kill "${proc##*/}" 2>/dev/null || true
    fi
done
