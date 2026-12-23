#!/usr/bin/env bash
set -euo pipefail
source=/opt/hermit-live-profiles/omni-035-rc1
target=/opt/hermit-live-profiles/omni-035-sam3-tracker
mkdir -p "$target"
cp -a "$source/vllm_omni" "$target/"
python3 - "$target/vllm_omni/diffusion/models/sam3/sam3_tracker.py" <<'PY'
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
source = path.read_text()
old = 'pointers.append(output["object_pointer"])'
if source.count(old) != 2:
    raise RuntimeError("Unexpected upstream tracker implementation")
source = source.replace(old, 'pointers.append(output["object_pointer"].reshape(batch_size, self.hidden_dim))')
path.write_text(source)
PY
