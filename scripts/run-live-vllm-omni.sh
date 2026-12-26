#!/usr/bin/env bash
set -euo pipefail
port=${1:?port required}
model=${2:?model required}
pidfile=${3:?pidfile required}
printf '%s\n' "$$" > "$pidfile"
export VLLM_NO_USAGE_STATS=1 HF_HUB_DISABLE_TELEMETRY=1 HF_HUB_OFFLINE=1 TRANSFORMERS_OFFLINE=1
export SPEAKER_SAMPLES_DIR="/tmp/hermit-live-speakers-$port"
extra=()
if [[ -f $model/model_index.json ]]; then extra+=(--enforce-eager); fi
if [[ ${4:-image} == controls ]]; then extra+=(--enable-sleep-mode); fi
if [[ ${4:-image} == depth || ${4:-image} == depth-outputs ]]; then extra+=(--enforce-eager); fi
if [[ ${4:-image} == video || ${4:-image} == video-trained || ${4:-image} == video-output ]]; then extra+=(--enforce-eager --diffusion-streaming-output); fi
if [[ ${4:-image} == video-trained || ${4:-image} == video-output ]]; then extra+=(--stage-init-timeout 900 --init-timeout 1200); fi
if [[ ${4:-image} == audio ]]; then extra+=(--enforce-eager); fi
if [[ ${4:-image} == segment ]]; then extra+=(--enforce-eager); fi
if [[ ${4:-image} == edit ]]; then extra+=(--enforce-eager --dtype float32 --diffusion-attention-backend TORCH_SDPA); fi
if [[ ${4:-image} == edit-trained ]]; then
    extra+=(--enforce-eager --enable-layerwise-offload --diffusion-attention-backend TORCH_SDPA)
fi
if [[ ${4:-image} == pi0 || ${4:-image} == pi0-native ]]; then extra+=(--deploy-config "$model/deploy.yaml"); fi
if [[ ${4:-image} == pi0-trained ]]; then
    root=$(cd "$(dirname "$0")/.." && pwd)
    export PYTHONPATH=/opt/hermit-live-profiles/omni-035-rc1
    export DIFFUSION_ATTENTION_BACKEND=TORCH_SDPA USE_HUB_KERNELS=NO
    exec /opt/hermit-venv/bin/python -m vllm_omni.entrypoints.cli.main serve "$model" --omni --host 127.0.0.1 --port "$port" \
      --enforce-eager --deploy-config "$root/scripts/fixtures/pi0-trained.yaml" --served-model-name pi0 --stage-init-timeout 600 --init-timeout 900
fi
if [[ ${4:-image} == haru ]]; then
    root=$(cd "$(dirname "$0")/.." && pwd)
    extra+=(--enforce-eager --served-model-name haru-4b --deploy-config "$root/scripts/fixtures/haru-duplex.yaml" --max-model-len 4096 --stage-init-timeout 600 --init-timeout 900)
fi
if [[ ${4:-image} == haru-native ]]; then
    root=$(cd "$(dirname "$0")/.." && pwd)
    export PYTHONPATH=/opt/hermit-live-profiles/omni-035-rc1
    exec /opt/hermit-venv/bin/python -m vllm_omni.entrypoints.cli.main serve "$model" --omni --host 127.0.0.1 --port "$port" \
      --enforce-eager --served-model-name haru-4b --deploy-config "$root/scripts/fixtures/haru-native-duplex.yaml" --max-model-len 4096 --stage-init-timeout 600 --init-timeout 900
fi
if [[ ${4:-image} == video-input || ${4:-image} == video-input-trained ]]; then
    root=$(cd "$(dirname "$0")/.." && pwd)
    config="$root/scripts/fixtures/qwen-omni-thinker.yaml"
    if [[ ${4:-image} == video-input-trained ]]; then config="$root/scripts/fixtures/qwen-omni-thinker-offload.yaml"; fi
    extra+=(--enforce-eager --deploy-config "$config" --stage-init-timeout 600 --init-timeout 900)
fi
if [[ ${4:-image} == run ]]; then export VLLM_OMNI_ENABLE_RUN_ENDPOINT=1; fi
if [[ ${4:-image} == audio-opus-overlay ]]; then
    export PYTHONPATH=/opt/hermit-live-profiles/omni-035-opus:/opt/hermit-live-profiles/omni-035-rc1
    export DIFFUSION_ATTENTION_BACKEND=TORCH_SDPA USE_HUB_KERNELS=NO
    exec /opt/hermit-venv/bin/python -m vllm_omni.entrypoints.cli.main serve "$model" --omni --host 127.0.0.1 --port "$port" --enforce-eager
fi
if [[ ${4:-image} == segment-variants ]]; then
  export PYTHONPATH=/opt/hermit-live-profiles/torchvision-cu130:/opt/hermit-live-profiles/omni-035-rc1
  export DIFFUSION_ATTENTION_BACKEND=TORCH_SDPA USE_HUB_KERNELS=NO
  exec /opt/hermit-venv/bin/python -m vllm_omni.entrypoints.cli.main serve "$model" --omni --host 127.0.0.1 --port "$port" --enforce-eager
fi
if [[ ${4:-image} == segment-tracker ]]; then
    export PYTHONPATH=/opt/hermit-live-profiles/omni-035-sam3-tracker:/opt/hermit-live-profiles/omni-035-rc1
    export DIFFUSION_ATTENTION_BACKEND=TORCH_SDPA USE_HUB_KERNELS=NO
    exec /opt/hermit-venv/bin/python -m vllm_omni.entrypoints.cli.main serve "$model" --omni --host 127.0.0.1 --port "$port" --enforce-eager
fi
if [[ ${4:-image} == bodies-route || ${4:-image} == bodies || ${4:-image} == segment-native || ${4:-image} == audio-native || ${4:-image} == audio-formats || ${4:-image} == pi0-native || ${4:-image} == depth-da3 ]]; then
    export PYTHONPATH=/opt/hermit-live-profiles/omni-035-rc1
    export DIFFUSION_ATTENTION_BACKEND=TORCH_SDPA
    export USE_HUB_KERNELS=NO
    exec /opt/hermit-venv/bin/python -m vllm_omni.entrypoints.cli.main serve "$model" --omni --host 127.0.0.1 --port "$port" --enforce-eager "${extra[@]}"
fi
exec /opt/hermit-omni/venv/bin/vllm serve "$model" --omni --host 127.0.0.1 --port "$port" "${extra[@]}"
