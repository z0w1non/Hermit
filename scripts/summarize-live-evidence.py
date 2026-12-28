"""Build a reviewable snapshot from local live probes without copying responses."""
import argparse
import json
import pathlib
import re
from live_evidence_groups import dll_group, inventory_get_path, matches_case_fingerprint, matches_inventory_path, pending_optional_timeout, process_control_evidence_kind, resolve_case_indices, superseded_result
from ollama_dll_fixture_cases import ACCOUNT_CASES, PROXY_CASES, LOCAL_CLOUD_CASES, LOCAL_WEB_CASES, fixture_definition

VERSIONS = {
    "llama-cpp-storage": "b13735 / isolated UI settings file",
    "llama-cpp-task-output": "b13735 / isolated background task",
    "llama-cpp-stream-session": "b13735 / isolated resumable completion",
    "comfyui-dll-comfy-chat": "dd235f0d / built-in chat extension",
    "comfyui-agent-dll-auth": "dd235f0d / local agent, unauthorized through DLL",
    "koboldcpp-dll-batch-alternate": "1937682a / SD WebUI batch endpoint with KoboldCpp DLL client",
    "koboldcpp-dll-native-routes": "1.127 / native API transport",
    "koboldcpp-dll-responses-alias": "1.127 / Responses alias",
    "koboldcpp-dll-batch-unavailable": "1.127 / batch route unavailable",
    "vllm-dll-fault-router": "0.35.0 / isolated engine fixture",
    "ollama-dll-account-local": "0.40.24 / signed out",
    "ollama-dll-account-fixture": "0.40.24 / isolated account URL overlay and upstream fixture",
    "koboldcpp-dll-mcp-real": "1.127 / MCP server-everything 1.0.0",
    "koboldcpp-dll-shutdown": "1.127 / isolated server",
    "koboldcpp-dll-native-stream": "1.127",
    "vllm-omni-duplex-dll": "0.34.0 / Haru 4B duplex configuration",
    "vllm-omni-haru-native-dll": "0.35.0rc1 / trained Haru-4B, unmodified runner",
    "vllm-omni-haru-natural-dll": "0.35.0rc1 / trained Haru-4B, unmodified runner, natural completion",
    "vllm-dll-draft-control": "0.35.0 / speculative draft model",
    "stable-diffusion-webui-dll-interrogate": "1937682a / CLIP",
    "stable-diffusion-webui-dll-gradio-status": "1937682a / Gradio",
    "gradio-modern-dll": "Gradio 5.49.1",
    "koboldcpp-dll-audio-aliases": "1.127",
    "koboldcpp-dll-music": "1.127 / ACE Step",
    "koboldcpp-dll-music-transcribe": "1.127 / music transcription",
    "koboldcpp-dll-vision": "1.127 / vision model",
    "koboldcpp-dll-admin-options": "1.127 / isolated admin server",
    "koboldcpp-dll-web": "1.127",
    "stable-diffusion-webui-dll-gradio-stream": "1937682a / extension fixture",
    "stable-diffusion-webui-dll-gradio-legacy": "1937682a / Gradio",
    "vllm-omni-controls-dll": "0.34.0 / SDXL sleep-enabled",
    "vllm-omni-run-dll": "0.34.0 / SDXL independent stage",
    "vllm-omni-pi0-trained-dll": "0.35.0rc1 / trained pi0",
    "vllm-omni-video-input-dll": "0.34.0 / Qwen2.5 Omni 3B",
    "vllm-omni-video-output-dll": "0.34.0 / trained Wan 2.1 T2V 1.3B",
    "koboldcpp-dll-metadata": "1.127",
    "stable-diffusion-webui-dll-sd-png-info": "1937682a",
    "stable-diffusion-webui-dll-sd-training": "1937682a / isolated one-step training",
    "stable-diffusion-webui-dll-sd-stop": "1937682a / isolated server stop",
    "stable-diffusion-webui-dll-sd-kill": "1937682a / isolated server kill",
    "stable-diffusion-webui-dll-sd-restart": "1937682a / isolated server restart",
    "vllm-dll-classify": "0.35.0 / MiniLM classification",
    "ollama-dll-openai-embedding": "0.40.24",
    "vllm-omni-audio-dll": "0.34.0 / untrained Stable Audio fixture",
    "vllm-omni-audio-dll-formats": "0.35.0rc1 / untrained Stable Audio format checks",
    "vllm-omni-audio-dll-opus": "0.35.0rc1 / untrained Stable Audio, Opus resampling correction",
    "vllm-omni-tts-dll": "0.34.0 / Qwen3 TTS CustomVoice",
    "vllm-omni-voices-dll": "0.34.0 / Qwen3 TTS CustomVoice",
    "vllm-omni-edit-trained-dll": "0.34.0 / trained FLUX.2 Klein 4B",
    "vllm-omni-image-formats-dll": "0.34.0 / SDXL image formats and archive",
    "vllm-omni-video-trained-dll": "0.34.0 / trained Wan 2.1 T2V 1.3B Diffusers",
    "koboldcpp-authenticated-generation": "1.127 / password-protected native generation",
    "stable-diffusion-kobold-batch-client": "1937682a / SD WebUI batch endpoint with KoboldCpp client",
    "vllm-omni-depth-outputs": "0.34.0 / Video Depth Anything Small",
    "vllm-omni-depth-da3": "0.35.0rc1 / Depth Anything 3 Small",
    "vllm-omni-segment-variants": "0.35.0rc1 / untrained SAM3 with CUDA TorchVision",
    "vllm-omni-segment-video-single": "0.35.0rc1 / untrained SAM3 and one-frame video",
    "ollama-catalog": "0.40.24",
    "ollama-dll-catalog": "0.40.24",
    "lm-studio-catalog": "llmster 0.1.6-1",
    "lm-studio-dll-catalog": "llmster 0.1.6-1",
    "lm-studio-dll-responses": "llmster 0.1.6-1",
    "lm-studio-dll-decisions": "llmster 0.1.6-1",
    "text-generation-webui-catalog": "4.9",
    "text-generation-webui-dll-core": "4.9",
    "llama-cpp-catalog": "b13603",
    "llama-cpp-dll-core": "b13603",
    "vllm-omni-image-formats": "0.34.0 / SDXL image formats and archive",
    "vllm-omni-audio-opus-overlay": "0.35.0rc1 / untrained Stable Audio, Opus resampling correction",
    "vllm-omni-audio-formats": "0.35.0rc1 / untrained Stable Audio format checks",
    "vllm-omni-segment-tracker": "0.35.0rc1 / untrained SAM3 with tracker shape correction",
    "vllm-pause-lifecycle": "0.35.0 / pause and resume state",
    "vllm-sleep-lifecycle": "0.35.0 / sleep, cache release and wake",
    "vllm-dll-pause-lifecycle": "0.35.0 / DLL pause and resume state",
    "vllm-dll-sleep-lifecycle": "0.35.0 / DLL sleep, cache release and wake",
    "vllm-weight-checker-reset": "0.35.0 / disposable model reset",
    "vllm-weight-checker": "0.35.0 / checksum and comparison",
    "llama-cpp-session-offset": "b13603 / byte-offset replay",
    "llama-cpp-sidecar": "b13603 / multimodal sidecar deletion",
    "llama-cpp-download-interrupt": "b13603 / paused and resumed download",
    "llama-cpp-download-events": "b13603 / model download events",
    "llama-cpp-router-lifecycle": "b13603 / model lifecycle events",
    "llama-cpp-proxy-disabled": "b13603 / proxy disabled",
    "llama-cpp-proxy-public": "b13603 / public URL proxy protection",
    "koboldcpp-batch-unavailable-v1.127.1": "1.127.1 / batch route unavailable",
    "koboldcpp-utilities-v1.127.1": "1.127.1 / utilities",
    "vllm-responses-json": "0.35.0",
    "vllm-omni-pi0-native": "0.35.0rc1 / untrained pi0 fixture",
    "vllm-omni-audio-native": "0.35.0rc1 / untrained Stable Audio fixture",
    "vllm-omni-segment-native": "0.35.0rc1 / untrained SAM3 fixture",
    "vllm-omni-edit-trained": "0.34.0 / trained FLUX.2 Klein 4B",
    "vllm-omni-haru-native": "0.35.0rc1 / trained Haru-4B, unmodified runner",
    "koboldcpp-mcp-real": "1.127 / MCP server-everything 1.0.0",
    "style-bert-native-transport": "66de777e / native status and g2p",
    "style-bert-extension": "66de777e / isolated FastAPI extension",
    "text-generation-webui-token-count": "4.9 / token count and completion",
    "vllm-omni-video-input-trained": "0.34.0 / trained Qwen2.5-Omni-3B, explicit KV cache budget",
    "vllm-omni-video-trained": "0.34.0 / trained Wan 2.1 T2V 1.3B Diffusers",
    "vllm-omni-pi0-trained": "0.35.0rc1 / trained LeRobot pi0_base",
    "vllm-fault-router-fixture": "0.35.0 / actual HTTP router with isolated engine fixture",
    "koboldcpp-batch-unavailable": "1.127 / dedicated batch request, route unavailable",
    "ollama-hosted-fixture": "HTTPS loopback / temporary current-user trust anchor and synthetic credential",
    "ollama-hosted-dll-fixture": "HTTPS loopback / existing trusted certificate",
    "ollama-local-web-dll-fixture": "Ollama local experimental web routes / isolated HTTP fixture",
    "ollama-local-cloud-dll-fixture": "Ollama local cloud proxy / isolated HTTP fixture",
    "ollama-dll-proxy": "0.40.24 / real local proxy with isolated upstream fixture",
    "comfyui-dll-bundle": "dd235f0d / real local route with isolated builder fixture",
    "comfyui-dll-deploy": "dd235f0d",
    "ollama-account-fixture": "0.40.24 / isolated account URL overlay and upstream fixture",
    "comfyui-bundle-fixture": "dd235f0d / real local route with isolated builder fixture",
    "ollama-proxy-fixture": "0.40.24 / real local proxy with isolated upstream fixture",
    "ollama-pprof-source": "0.40.24 / source build with net/http/pprof import",
    "ollama-dll-pprof": "source build / Linux",
    "comfyui-local-subscribe": "dd235f0d / local workflow, unauthorized",
    "ollama-hosted-auth": "hosted API / invalid synthetic credential",
    "ollama-hosted-dll-auth": "hosted API / invalid synthetic credential through DLL",
    "ollama-pprof": "0.40.14 / Windows release",
    "text-generation-webui-dll-models": "4.9", "koboldcpp-dll-models": "1.127",
    "lm-studio-dll-models": "llmster 0.1.6-1", "llama-cpp-dll-models": "b13603",
    "vllm-dll-models": "0.35.0", "ollama-dll-models": "0.32.6",
    "comfyui-dll-models": "dd235f0d", "stable-diffusion-webui-dll-models": "1937682a",
    "text-generation-webui-dll-chat": "4.9", "koboldcpp-dll-chat": "1.127",
    "lm-studio-dll-chat": "llmster 0.1.6-1", "llama-cpp-dll-chat": "b13603",
    "vllm-dll-chat": "0.35.0", "ollama-dll-chat": "0.32.6",
    "vllm-fault-disabled": "0.35.0 / fault tolerance disabled",
    "vllm-responses": "0.35.0 / Responses store enabled",
    "vllm-dll-responses": "0.35.0 / DLL Responses",
    "style-bert-dll-synthesis": "66de777e / DLL POST synthesis",
    "koboldcpp-model-aliases": "1.127 / model aliases",
    "stable-diffusion-options-methods": "1937682a / options methods",
    "style-bert-audio-alias": "66de777e / legacy audio path",
    "koboldcpp-audio-aliases": "1.127 / audio alias",
    "koboldcpp-view-aliases": "1.127 / generated image view aliases",
    "koboldcpp-image-aliases": "1.127 / image aliases",
    "vllm-score-alias": "0.35.0 / score alias",
    "koboldcpp-aliases": "1.127 / aliases",
    "llama-cpp-aliases": "b13603 / aliases",
    "llama-cpp-rerank-aliases": "b13603 / rerank aliases",
    "vllm-rerank-aliases": "0.35.0 / rerank aliases",
    "llama-cpp-tts-alias": "b13603 / TTS alias",
    "llama-cpp-audio-alias": "b13603 / transcription alias",
    "vllm-omni-bodies-route": "0.35.0rc1 / SDXL non-support response",
    "vllm-omni-bodies": "0.35.0rc1 / SAM 3D Body",
    "ollama-web-offline": "0.40.24 / cloud disabled",
    "ollama-registry-push": "0.40.24 / Distribution 3.1.5",
    "ollama-account-local": "0.40.24 / isolated signed-out server",
    "vllm-omni-haru": "0.34.0 / Haru-4B",
    "vllm-omni-video-input": "0.34.0 / untrained Qwen2.5-Omni thinker fixture",
    "vllm-omni-video-input-trained": "0.34.0 / Qwen2.5-Omni-3B",
    "llama-cpp-metrics": "b13603",
    "vllm-kv-sources": "0.35.0",
    "ollama-linux-profile": "0.40.24 / Linux CPU runtime",
    "vllm-fault": "0.35.0 / fault-tolerance enabled",
    "vllm-omni-pi0": "0.34.0 / random-init Pi0 fixture",
    "vllm-omni-edit": "0.34.0 / untrained Qwen Image Edit fixture",
    "vllm-omni-segment": "0.34.0 / untrained SAM3 fixture",
    "vllm-omni-audio": "0.34.0 / untrained Stable Audio fixture",
    "vllm-omni-video": "0.34.0 / untrained Wan fixture",
    "comfyui-deploy-summary": "dd235f0d",
    "stable-diffusion-extension": "1937682a", "ollama-compact": "0.40.24", "comfyui-agent": "dd235f0d / comfy-agent 0.2.3", "gradio-modern": "Gradio 5.49.1", "vllm-omni-video-list": "0.34.0", "vllm-omni-depth": "0.34.0",
    "ollama-head": "0.40.24", "ollama-audio": "0.40.24", "vllm-omni-run": "0.34.0",
    "koboldcpp-music": "1.127", "koboldcpp-music-transcribe": "1.127",
    "text-generation-webui-images": "4.9",
    "llama-cpp-stream-audio": "b13603", "llama-cpp-tts": "b13603",
    "llama-cpp-vertex": "b13603", "llama-cpp-proxy": "b13603", "llama-cpp-tasks": "b13603", "llama-cpp-audio": "b13603", "vllm-draft-control": "0.35.0", "vllm-plugin": "0.35.0", "stable-diffusion-webui-restart": "1937682a", "koboldcpp-images": "1.127", "koboldcpp-audio": "1.127", "koboldcpp-vision": "1.127",
    "koboldcpp-embedding": "1.127", "koboldcpp-shutdown": "1.127", "koboldcpp-features": "1.127", "stable-diffusion-auth": "1937682a", "stable-diffusion-training": "1937682a", "stable-diffusion-gradio": "1937682a", "comfyui-extension": "dd235f0d", "llama-cpp-download": "b13603", "comfyui-users": "dd235f0d", "comfyui-static": "dd235f0d",
    "koboldcpp-utilities": "1.127 / isolated stdio MCP fixture for tools/list and tools/call",
    "vllm-weight-control": "0.35.0", "vllm-adapters": "0.35.0", "vllm-checkpoint": "0.35.0",
    "ollama-pull": "0.40.24",
    "stable-diffusion-webui-kill": "1937682a",
    "stable-diffusion-webui-interrogate": "1937682a",
    "lm-studio-download": "llmster 0.1.6-1",
    "comfyui": "dd235f0d", "comfyui-assets": "dd235f0d", "koboldcpp": "1.127", "llama-cpp": "b13603",
    "llama-cpp-router": "b13603", "llama-cpp-fim": "b13603", "llama-cpp-router": "b13603", "llama-cpp-embedding": "b13603", "llama-cpp-rerank": "b13603", "llama-cpp-tools": "b13603", "llama-cpp-session": "b13603", "llama-cpp-control": "b13603", "ollama": "0.32.6", "ollama-embedding": "0.32.6", "ollama-current": "0.40.24", "ollama-decision": "0.40.24", "ollama-tools": "0.40.24", "stable-diffusion-webui": "1937682a",
    "vllm-scale-out": "0.35.0", "vllm-omni": "0.34.0",
    "vllm-embedding": "0.35.0", "vllm-rerank": "0.35.0", "vllm-whisper": "0.35.0",
    "vllm-controls": "0.35.0", "vllm-omni-tts": "0.34.0", "vllm-omni-controls": "0.34.0",
    "vllm-realtime": "0.35.0", "vllm-generative-score": "0.35.0", "vllm-derender": "0.35.0",
    "vllm-abort-legacy": "0.35.0 / tokens-only",
    "vllm-cohere": "0.35.0", "vllm-docs-head": "0.35.0", "vllm-docs-content": "0.35.0", "vllm-decisions": "0.35.0", "vllm-abort": "0.35.0", "stable-diffusion-webui-ui": "1937682a", "stable-diffusion-webui-controls": "1937682a", "stable-diffusion-webui-stop": "1937682a",
    "style-bert-vits2": "66de777e", "style-bert-vits2-editor": "66de777e",
    "text-generation-webui": "4.9", "lm-studio": "llmster 0.1.6-1", "vllm": "0.35.0",
}

