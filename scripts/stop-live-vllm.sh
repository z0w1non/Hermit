#!/usr/bin/env bash
set -euo pipefail
pidfile=${1:?pid file required}
[[ $pidfile =~ ^/tmp/hermit-vllm-[0-9]+\.pid$ ]] || exit 1
if [[ -f $pidfile ]]; then
    read -r pid < "$pidfile"
    [[ $pid =~ ^[0-9]+$ ]] || exit 1
    if [[ -r /proc/$pid/cmdline ]] && tr '\0' ' ' < "/proc/$pid/cmdline" | grep -q 'vllm'; then
        kill "$pid" 2>/dev/null || true
    fi
    rm -f -- "$pidfile"
fi
