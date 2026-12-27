#!/usr/bin/env bash
set -euo pipefail
root=${1:?project root required}
exec /opt/hermit-omni/venv/bin/python "$root/scripts/prepare-live-models.py" --verify-group vllm-video
