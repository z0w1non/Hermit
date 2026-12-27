#!/usr/bin/env bash
set -euo pipefail
port=${1:?port required}
model=${2:?model directory required}
pidfile=${3:?pid file required}
if [[ ${4:-False} == True ]]; then export VLLM_SERVER_DEV_MODE=1; fi
if [[ ${6:-generation} == responses ]]; then export VLLM_ENABLE_RESPONSES_API_STORE=1; fi
if [[ ${6:-generation} == pause-lifecycle ]]; then export VLLM_SERVER_DEV_MODE=1; fi
extra=()
if [[ ${11:-False} == True ]]; then extra+=(--enable-auto-tool-choice --tool-call-parser hermes); fi
if [[ ${5:-False} == True ]]; then extra+=(--enable-scale-out); fi
if [[ ${6:-generation} == controls || ${6:-generation} == adapters || ${6:-generation} == sleep-lifecycle ]]; then
    export VLLM_SERVER_DEV_MODE=1 VLLM_ALLOW_RUNTIME_LORA_UPDATING=True
    extra+=(--enable-sleep-mode --enable-lora)
fi
if [[ ${6:-generation} == controls ]]; then
    extra+=(--profiler-config '{"profiler":"torch","torch_profiler_dir":"/opt/hermit-live-profiles","torch_profiler_with_stack":false}')
fi
max_model_len=2048
if [[ ${6:-generation} == weight-checker || ${6:-generation} == weight-checker-reset ]]; then export VLLM_SERVER_DEV_MODE=1; fi
if [[ ${6:-generation} == embedding || ${6:-generation} == rerank ]]; then
    extra+=(--runner pooling)
    max_model_len=512
fi
if [[ ${6:-generation} == whisper ]]; then max_model_len=448; fi
if [[ ${6:-generation} == realtime ]]; then
    extra+=(--hf-overrides '{"architectures":["Qwen3ASRRealtimeGeneration"]}')
fi
if [[ ${6:-generation} == derender || ${6:-generation} == cohere || ${6:-generation} == abort ]]; then extra+=(--enable-scale-out); fi
if [[ ${6:-generation} == abort-legacy ]]; then extra+=(--tokens-only); fi
if [[ ${6:-generation} == cohere ]]; then export VLLM_ENABLE_COHERE_API=1; fi
if [[ ${6:-generation} == decisions ]]; then extra+=(--logprobs-mode raw_logprobs); fi
if [[ ${6:-generation} == checkpoint ]]; then extra+=(--enable-sleep-mode); fi
if [[ ${6:-generation} == fault ]]; then
    export PYTHONPATH="/opt/hermit-live-profiles/nixl${PYTHONPATH:+:$PYTHONPATH}"
    export NCCL_MULTI_RANK_GPU_ENABLE=1
    backend=${9:-nixl_ep}
    if [[ $backend == mooncake_ep ]]; then export PYTHONPATH="/opt/hermit-live-profiles/mooncake:$PYTHONPATH"; fi
    extra+=(--enable-fault-tolerance --enable-expert-parallel --all2all-backend "$backend" --data-parallel-size 2 --data-parallel-rank "${7:-0}" --data-parallel-address 127.0.0.1 --data-parallel-rpc-port "${8:-29500}")
fi
if [[ ${6:-generation} == weight-control ]]; then
    export VLLM_SERVER_DEV_MODE=1
    extra+=(--weight-transfer-config '{"backend":"sparse_disk"}')
    root=$(cd "$(dirname "$0")/.." && pwd)
    /opt/hermit-venv/bin/python "$root/scripts/create-live-vllm-patch.py" "$model" "$root/.tools/live-backends/fixtures/vllm-patches" >/dev/null
fi
if [[ ${6:-generation} == draft-control ]]; then
    export VLLM_SERVER_DEV_MODE=1
    extra+=(--weight-transfer-config '{"backend":"ipc"}' --speculative-config "{\"method\":\"draft_model\",\"model\":\"$model\",\"num_speculative_tokens\":1}")
fi
if [[ ${6:-generation} == plugin ]]; then
    root=$(cd "$(dirname "$0")/.." && pwd)
    export PYTHONPATH="$root/scripts/fixtures/vllm-plugin${PYTHONPATH:+:$PYTHONPATH}" VLLM_PLUGINS=hermit-live
fi
printf '%s\n' "$$" > "$pidfile"
export VLLM_NO_USAGE_STATS=1 HF_HUB_OFFLINE=1 TRANSFORMERS_OFFLINE=1
# This venv has no conda. vLLM 0.35 calls CONDA_EXE even when conda is absent.
export CONDA_EXE=/bin/false
memory=0.75
if [[ ${6:-generation} == fault ]]; then memory=0.35; fi
memory=${10:-$memory}
exec /opt/hermit-venv/bin/vllm serve "$model" --host 127.0.0.1 --port "$port" --served-model-name hermit-live --max-model-len "$max_model_len" --gpu-memory-utilization "$memory" --enforce-eager --enable-tokenizer-info-endpoint "${extra[@]}"
