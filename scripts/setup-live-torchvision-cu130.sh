#!/usr/bin/env bash
set -euo pipefail

target=/opt/hermit-live-profiles/torchvision-cu130
python=/opt/hermit-venv/bin/python
if [[ ! -d "$target/torchvision-0.29.0+cu130.dist-info" ]]; then
  "$python" -m pip install --no-deps --target "$target" \
    --index-url https://download.pytorch.org/whl/cu130 'torchvision==0.29.0'
fi
PYTHONPATH="$target" "$python" - <<'PY'
import torch
import torchvision
from torchvision.ops import roi_align

if torchvision.__version__ != "0.29.0+cu130":
    raise RuntimeError("Unexpected TorchVision version")
x = torch.randn(1, 4, 16, 16, device="cuda")
boxes = torch.tensor([[0, 1, 1, 12, 12]], dtype=torch.float32, device="cuda")
if tuple(roi_align(x, boxes, (2, 2)).shape) != (1, 4, 2, 2):
    raise RuntimeError("Unexpected CUDA ROI shape")
PY
