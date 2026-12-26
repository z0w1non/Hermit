"""Probe explicitly approved read-only routes of an isolated live backend."""
import argparse
import json
import os
import pathlib
import re
import subprocess
import urllib.error
import urllib.request
from live_evidence_groups import inventory_get_path, matches_inventory_path


READ_ONLY = {
    "vllm": ["/v1/models", "/openapi.json", "/docs", "/redoc", "/docs/oauth2-redirect", "/health",
             "/version", "/load", "/server_info?config_format=json", "/get_world_size",
             "/is_sleeping", "/is_paused", "/weight_info", "/kv_event_sources",
             "/v1/fault_tolerance/status", "/checkpoint/status"],
    "ollama": ["/", "/api/version", "/api/tags", "/api/ps", "/v1/models"],
    "llama-cpp": ["/health", "/v1/models", "/props", "/slots", "/lora-adapters", "/tools"],
    "koboldcpp": ["/ping", "/api", "/api/v1/model", "/api/v1/config/max_length", "/api/v1/config/max_context_length", "/api/v1/info/version", "/api/extra/version", "/api/extra/true_max_context_length", "/api/extra/perf", "/api/extra/preloadstory", "/api/extra/last_logprobs", "/v1/models", "/api/tags", "/api/ps", "/api/version", "/props", "/sdapi/v1/options", "/sdapi/v1/loras", "/sdapi/v1/latent-upscale-modes", "/sdapi/v1/progress", "/sdapi/v1/upscalers", "/sdapi/v1/samplers", "/sdapi/v1/schedulers", "/sdapi/v1/sd-models", "/system_stats", "/object_info", "/models/checkpoints", "/models/loras", "/history", "/speakers_list", "/speakers", "/get_tts_settings", "/voice/check", "/voice/speakers", "/voice/vits", "/api/admin/list_options"],
    "comfyui": ["/", "/prompt", "/history", "/queue", "/object_info", "/models", "/system_stats", "/users", "/userdata?dir=workflows", "/v2/userdata", "/experiment/models", "/global_subgraphs", "/internal/logs", "/internal/logs/raw", "/internal/folder_paths", "/settings", "/extensions", "/embeddings", "/features", "/default_workflow", "/node_replacements", "/workflow_templates", "/i18n", "/user.css"],
    "stable-diffusion-webui": ["/sdapi/v1/progress", "/sdapi/v1/options", "/sdapi/v1/cmd-flags", "/sdapi/v1/memory", "/sdapi/v1/scripts", "/sdapi/v1/script-info", "/sdapi/v1/extensions", "/internal/pending-tasks", "/internal/quicksettings-hint", "/sdapi/v1/samplers", "/sdapi/v1/schedulers", "/sdapi/v1/upscalers", "/sdapi/v1/latent-upscale-modes", "/sdapi/v1/sd-models", "/sdapi/v1/sd-vae", "/sdapi/v1/hypernetworks", "/sdapi/v1/face-restorers", "/sdapi/v1/realesrgan-models", "/sdapi/v1/prompt-styles", "/sdapi/v1/embeddings", "/internal/ping", "/internal/sysinfo"],
    "text-generation-webui": ["/v1/models", "/v1/billing/usage", "/v1/internal/health", "/v1/internal/model/info", "/v1/internal/model/list", "/v1/internal/lora/list"],
    "style-bert-vits2": ["/models/info", "/status", "/openapi.json", "/docs", "/redoc"],
}

PREFIXES = {
    "vllm": ("VLLM-",),
    "ollama": ("OLL-",), "llama-cpp": ("LCP-",), "koboldcpp": ("KC-",),
    "comfyui": ("CU-",), "stable-diffusion-webui": ("SD-",),
    "text-generation-webui": ("TG-",), "style-bert-vits2": ("SB-",),
}

def validate_comfy_internal(path, body):
    if path == "/user.css":
        # An unset user stylesheet is served successfully with an empty body.
        return True
    if path not in ("/internal/logs/raw", "/internal/folder_paths"):
        return bool(body.strip())
    value = json.loads(body)
    if path == "/internal/logs/raw":
        return (isinstance(value, dict) and isinstance(value.get("entries"), list)
                and all(isinstance(value.get("size", {}).get(key), int) for key in ("cols", "rows")))
    return isinstance(value, dict) and bool(value) and all(isinstance(paths, list) for paths in value.values())


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("backend", choices=READ_ONLY)
    parser.add_argument("port", type=int)
    parser.add_argument("inventory", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--hermit", type=pathlib.Path)
    args = parser.parse_args()
    rows = {}
    for line in args.inventory.read_text(encoding="utf-8-sig").splitlines():
        cells = re.split(r"(?<!\\)\|", line)
        if len(cells) < 7 or not re.fullmatch(r" [A-Z]+-\d{3} ", cells[1]):
            continue
        route = inventory_get_path(line)
        if route and cells[1].strip().startswith(PREFIXES[args.backend]):
            rows[cells[1].strip()] = route
    def identifiers_for(path):
        return [identifier for identifier, route in rows.items() if matches_inventory_path(path, route)]
    results = []
    for path in READ_ONLY[args.backend]:
        if args.hermit:
            if args.backend == "comfyui":
                route = ["comfyui", "request", "--comfyui-host", "127.0.0.1", "--comfyui-port", str(args.port),
                         "--comfyui-api-method", "GET", "--comfyui-api-path", path]
            elif args.backend == "stable-diffusion-webui":
                route = ["stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
                         "--stable-diffusion-webui-port", str(args.port), "--stable-diffusion-api-method", "GET",
                         "--stable-diffusion-api-path", path]
            else:
                route = ["backend-api", "request", "--backend", args.backend, "--backend-host", "127.0.0.1",
                         "--backend-port", str(args.port), "--http-method", "GET", "--http-path", path]
            command = [str(args.hermit), *route, "--config", ""]
            env = os.environ.copy()
            root = args.hermit.resolve().parent.parent
            env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"), str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
            try:
                result = subprocess.run(command, capture_output=True, timeout=20, env=env)
                try:
                    valid = result.returncode == 0 and validate_comfy_internal(path, result.stdout)
                except (ValueError, AttributeError):
                    valid = False
                results.append({"ids": identifiers_for(path), "path": path, "hermit_exit": result.returncode,
                                "output_bytes": len(result.stdout), "valid_body": valid})
            except (OSError, subprocess.TimeoutExpired):
                results.append({"ids": identifiers_for(path), "path": path, "hermit_exit": "transport_error"})
            continue
        request = urllib.request.Request(f"http://127.0.0.1:{args.port}{path}")
        try:
            with urllib.request.urlopen(request, timeout=15) as response:
                body = response.read(8 * 1024 * 1024 + 1)
                status = response.status
                media = response.headers.get_content_type()
                valid = len(body) <= 8 * 1024 * 1024
                if media == "application/json":
                    try:
                        json.loads(body)
                    except ValueError:
                        valid = False
            results.append({"ids": identifiers_for(path), "path": path, "status": status, "media": media, "valid_body": valid})
        except urllib.error.HTTPError as error:
            results.append({"ids": identifiers_for(path), "path": path, "status": error.code})
        except (OSError, ValueError):
            results.append({"ids": identifiers_for(path), "path": path, "status": "transport_error"})
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps({"backend": args.backend, "evidence": "hermit_transport_or_direct_http_readonly", "results": results}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
