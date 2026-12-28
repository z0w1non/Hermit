"""Resolve historical DLL evidence filenames to configured probe groups."""

import difflib
import hashlib
import gzip
import json
import re
import zlib
import base64
import binascii


def pending_optional_timeout(case, result):
    """An explicitly optional probe timeout is inconclusive, never a success."""
    return case.get("optional_environment") is True and result.get("valid") is False and result.get("timed_out") is True


def probe_case_status(case, results):
    """Summarize bound attempts for one configured probe, without counting legacy evidence."""
    bound = [r for r in results if "case_sha256" in r and matches_case_fingerprint(r, case)]
    # A later or earlier pass cannot erase a bound failure. Historical
    # supersession is handled separately by the evidence audit.
    if any(r.get("valid") is not True and not pending_optional_timeout(case, r) for r in bound):
        return "failed"
    if any(r.get("valid") is True for r in bound):
        return "passed"
    if bound or case.get("optional_environment") is True:
        return "pending"
    return "unverified"


EVIDENCE_ALIASES = {
    "vllm-omni-audio-native": "vllm-omni-audio",
    "vllm-omni-video-trained-dll": "dll-live-vllm-omni-video-lifecycle",
    "vllm-omni-segment-native": "vllm-omni-segment",
    "vllm-fault-router-fixture": "vllm-fault",
    "vllm-omni-edit-trained": "vllm-omni-edit",
    "vllm-omni-haru-native": "vllm-omni-haru",
    "vllm-omni-video-trained": "vllm-omni-video",
    "koboldcpp-batch-unavailable-v1.127.1": "koboldcpp-batch-unavailable",
    "koboldcpp-utilities-v1.127.1": "koboldcpp-utilities",
}


def evidence_group(name, backend, results, groups):
    """Resolve a result filename using the same rules as the evidence audit."""
    group = ("dll-live-models" if name.endswith("-dll-models") else
             "dll-live-chat" if name.endswith("-dll-chat") else EVIDENCE_ALIASES.get(name, name))
    return dll_group(name, backend, results, groups) or group


def valid_duplex_audio(event):
    """Recognize nonempty base64 audio in supported realtime event formats."""
    if event.get("type") not in ("response.output_audio.delta", "response.audio.delta"):
        return False
    fields = ("delta", "data") if event["type"] == "response.output_audio.delta" else ("delta", "audio")
    audio = next((event[field] for field in fields if event.get(field) is not None), None)
    if not isinstance(audio, str) or not audio:
        return False
    try:
        return bool(base64.b64decode(audio, validate=True))
    except (ValueError, binascii.Error):
        return False


def valid_duplex_natural(events):
    """Require a completed response with audio, followed by a graceful close."""
    if not isinstance(events, list) or not all(isinstance(event, dict) for event in events):
        return False
    types = [event.get("type") for event in events]
    if (not types or types[0] != "session.created" or types[-1] != "session.closed"
            or any(t in types for t in ("error", "session.expired", "session.replaced", "session.resync_required", "session.resumed"))
            or types.count("session.created") != 1
            or types.count("session.closed") != 1 or types.count("response.created") != 1
            or types.count("response.done") != 1):
        return False
    session = events[0].get("session")
    if (not isinstance(session, dict) or not isinstance(session.get("id"), str) or not session["id"]
            or not isinstance(session.get("capabilities"), dict)):
        return False
    sequence = None
    for event in events:
        if "server_event_seq" not in event and event.get("type") in ("session.created", "session.stats"):
            continue
        current = event.get("server_event_seq")
        if type(current) is not int or current < 0 or (sequence is not None and current <= sequence):
            return False
        sequence = current
    try:
        created = types.index("response.created")
        done = types.index("response.done")
        response = events[done].get("response", {})
        return (created < done and isinstance(response, dict) and response.get("status") == "completed"
                and not any(t in ("response.audio.delta", "response.output_audio.delta")
                            for t in types[:created] + types[done + 1:])
                and all(valid_duplex_audio(event) for event in events[created + 1:done]
                        if event.get("type") in ("response.audio.delta", "response.output_audio.delta"))
                and any(valid_duplex_audio(event) for event in events[created + 1:done]))
    except ValueError:
        return False


def attach_voice_fixture(request, audio):
    """Attach audio under the name selected by the public voice-upload request."""
    request["media"] = {request["parameters"]["audio"]: base64.b64encode(audio).decode("ascii")}


