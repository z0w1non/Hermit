#!/usr/bin/env bash
set -euo pipefail
root=${1:?project root required}
source="$root/.tools/live-backends/models/transformers/wan21-t2v-1.3b"
target=/opt/hermit-live-profiles/wan21-t2v-1.3b
[[ -f "$source/model_index.json" ]] || exit 1
mkdir -p "$target"
if [[ ${2:-copy} != verify ]]; then cp -r -- "$source/." "$target/"; fi
/opt/hermit-omni/venv/bin/python - "$root" "$target" <<'PY'
import hashlib
import pathlib
import runpy
import sys

root, target = map(pathlib.Path, sys.argv[1:])
weights = runpy.run_path(str(root / 'scripts/setup-live-vllm-video.py'))['WEIGHTS']
for name, expected in weights.items():
    with (target / name).open('rb') as file:
        if hashlib.file_digest(file, 'sha256').hexdigest() != expected:
            raise RuntimeError('Staged model checksum mismatch')
PY
echo 'WSL model copy complete'
