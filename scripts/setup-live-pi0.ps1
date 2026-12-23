[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$models = Join-Path $root '.tools/live-backends/models/transformers'
$source = Join-Path $models 'qwen2_5_0_5b_instruct'
$target = Join-Path $models 'pi0-random-fixture'
if (!(Test-Path -LiteralPath (Join-Path $source 'tokenizer.json'))) { throw 'Run setup-live-wsl-vllm.ps1 and its model setup first.' }
New-Item -ItemType Directory -Force -Path $target | Out-Null
foreach ($name in @('tokenizer.json', 'tokenizer_config.json', 'vocab.json', 'merges.txt')) {
    Copy-Item -LiteralPath (Join-Path $source $name) -Destination $target -Force
}
# The upstream Pi0 pipeline supports random initialization without model.safetensors.
$config = @{ model_type = 'pi0'; chunk_size = 4; max_action_dim = 8; max_state_dim = 8; num_inference_steps = 2; max_cameras = 1; image_resolution = @(224,224); image_feature_keys = @('observation.images.base') }
$config | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath (Join-Path $target 'config.json') -Encoding utf8NoBOM
@{ _class_name = 'Pi0Pipeline' } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $target 'model_index.json') -Encoding utf8NoBOM
$deploy = @'
pipeline: pi0
async_chunk: false
distributed_executor_backend: mp
dtype: bfloat16
stages:
  - stage_id: 0
    devices: "0"
    max_num_seqs: 1
    enforce_eager: true
    model_class_name: Pi0Pipeline
    model_config:
      paligemma_variant: gemma_2b
      action_expert_variant: gemma_300m
      chunk_size: 4
      max_action_dim: 8
      max_state_dim: 8
      num_inference_steps: 2
      image_resolution: [224, 224]
      tokenizer_max_length: 16
      max_cameras: 1
      image_feature_keys: [observation.images.base]
      policy_server_config:
        image_resolution: [224, 224]
        n_external_cameras: 1
        needs_session_id: false
        action_space: joint_position
        action_horizon: 4
        action_dim: 8
'@
Set-Content -LiteralPath (Join-Path $target 'deploy.yaml') -Value $deploy -Encoding utf8NoBOM