def process_control_evidence_kind(result):
    """A disconnected HTTP response is inconclusive without process observation."""
    return "dll_operation" if result.get("valid") and result.get("process_exit_verified") is True else "expected_error"


def valid_ollama_pprof(identifier, data):
    """Check the format returned by each Go pprof endpoint."""
    if not data:
        return False
    if identifier == "OLL-018":
        return b"Types of profiles available" in data and b"goroutine" in data
    if identifier == "OLL-047":
        return b"ollama" in data.lower()
    if identifier == "OLL-048":
        if not data.startswith(b"\x1f\x8b"):
            return False
        try:
            return bool(gzip.decompress(data))
        except (OSError, EOFError, zlib.error):
            return False
    if identifier == "OLL-049":
        return re.search(rb"(?m)^num_symbols\s*:\s*\d+", data) is not None
    if identifier == "OLL-050":
        return re.match(rb"go 1\.\d+ trace", data) is not None
    return False


def resolve_case_indices(cases, results, backend=None):
    """Resolve recorded indices and ordered legacy results to the same probe definitions."""
    expected = [i for i, case in enumerate(cases) if not case.get("seed")
                and (backend is None or case.get("dll_request", {}).get("backend") == backend)]
    matcher = difflib.SequenceMatcher(None, [cases[i]["id"] for i in expected],
                                     [r["id"] for r in results], autojunk=False)
    legacy = {block.b + offset: expected[block.a + offset]
              for block in matcher.get_matching_blocks() for offset in range(block.size)}
    indices = []
    for position, result in enumerate(results):
        index = result.get("case_index", legacy.get(position))
        if type(index) is int and "case_sha256" in result:
            # A filtered index may also point to a different probe with the same ID.
            candidates = {index} if index in expected else set()
            if 0 <= index < len(expected):
                candidates.add(expected[index])
            matching = [i for i in candidates if cases[i]["id"] == result["id"]
                        and matches_case_fingerprint(result, cases[i])]
            if len(matching) == 1:
                index = matching[0]
        if type(index) is int and (index not in expected or cases[index]["id"] != result["id"]):
            if 0 <= index < len(expected) and cases[expected[index]]["id"] == result["id"]:
                index = expected[index]
            else:
                matches = [i for i in expected if cases[i]["id"] == result["id"]]
                index = matches[0] if len(matches) == 1 else None
        indices.append(index if type(index) is int and index in expected
                       and cases[index]["id"] == result["id"] else None)
    return indices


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


def validate_check_version(case):
    """Reject unsupported revisions before running a versioned probe."""
    if case.get("check") == "dll_vllm_duplex_natural" and case.get("check_version") != 2:
        raise ValueError("Unsupported natural duplex check version")
    if case.get("check") == "dll_style_editor_synthesis":
        expected = 3 if case.get("id") == "SB-011" else 2
        if case.get("check_version") != expected:
            raise ValueError("Unsupported Style Editor synthesis check version")


def valid_vllm_abort_response(value):
    """Validate the vLLM development abort endpoint response."""
    return (isinstance(value, dict) and value.get("status") == "aborted"
            and type(value.get("aborted")) is int and value["aborted"] >= 0)


def matches_case_fingerprint(result, case):
    """Historical records without a fingerprint remain explicitly unbound."""
    return "case_sha256" not in result or result["case_sha256"] == case_fingerprint(case)


def expected_probe_check(case):
    """Require the evidence check for the specific response lifecycle step."""
    step = case.get("response_step")
    if step and case.get("sdk_response"):
        return "dll_response_" + step
    if step == "stream":
        return "response_stream"
    return case.get("check", "json")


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
        "llama-cpp-task-output": "llama-cpp-task-output",
        "llama-cpp-stream-session": "llama-cpp-stream-session",
        "text-generation-webui-dll-embeddings": "dll-live-tg-embeddings",
        "ollama-dll-pprof": "dll-live-ollama-pprof",
        "vllm-dll-sleep-lifecycle": "dll-live-vllm-sleep-lifecycle",
        "vllm-dll-pause-lifecycle": "dll-live-vllm-pause-lifecycle",
        "koboldcpp-dll-batch-alternate": "dll-live-kobold-batch-alternate",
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
        "vllm-omni-haru-native-dll": "dll-live-vllm-omni-duplex",
        "vllm-omni-haru-natural-dll": "dll-live-vllm-omni-haru-natural",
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
        "koboldcpp-dll-music-transcribe": "dll-live-kobold-music-transcribe",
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