# These probes deliberately change an upstream dependency or use a substitute.
# Keep that provenance visible even when the Hermit command succeeds.
ENVIRONMENT = {
    "comfyui-agent-dll-auth": "local_server",
    "koboldcpp-dll-batch-alternate": "alternate_backend_server",
    "ollama-hosted-dll-auth": "external_service",
    "vllm-omni-edit-trained-dll": "local_server",
    "vllm-omni-duplex-dll": "server_with_patched_deploy_config",
    "vllm-omni-haru-native-dll": "local_server",
    "vllm-omni-haru-natural-dll": "local_server",
    "gradio-modern-dll": "local_gradio_fixture",
    "vllm-omni-image-formats-dll": "local_server",
    "vllm-omni-video-trained-dll": "local_server",
    "stable-diffusion-kobold-batch-client": "alternate_backend_server",
    "vllm-omni-segment-variants": "server_with_untrained_model",
    "vllm-omni-segment-video-single": "server_with_untrained_model",
    "vllm-omni-audio-opus-overlay": "patched_server_with_untrained_model",
    "vllm-omni-audio-formats": "server_with_untrained_model",
    "vllm-omni-segment-tracker": "patched_server_with_untrained_model",
    "vllm-omni-pi0-native": "server_with_untrained_model",
    "vllm-omni-audio-native": "server_with_untrained_model",
    "vllm-omni-segment-native": "server_with_untrained_model",
    "vllm-omni-edit-trained": "local_server",
    "vllm-omni-haru-native": "local_server",
    "ollama-hosted-fixture": "loopback_fixture",
    "ollama-hosted-dll-fixture": "loopback_fixture",
    "ollama-local-web-dll-fixture": "loopback_fixture",
    "ollama-local-cloud-dll-fixture": "server_with_upstream_fixture",
    "ollama-dll-proxy": "server_with_upstream_fixture",
    "ollama-dll-account-fixture": "patched_server_with_fixture",
    "ollama-dll-proxy": "server_with_upstream_fixture",
    "vllm-dll-fault-router": "router_with_engine_fixture",
    "koboldcpp-dll-mcp-real": "server_with_upstream_fixture",
    "koboldcpp-mcp-real": "server_with_upstream_fixture",
    "vllm-omni-audio-dll": "server_with_untrained_model",
    "comfyui-dll-bundle": "server_with_upstream_fixture",
    "ollama-account-fixture": "patched_server_with_fixture",
    "ollama-proxy-fixture": "server_with_upstream_fixture",
    "ollama-pprof-source": "patched_server",
    "ollama-dll-pprof": "wsl_source",
    "comfyui-bundle-fixture": "server_with_upstream_fixture",
    "vllm-fault-router-fixture": "router_with_engine_fixture",
    "style-bert-extension": "server_with_extension_fixture",
    "vllm-omni-audio": "server_with_untrained_model",
    "vllm-omni-edit": "server_with_untrained_model",
    "vllm-omni-segment": "server_with_untrained_model",
    "vllm-omni-video": "server_with_untrained_model",
    "vllm-omni-pi0": "server_with_untrained_model",
    "vllm-omni-video-input": "server_with_untrained_model",
    "vllm-omni-haru": "patched_server",
    "vllm-omni-bodies-route": "server_without_supported_model",
    "vllm-omni-video-trained": "local_server",
    "vllm-omni-pi0-trained": "local_server",
}


