#!/usr/bin/env bash
set -euo pipefail
source=/opt/hermit-live-profiles/omni-035-rc1
target=/opt/hermit-live-profiles/omni-035-opus
mkdir -p "$target"
cp -a "$source/vllm_omni" "$target/"
python3 - "$target/vllm_omni/entrypoints/openai/audio_utils_mixin.py" <<'PY'
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
source = path.read_text()
anchor = '        supported_formats = {'
if source.count(anchor) != 1:
    raise RuntimeError("Unexpected upstream audio implementation")
source = source.replace(anchor, '''        if response_format == "opus" and sample_rate not in (8000, 12000, 16000, 24000, 48000):
            audio_tensor = self._resample_audio(audio_tensor, sample_rate, 48000)
            sample_rate = 48000

''' + anchor)
path.write_text(source)
PY
