#!/usr/bin/env bash
set -euo pipefail
port=${1:?port required}
[[ $port =~ ^[0-9]+$ ]] || exit 1
file="/tmp/hermit-ollama-$port.pid"
if [[ -f $file ]]; then
  read -r pid < "$file"
  if [[ $pid =~ ^[0-9]+$ ]] && [[ -r /proc/$pid/cmdline ]] && tr '\0' ' ' < "/proc/$pid/cmdline" | grep -q 'run-live-ollama-proxy-fixture.sh'; then
    kill "$pid" 2>/dev/null || true
  fi
  rm -f -- "$file"
fi