def evidence_classifications(items):
    """Include provenance when comparing the regenerated and published ledger."""
    return {(row["id"], e["kind"], e["status"], e["environment"])
            for row in items for e in row["evidence"]}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("evidence", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--verify-tracked", type=pathlib.Path,
                        help="Compare IDs with dedicated DLL evidence against the tracked ledger")
    args = parser.parse_args()
    rows = {}
    get_paths = {}
    case_files = pathlib.Path(__file__).with_name("live-operation-cases.json")
    groups = json.loads(case_files.read_text(encoding="utf-8-sig"))
    fixture_groups = {
        "comfyui-dll-bundle": "comfyui-users",
        "ollama-dll-account-fixture": "ollama-account-fixture",
        "ollama-dll-proxy": "ollama-proxy-fixture",
        "ollama-local-cloud-dll-fixture": "ollama-proxy-fixture",
    }
    for line in args.inventory.read_text(encoding="utf-8-sig").splitlines():
        match = re.match(r"^\| ([A-Z]+-\d{3}) \|", line)
        if match:
            rows.setdefault(match[1], [])
            route = inventory_get_path(line)
            if route:
                get_paths[match[1]] = route
    for file in sorted(args.evidence.glob("*-operations.json")):
        data = json.loads(file.read_text(encoding="utf-8-sig"))
        group_name = file.name.removesuffix("-operations.json")
        backend = group_name if group_name in VERSIONS else data["backend"]
        if group_name in ("ollama-hosted-auth", "ollama-hosted-dll-auth", "comfyui-bundle-fixture", "vllm-fault-router-fixture"):
            for result in data["results"]:
                if result["id"] not in rows or not result.get("valid"):
                    continue
                if group_name.startswith("ollama-hosted") and (result.get("status") != 401 or result.get("exit") != 1):
                    continue
                kind = "expected_error" if group_name.startswith("ollama-hosted") else "hermit_operation"
                rows[result["id"]].append({"backend": group_name, "version": VERSIONS[group_name],
                    "environment": ENVIRONMENT.get(group_name, "local_server"), "kind": kind, "status": "passed"})
            continue
        fixture_cases = {"ollama-dll-account-fixture": ACCOUNT_CASES, "ollama-dll-proxy": PROXY_CASES,
                         "ollama-local-cloud-dll-fixture": LOCAL_CLOUD_CASES,
                         "ollama-local-web-dll-fixture": LOCAL_WEB_CASES}.get(group_name)
        if fixture_cases is not None:
            for result in data["results"]:
                index = result.get("case_index")
                if (type(index) is not int or not 0 <= index < len(fixture_cases)
                        or result["id"] != fixture_cases[index][0] or not result.get("valid")
                        or result.get("exit") != 0
                        or not matches_case_fingerprint(result, fixture_definition(*fixture_cases[index]))):
                    continue
                identifier = result["id"]
                if identifier in rows:
                    kind = ("dll_transport" if group_name == "ollama-dll-proxy" and identifier in ("OLL-042", "OLL-043")
                            else "dll_operation")
                    rows[identifier].append({"backend": group_name, "version": VERSIONS[group_name],
                        "environment": ENVIRONMENT.get(group_name, "server_with_upstream_fixture"),
                        "kind": kind, "status": "passed", "check": result["check"]})
            continue
        if group_name == "ollama-dll-pprof":
            backend = group_name
        if group_name == "comfyui-dll-deploy-summary":
            for result in data["results"]:
                if result["id"] == "CU-020" and result.get("valid") and result.get("exit") == 0:
                    rows[result["id"]].append({"backend": "comfyui-dll-deploy", "version": VERSIONS["comfyui-dll-deploy"],
                        "environment": "local_server", "kind": "dll_operation", "status": "passed",
                        "check": "dll_comfy_deploy", "path": "/api/deploy/summary", "method": "GET"})
            continue
        if group_name == "comfyui-agent-dll-auth":
            for result in data["results"]:
                if result["id"] in rows and result.get("valid") and result["exit"] == (1 if result["id"] == "CU-049" else 0):
                    rows[result["id"]].append({"backend": group_name, "version": VERSIONS[group_name],
                        "environment": "local_server", "kind": "expected_error", "status": "passed",
                        "check": "http_auth_rejection" if result["id"] == "CU-049" else "websocket_unauthorized"})
            continue
        if group_name == "dll-live-vllm-omni-video-lifecycle":
            backend = "vllm-omni-video"
        if group_name == "dll-live-vllm-omni-edit":
            backend = "vllm-omni-edit"
        if group_name == "vllm-dll-classify":
            backend = group_name
        if group_name in ("vllm-dll-sleep-lifecycle", "vllm-dll-pause-lifecycle"):
            backend = group_name
        if group_name in ("ollama-dll-openai-embedding", "vllm-omni-audio-dll"):
            backend = group_name
        if group_name in ("vllm-omni-tts-dll", "vllm-omni-voices-dll"):
            backend = group_name
        if group_name == "vllm-omni-controls-dll":
            backend = group_name
        if group_name == "vllm-omni-run-dll":
            backend = group_name
        if group_name == "vllm-omni-pi0-trained-dll":
            backend = group_name
        if group_name == "vllm-omni-video-input-dll":
            backend = group_name
        if group_name == "vllm-omni-video-output-dll":
            backend = group_name
        if group_name in ("vllm-omni-duplex-dll", "vllm-omni-haru-native-dll", "vllm-omni-haru-natural-dll"):
            backend = group_name
        if group_name == "stable-diffusion-webui-dll-sd-png-info":
            backend = group_name
        if group_name == "stable-diffusion-webui-dll-sd-training":
            backend = group_name
        if group_name == "stable-diffusion-webui-dll-sd-stop":
            backend = group_name
        if group_name in ("stable-diffusion-webui-dll-sd-kill", "stable-diffusion-webui-dll-sd-restart"):
            backend = group_name
        if group_name == "dll-live-vllm-omni-image-formats":
            backend = "vllm-omni-image-formats-dll"
        if group_name == "vllm-omni-video-trained-dll":
            backend = group_name
        if group_name in ("dll-live-vllm-omni-segment-tracker", "dll-live-vllm-omni-segment-variants", "dll-live-vllm-omni-segment-video-single", "dll-live-vllm-omni-depth-da3", "dll-live-vllm-omni-bodies"):
            backend = group_name.removeprefix("dll-live-")
        case_group = ("dll-live-vllm-omni-video-lifecycle" if group_name == "vllm-omni-video-trained-dll" else
                      "dll-live-vllm-draft-control" if group_name == "vllm-dll-draft-control" else
                      "dll-live-sd-interrogate" if group_name == "stable-diffusion-webui-dll-interrogate" else
                      "dll-live-sd-gradio-status" if group_name == "stable-diffusion-webui-dll-gradio-status" else
                      "dll-live-gradio-modern" if group_name == "gradio-modern-dll" else
                      "dll-live-kobold-music" if group_name == "koboldcpp-dll-music" else
                      "dll-live-kobold-music-transcribe" if group_name == "koboldcpp-dll-music-transcribe" else
                      "dll-live-kobold-vision" if group_name == "koboldcpp-dll-vision" else
                      "dll-live-kobold-admin-options" if group_name == "koboldcpp-dll-admin-options" else
                      "dll-live-kobold-web" if group_name == "koboldcpp-dll-web" else
                      "dll-live-sd-gradio-legacy" if group_name == "stable-diffusion-webui-dll-gradio-legacy" else
                      "dll-live-sd-gradio-stream" if group_name == "stable-diffusion-webui-dll-gradio-stream" else
                      "dll-live-kobold-audio-aliases" if group_name == "koboldcpp-dll-audio-aliases" else
                      "dll-live-vllm-omni-duplex" if group_name == "vllm-omni-duplex-dll" else
                      "dll-live-vllm-omni-controls" if group_name == "vllm-omni-controls-dll" else
                      "dll-live-vllm-omni-run" if group_name == "vllm-omni-run-dll" else
                      "dll-live-vllm-omni-pi0" if group_name == "vllm-omni-pi0-trained-dll" else
                      "dll-live-vllm-omni-video-input" if group_name == "vllm-omni-video-input-dll" else
                      "dll-live-vllm-omni-video-output" if group_name == "vllm-omni-video-output-dll" else
                      "dll-live-vllm-omni-tts" if group_name == "vllm-omni-tts-dll" else
                      "dll-live-vllm-omni-voices" if group_name == "vllm-omni-voices-dll" else
                      "dll-live-ollama-openai-embedding" if group_name == "ollama-dll-openai-embedding" else
                      "dll-live-vllm-omni-audio" if group_name == "vllm-omni-audio-dll" else
                      "dll-live-sd-kill" if group_name == "stable-diffusion-webui-dll-sd-kill" else
                      "dll-live-sd-restart" if group_name == "stable-diffusion-webui-dll-sd-restart" else
                      "dll-live-sd-stop" if group_name == "stable-diffusion-webui-dll-sd-stop" else
                      "dll-live-sd-training" if group_name == "stable-diffusion-webui-dll-sd-training" else
                      "dll-live-sd-png-info" if group_name == "stable-diffusion-webui-dll-sd-png-info" else
                      "dll-live-vllm-classify" if group_name == "vllm-dll-classify" else
                      "dll-live-vllm-omni-edit" if group_name == "vllm-omni-edit-trained-dll" else
                      group_name.removesuffix("-v1.127.1") if group_name.endswith("-v1.127.1") else
                      "dll-live-vllm-omni-video-lifecycle" if group_name == "dll-live-vllm-omni-video-lifecycle" else
                      "vllm-omni-audio" if group_name == "vllm-omni-audio-native" else
                      "vllm-omni-segment" if group_name == "vllm-omni-segment-native" else
                      "vllm-omni-edit" if group_name == "vllm-omni-edit-trained" else
                      "vllm-omni-haru" if group_name == "vllm-omni-haru-native" else
                      "vllm-omni-video" if group_name == "vllm-omni-video-trained" else
                      "dll-live-ollama-catalog" if group_name == "ollama-dll-catalog" else
                      "dll-live-lms-catalog" if group_name == "lm-studio-dll-catalog" else
                      "dll-live-lms-responses" if group_name == "lm-studio-dll-responses" else
                      "dll-live-lms-decisions" if group_name == "lm-studio-dll-decisions" else
                      "dll-live-llama-core" if group_name == "llama-cpp-dll-core" else
                      "dll-live-textgen-core" if group_name == "text-generation-webui-dll-core" else
                      "dll-live-models" if group_name.endswith("-dll-models") else
                      "dll-live-chat" if group_name.endswith("-dll-chat") else group_name)
        case_group = dll_group(group_name, data["backend"], data["results"], groups) or case_group
        if group_name in fixture_groups:
            case_group = fixture_groups[group_name]
        group_list = groups.get(case_group, [])
        indices = resolve_case_indices(group_list, data["results"],
                                       data["backend"] if case_group.startswith("dll-live-") else None)
        for result_index, result in enumerate(data["results"]):
            if not result.get("valid") and superseded_result(args.evidence, group_name, result, groups):
                continue
            if (indices[result_index] is not None
                    and pending_optional_timeout(group_list[indices[result_index]], result)):
                # An incomplete optional probe is not a completed operation result.
                continue
            if result["id"] in rows:
                index = indices[result_index]
                if index is None:
                    # These external fixture probes have no checked-in case definition.
                    external = {"ollama-hosted-fixture": {"OLL-008", "OLL-009", "OLL-022", "OLL-023"},
                                "ollama-local-web-dll-fixture": {"OLL-009", "OLL-023"}}
                    if result["id"] not in external.get(group_name, set()) or "case_sha256" in result:
                        continue
                    case = {}
                else:
                    case = group_list[index]
                if not matches_case_fingerprint(result, case):
                    continue
                command = result.get("command", case.get("command", []))
                generic = command[:1] == ["backend-api"] or command[:2] in (
                    ["stable-diffusion-api", "request"], ["stable-diffusion-api", "stream"],
                    ["comfyui", "request"], ["comfyui", "stream"], ["comfyui", "websocket"])
                kind = "hermit_transport" if generic else "hermit_operation"
                if command == ["backend-api", "mcp"]:
                    kind = "hermit_operation"
                if case.get("dll_request"):
                    kind = "dll_operation"
                if result.get("check") == "dll_comfy_chat":
                    kind = "dll_operation"
                if group_name == "comfyui-bundle-fixture":
                    kind = "hermit_operation"
                if result.get("check") == "dll_style_synthesis_assist":
                    kind = "dll_operation"
                if result.get("check") in ("dll_video_lifecycle", "dll_video_sync"):
                    kind = "dll_operation"
                if result.get("check") == "dll_vllm_duplex_natural":
                    kind = "dll_operation"
                if case.get("response_step") in ("retrieve", "cancel", "verify_cancel", "stream"):
                    kind = "dll_operation" if case.get("sdk_response") else "hermit_operation"
                if case.get("response_step") == "create_stream" and case.get("sdk_response"):
                    kind = "dll_operation"
                if case.get("expected_http_error") or case.get("expected_error_response"):
                    kind = "expected_error"
                if result.get("check") == "dll_image_stream_single_stage_rejection":
                    kind = "expected_error"
                if result.get("check") == "dll_kobold_batch_unavailable":
                    kind = "expected_error"
                if result.get("check") == "dll_kobold_batch_alternate":
                    kind = "dll_operation"
                    backend = "koboldcpp-dll-batch-alternate"
                if result.get("check") == "dll_kobold_native_route":
                    kind = "dll_transport"
                if backend in ("ollama-hosted-auth", "ollama-hosted-dll-auth", "comfyui-local-subscribe", "comfyui-agent-dll-auth"):
                    kind = "expected_error"
                if backend == "comfyui-bundle-fixture":
                    kind = "hermit_operation"
                if backend == "ollama-hosted-fixture":
                    kind = "hermit_operation"
                if backend in ("ollama-hosted-dll-fixture", "ollama-local-web-dll-fixture", "ollama-local-cloud-dll-fixture"):
                    kind = "dll_operation"
                if backend == "ollama-dll-proxy":
                    kind = "dll_operation" if result["id"] in ("OLL-019", "OLL-026") else "dll_transport"
                if group_name == "ollama-dll-account-fixture":
                    backend = group_name
                    kind = "dll_operation"
                if group_name in ("stable-diffusion-webui-dll-sd-kill", "stable-diffusion-webui-dll-sd-restart"):
                    # A lost response alone cannot prove process termination.
                    kind = process_control_evidence_kind(result)
                if group_name in ("vllm-dll-sleep-lifecycle", "vllm-dll-pause-lifecycle"):
                    kind = "dll_operation"
                if group_name == "vllm-dll-fault-router":
                    backend = group_name
                if group_name == "comfyui-dll-bundle":
                    backend = group_name
                    kind = "dll_operation"
                if group_name == "comfyui-dll-deploy":
                    backend = group_name
                    kind = "dll_operation"
                if group_name in ("koboldcpp-dll-mcp-real", "koboldcpp-dll-shutdown"):
                    backend = group_name
                if group_name == "koboldcpp-dll-native-routes":
                    backend = group_name
                if group_name == "koboldcpp-dll-mcp-real":
                    kind = "dll_operation"
                if result.get("check", "").startswith("sdk_transport_response_"):
                    kind = "dll_transport"
                evidence = {"backend": backend, "version": VERSIONS[backend],
                    "environment": ENVIRONMENT.get(backend, "local_server"),
                    "kind": kind, "status": "passed" if result["valid"] else "failed"}
                if group_name == "llama-cpp-storage":
                    evidence.update(path="/storage/settings", method="GET" if result["id"] == "LCP-056" else "POST")
                if group_name == "llama-cpp-stream-session":
                    evidence.update(path="/v1/streams/lookup" if result["id"] == "LCP-039" else "/v1/stream",
                                    method="POST" if result["id"] == "LCP-039" else "DELETE" if result["id"] == "LCP-040" else "GET")
                if group_name == "llama-cpp-task-output":
                    evidence.update(path="/tools" if result["id"] in ("LCP-032", "LCP-043") else "/tools/tasks/events" if result["id"] == "LCP-053" else "/tools/tasks/output" if result["id"] == "LCP-054" else "/tools/tasks",
                                    method="GET" if result["id"] in ("LCP-032", "LCP-053", "LCP-054") else "POST" if result["id"] in ("LCP-043", "LCP-052") else "DELETE")
                if group_name == "vllm-dll-fault-router":
                    evidence["environment"] = "router_with_engine_fixture"
                if group_name == "vllm-omni-audio-dll":
                    evidence["environment"] = "server_with_untrained_model"
                if group_name == "dll-live-vllm-omni-audio":
                    evidence.update(backend="vllm-omni-audio-dll-formats",
                                    version=VERSIONS["vllm-omni-audio-dll-formats"],
                                    environment="server_with_untrained_model", kind="dll_operation")
                if group_name == "dll-live-vllm-omni-audio-opus-overlay":
                    evidence.update(backend="vllm-omni-audio-dll-opus",
                                    version=VERSIONS["vllm-omni-audio-dll-opus"],
                                    environment="patched_server_with_untrained_model", kind="dll_operation")
                if group_name == "ollama-dll-proxy":
                    evidence["environment"] = "server_with_upstream_fixture"
                if case.get("expected_behavior"):
                    evidence["expected_behavior"] = case["expected_behavior"]
                if result.get("check") == "dll_image_stream_single_stage_rejection":
                    evidence["expected_behavior"] = "HTTP 400 for streaming with a single-stage image editing pipeline"
                if result.get("check") == "dll_vllm_image" and backend == "vllm-omni-image-formats-dll":
                    evidence["check"] = "dll_vllm_image_" + (
                        "zip" if case["dll_request"]["body"].get("response_format") == "file"
                        else case["dll_request"]["body"].get("output_format", "png"))
                if backend == "koboldcpp-utilities" and result.get("check", case.get("check", "")).startswith("kobold_mcp_"):
                    evidence["environment"] = "server_with_upstream_fixture"
                if backend == "ollama-dll-account-fixture":
                    evidence["environment"] = "patched_server_with_fixture"
                if group_name == "dll-live-vllm-omni-segment-tracker":
                    evidence["environment"] = "patched_server_with_untrained_model"
                if group_name == "dll-live-vllm-omni-audio-opus-overlay":
                    evidence["environment"] = "patched_server_with_untrained_model"
                if generic:
                    route_options = result.get("route_options")
                    options = (list(item for pair in route_options.items() for item in pair)
                               if route_options else case.get("options", []))
                    for path_option, method_option in (
                        ("--http-path", "--http-method"),
                        ("--comfyui-api-path", "--comfyui-api-method"),
                        ("--stable-diffusion-api-path", "--stable-diffusion-api-method"),
                    ):
                        if path_option in options and method_option in options:
                            evidence["path"] = options[options.index(path_option) + 1]
                            evidence["method"] = options[options.index(method_option) + 1]
                            break
                if case.get("check") in ("codex_health", "codex_status", "proxy_get", "proxy_post"):
                    options = case.get("options", [])
                    evidence["path"] = options[options.index("--http-path") + 1]
                if case.get("response_step"):
                    step = case["response_step"]
                    evidence["path"] = ("/v1/responses" if step in ("create", "create_stream") else
                                        "/v1/responses/{response_id}" + ("/cancel" if step == "cancel" else ""))
                if case.get("abort_path"):
                    evidence["path"] = case["abort_path"]
                    evidence["method"] = "POST"
                if case.get("check") == "responses_sse":
                    evidence["format"] = "sse"
                if backend in ("llama-cpp-aliases", "koboldcpp-aliases", "vllm-score-alias", "style-bert-audio-alias",
                               "koboldcpp-audio-aliases", "koboldcpp-image-aliases", "llama-cpp-tts-alias", "llama-cpp-audio-alias",
                               "llama-cpp-rerank-aliases", "vllm-rerank-aliases", "koboldcpp-view-aliases",
                               "koboldcpp-model-aliases", "gradio-modern"):
                    options = case.get("options", [])
                    if "--http-path" in options:
                        evidence["path"] = options[options.index("--http-path") + 1]
                    elif "--stable-diffusion-api-path" in options:
                        evidence["path"] = options[options.index("--stable-diffusion-api-path") + 1].split("file=")[0] + "file={path}"
                    elif command == ["tokenize", "decode"]:
                        evidence["path"] = "/api/extra/detokenize"
                    elif command == ["grammar", "convert"]:
                        evidence["path"] = "/api/extra/json_to_grammar"
                    if "error_path" in case and "file=" not in case["error_path"]:
                        evidence["path"] = case["error_path"]
                check = result.get("check", case.get("check"))
                if result.get("generation_contract") == "validated":
                    evidence["check"] = "generation_contract"
                if result.get("numeric_contract") == "validated":
                    evidence["check"] = "numeric_contract"
                if check and check not in ("json", "nonempty"):
                    evidence["check"] = check
                if check in ("kobold_mcp_initialize", "kobold_mcp_list", "kobold_mcp_call"):
                    evidence["path"] = "/mcp"
                    evidence["method"] = "POST"
                    evidence["check"] = check
                if generic and "websocket" in command:
                    options = case.get("options", [])
                    if "--comfyui-api-path" in options:
                        evidence["path"] = options[options.index("--comfyui-api-path") + 1]
                if check in ("sse", "responses_sse", "tool_stream", "fixture_sse", "dll_stream"):
                    evidence["format"] = "sse"
                if "websocket" in command:
                    evidence["format"] = "websocket"
                related = set(result.get("related_ids", [])) | set(case.get("related_ids", []))
                if result.get("decode_id"):
                    related.add(result["decode_id"])
                if result.get("delete_id"):
                    related.add(result["delete_id"])
                for identifier in related | {result["id"]}:
                    if identifier in rows:
                        rows[identifier].append(dict(evidence))
                        if group_name == "llama-cpp-task-output" and identifier == "LCP-043":
                            rows[identifier].append({**evidence, "kind": "hermit_operation"})
    for file in sorted(args.evidence.glob("*-readonly.json")):
        data = json.loads(file.read_text(encoding="utf-8-sig"))
        backend = data["backend"]
        for result in data["results"]:
            ok = result.get("hermit_exit") == 0 or (result.get("status") == 200 and result.get("valid_body"))
            # A failed optional read-only probe cannot establish route coverage.
            # Its full outcome remains in the local probe results.
            if not ok or result.get("valid_body") is False:
                continue
            for identifier in result["ids"]:
                inventory_path = get_paths.get(identifier, "")
                if identifier in rows and matches_inventory_path(result["path"], inventory_path):
                    rows[identifier].append({"backend": backend, "version": VERSIONS[backend],
                        "environment": ENVIRONMENT.get(backend, "local_server"),
                        "kind": "read_only_transport", "path": result["path"],
                        "status": "passed" if ok else "failed"})
    output = [{"id": key, "evidence": value} for key, value in rows.items() if value]
    if args.verify_tracked:
        tracked = json.loads(args.verify_tracked.read_text(encoding="utf-8-sig"))
        def dll_ids(items):
            return {row["id"] for row in items if any(e["kind"] == "dll_operation"
                    and e["status"] == "passed" for e in row["evidence"])}
        actual, recorded = dll_ids(output), dll_ids(tracked)
        if actual != recorded:
            print("Only generated:", sorted(actual - recorded))
            print("Only tracked:", sorted(recorded - actual))
            raise SystemExit(1)
        generated_classes, tracked_classes = evidence_classifications(output), evidence_classifications(tracked)
        if generated_classes != tracked_classes:
            print("Only generated classifications:", sorted(generated_classes - tracked_classes))
            print("Only tracked classifications:", sorted(tracked_classes - generated_classes))
            raise SystemExit(1)
        print(f"{len(actual)} dedicated DLL IDs match the tracked ledger")
    lines = ["["] + ["  " + json.dumps(row, ensure_ascii=False, separators=(",", ":")) +
                     ("," if index + 1 < len(output) else "") for index, row in enumerate(output)] + ["]"]
    args.output.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{len(rows)} IDs, {sum(bool(v) for v in rows.values())} with evidence")


if __name__ == "__main__":
    main()
