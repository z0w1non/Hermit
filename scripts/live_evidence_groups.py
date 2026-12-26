"""Resolve historical DLL evidence filenames to configured probe groups."""

import hashlib
import json
import re


def inventory_get_path(line):
    """Read a GET route without splitting escaped Markdown table pipes."""
    cells = re.split(r"(?<!\\)\|", line)
    if len(cells) < 5:
        return None
    match = re.match(r"GET(?:/POST)? `([^`]+)`", cells[3].strip())
    return match[1].replace(r"\|", "|") if match else None


def matches_inventory_path(actual, declared):
    """Match explicit query values, allowing queries on unqualified routes."""
    if not declared:
        return False
    paths = declared.split("|")
    if len(paths) > 1 and "?" in paths[0] and all(not p.startswith("/") for p in paths[1:]):
        prefix = paths[0].rsplit("=", 1)[0] + "=" if "=" in paths[0] else ""
        paths[1:] = [prefix + p for p in paths[1:]]
    return any(actual == path or
        ("?" not in path and actual.split("?", 1)[0] == path)
        for path in paths if path)


def case_fingerprint(case):
    """Identify the checked-in probe definition without recording runtime credentials."""
    # Object order can affect prompts and choice labels.
    encoded = json.dumps(case, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest()


def valid_vllm_abort_response(value):
    """Validate the vLLM development abort endpoint response."""
    return (isinstance(value, dict) and value.get("status") == "aborted"
            and type(value.get("aborted")) is int and value["aborted"] >= 0)


def matches_case_fingerprint(result, case):
    """Historical records without a fingerprint remain explicitly unbound."""
    return "case_sha256" not in result or result["case_sha256"] == case_fingerprint(case)


def has_backend_cases(cases, backend):
    return any(not case.get("seed") and
               ("dll_request" not in case or case["dll_request"]["backend"] == backend)
               for case in cases)


def superseded_result(directory, name, result, groups):
    """Recognize failed historical probes replaced by a successful equivalent."""
    import json

    replacements = {
        ("dll-live-vllm-omni-tts", "VLLM-046"): ("vllm-omni-tts-dll", "dll_json"),
        ("ollama", "OLL-032"): ("ollama-current", "json"),
    }
    replacement = replacements.get((name, result["id"]))
    if not replacement:
        return False
    filename, check = replacement
    path = directory / (filename + "-operations.json")
    if not path.exists():
        return False
    results = json.loads(path.read_text(encoding="utf-8-sig"))["results"]
    group = dll_group(filename, "vllm", results, groups) if filename == "vllm-omni-tts-dll" else filename
    cases = groups.get(group, [])
    for candidate in results:
        index = candidate.get("case_index")
        if (candidate.get("id") != result["id"] or not candidate.get("valid")
                or not isinstance(index, int) or not 0 <= index < len(cases)
                or cases[index]["id"] != result["id"]
                or "case_sha256" not in candidate or not matches_case_fingerprint(candidate, cases[index])):
            continue
        if (candidate.get("check") == check or
                (check == "dll_json" and cases[index].get("check") == check and "check" not in candidate)):
            return True
    return False


def dll_group(name, backend, results, groups):
    explicit = {
        "koboldcpp-dll-native-routes": "dll-live-kobold-native-routes",
        "koboldcpp-dll-responses-alias": "dll-live-kobold-responses-alias",
        "koboldcpp-dll-batch-unavailable": "dll-live-kobold-batch-unavailable",
        "vllm-dll-fault-router": "dll-live-vllm-fault-router",
        "ollama-dll-account-local": "dll-live-ollama-account-local",
        "koboldcpp-dll-mcp-real": "dll-live-kobold-mcp-real",
        "koboldcpp-dll-shutdown": "dll-live-kobold-shutdown",
        "vllm-dll-checkpoint": "dll-live-vllm-checkpoint",
        "vllm-dll-draft-control": "dll-live-vllm-draft-control",
        "gradio-modern-dll": "dll-live-gradio-modern",
        "vllm-omni-duplex-dll": "dll-live-vllm-omni-duplex",
        "vllm-omni-controls-dll": "dll-live-vllm-omni-controls",
        "vllm-omni-run-dll": "dll-live-vllm-omni-run",
        "vllm-omni-pi0-trained-dll": "dll-live-vllm-omni-pi0",
        "vllm-omni-video-input-dll": "dll-live-vllm-omni-video-input",
        "vllm-omni-video-output-dll": "dll-live-vllm-omni-video-output",
        "vllm-omni-tts-dll": "dll-live-vllm-omni-tts",
        "vllm-omni-voices-dll": "dll-live-vllm-omni-voices",
        "vllm-omni-audio-dll": "dll-live-vllm-omni-audio",
        "vllm-omni-video-trained-dll": "dll-live-vllm-omni-video-lifecycle",
        "koboldcpp-dll-native-stream": "dll-live-kobold-native-stream",
    }
    if name in explicit:
        return explicit[name]
    if "-dll-" not in name:
        return None
    suffix = name.split("-dll-", 1)[1]
    prefixes = {"comfyui": "comfy-", "koboldcpp": "kobold-", "lm-studio": "lms-",
                "text-generation-webui": "tg-", "style-bert-vits2": "style-"}
    for candidate in (name, "dll-live-" + suffix, "dll-live-" + prefixes.get(backend, "") + suffix):
        if candidate in groups:
            return candidate
    observed = [result["id"] for result in results]
    candidates = []
    for key, cases in groups.items():
        if key.startswith("dll-live-"):
            selected = [case["id"] for case in cases if case.get("dll_request", {}).get("backend") == backend
                        and not case.get("seed")]
            if selected and selected == observed:
                candidates.append(key)
    return candidates[0] if len(candidates) == 1 else None
