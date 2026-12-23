#!/usr/bin/env bash
set -euo pipefail
# Run inside the dedicated project-local WSL distribution.
base=/opt/hermit-omni
mkdir -p "$base"
python3 -m venv "$base/bootstrap"
"$base/bootstrap/bin/python" -m pip install 'uv==0.9.18'
uv="$base/bootstrap/bin/uv"
"$uv" venv --python /usr/bin/python3 --seed "$base/venv"
export VIRTUAL_ENV="$base/venv"
"$uv" pip install 'vllm==0.34.0' --torch-backend=cu130
"$uv" pip install 'vllm-omni==0.34.0'
"$uv" pip check
