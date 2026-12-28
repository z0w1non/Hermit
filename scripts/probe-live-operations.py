"""Run explicitly specified Hermit live cases against an isolated loopback server.

Case files contain ID, CLI arguments and expected response checks. No response
bodies or argument values are retained in the evidence file.
"""
import argparse
import copy
import ast
from http.cookiejar import CookieJar
import base64
import datetime
import hashlib
from http.client import HTTPConnection
import io
import json
import math
import os
import pathlib
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
import uuid
import urllib.parse
import urllib.request
import wave
import zipfile
import struct
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from live_evidence_groups import attach_voice_fixture, case_fingerprint, has_backend_cases, valid_ollama_pprof, valid_vllm_abort_response, valid_duplex_audio, valid_duplex_natural, validate_check_version


def valid_style_editor_audio(data, require_gap=False):
    """Require a readable, complete PCM WAV with non-silent samples."""
    try:
        with wave.open(io.BytesIO(data), "rb") as audio:
            frames = audio.getnframes()
            width = audio.getsampwidth()
            channels = audio.getnchannels()
            if frames <= 0 or width != 2 or channels <= 0 or audio.getframerate() <= 0:
                return False
            samples = audio.readframes(frames)
            if len(samples) != frames * width * channels or not any(samples):
                return False
            if require_gap:
                # multi_synthesis inserts exactly int(rate * silenceAfter)
                # zero-valued PCM frames between synthesized lines.
                frame_size = width * channels
                minimum = int(audio.getframerate() * 0.45)
                start = None
                last_nonzero = -1
                for index in range(frames):
                    frame = samples[index * frame_size:(index + 1) * frame_size]
                    if any(frame):
                        if start is not None and index - start >= minimum and last_nonzero >= 0:
                            return True
                        start = None
                        last_nonzero = index
                    elif start is None:
                        start = index
                return False
            return True
    except (EOFError, ValueError, wave.Error):
        return False


def valid_textgen_image_response(request, response):
    """Verify the generated PNGs for the fixed TextGen live probe request."""
    try:
        body = request.get("body", {})
        count = body.get("batch_size")
        count = (body.get("n", 1) if count is None else count) * body.get("batch_count", 1)
        size = tuple(int(part) for part in body.get("size", "1024x1024").lower().split("x"))
        images = response["data"]
        if (type(response.get("created")) is not int or len(size) != 2 or not all(size)
                or not isinstance(images, list) or len(images) != count or count < 1):
            return False
        for image in images:
            if body.get("response_format", "b64_json") == "b64_json":
                encoded = image["b64_json"]
            else:
                uri = image["url"]
                if not uri.startswith("data:image/png;base64,"):
                    return False
                encoded = uri.split(",", 1)[1]
            png = base64.b64decode(encoded, validate=True)
            if not png.startswith(b"\x89PNG\r\n\x1a\n"):
                return False
            offset, has_data, ended = 8, False, False
            while offset + 12 <= len(png):
                length = struct.unpack_from(">I", png, offset)[0]
                kind = png[offset + 4:offset + 8]
                end = offset + 12 + length
                if end > len(png):
                    return False
                chunk = png[offset + 8:end - 4]
                if zlib.crc32(kind + chunk) != struct.unpack_from(">I", png, end - 4)[0]:
                    return False
                if offset == 8 and (kind != b"IHDR" or length != 13 or struct.unpack_from(">II", chunk) != size):
                    return False
                has_data |= kind == b"IDAT" and length > 0
                offset = end
                if kind == b"IEND":
                    ended = length == 0 and offset == len(png)
                    break
            if not has_data or not ended:
                return False
        return True
    except (KeyError, TypeError, ValueError, AttributeError, struct.error):
        return False


def decode_embedding_vectors(vectors, encoding):
    """Decode float32 vectors without accepting malformed or incomplete payloads."""
    if not isinstance(vectors, list):
        raise ValueError("Invalid embedding vectors")
    if encoding != "base64":
        return vectors
    decoded = []
    for vector in vectors:
        raw = base64.b64decode(vector, validate=True)
        if not raw or len(raw) % 4:
            raise ValueError("Invalid float32 embedding length")
        decoded.append(list(struct.unpack("<" + "f" * (len(raw) // 4), raw)))
    return decoded


def validate_kobold_native_route(identity, value):
    """Validate the observable response of each forwarded KoboldCpp route."""
    if not isinstance(value, dict):
        return False
    if identity == "KC-009":
        choices = value.get("choices")
        return (isinstance(choices, list) and len(choices) == 1 and isinstance(choices[0], dict)
                and choices[0].get("index") == 0 and isinstance(choices[0].get("text"), str))
    if identity == "KC-042":
        models = value.get("data")
        return (isinstance(models, list) and bool(models)
                and all(isinstance(model, dict) and isinstance(model.get("id"), str)
                        and bool(model["id"]) for model in models))
    if identity == "KC-047":
        return value.get("done") is True and isinstance(value.get("response"), str)
    if identity == "KC-048":
        message = value.get("message")
        return (value.get("done") is True and isinstance(message, dict)
                and message.get("role") == "assistant" and isinstance(message.get("content"), str))
    return False


def check_sdk_response(request, payload):
    """Check an installed contract when the route declares a JSON response schema."""
    root = pathlib.Path(__file__).resolve().parent.parent
    routes = json.loads((root / "library/contracts/index.json").read_text(encoding="utf-8"))["routes"]
    route = next((r for r in routes if r["backend"] == request["backend"]
                  and r["operation"] == request["operation"]), None)
    if route is None:
        return False
    editor_path = request.get("path", "").split("?", 1)[0] if request["backend"] == "style-bert-vits2" and request["operation"] == "request" else ""
    if editor_path.startswith("/api/user_dict_word/"):
        editor_path = "/api/user_dict_word"
    if ("response_schema" not in route
                     and request.get("action") not in route.get("action_response_schemas", {})
                     and editor_path not in route.get("path_response_schemas", {})
                     and request.get("parameters", {}).get("http_path") not in route.get("path_response_schemas", {})):
        return True
    node = shutil.which("node")
    if not node:
        return False
    try:
        envelope = json.dumps({"request": request, "response": json.loads(payload)}).encode("utf-8")
    except (ValueError, TypeError):
        return False
    result = subprocess.run([node, str(root / "tools/check_sdk_response.cjs"), "--result"],
                            input=envelope, capture_output=True, timeout=30)
    if result.returncode and payload:
        diagnosis = subprocess.run([node, str(root / "tools/check_sdk_response.cjs"), "--diagnose"],
                                  input=envelope, capture_output=True, timeout=30)
        if diagnosis.returncode == 0:
            print("SDK contract fields:", diagnosis.stdout.decode("utf-8").strip(), flush=True)
    return result.returncode == 0


def valid_llama_tools_catalog(value):
    """Check the llama.cpp internal tool catalog without retaining tool metadata."""
    return (isinstance(value, list) and bool(value) and all(
        isinstance(tool, dict) and isinstance(tool.get("tool"), str) and bool(tool["tool"])
        and isinstance(tool.get("display_name"), str) and tool.get("type") in ("server", "mcp")
        and isinstance(tool.get("permissions"), dict)
        and all(type(value) is bool for value in tool["permissions"].values())
        and isinstance(tool.get("definition"), dict)
        and (tool["type"] != "mcp" or isinstance(tool.get("mcp_server"), str) and bool(tool["mcp_server"]))
        for tool in value) and len({tool["tool"] for tool in value}) == len(value))


def valid_openpi_stream(request, payload):
    """Validate the DLL's binary stdout and its OpenPI session lifecycle."""
    try:
        events = [json.loads(line) for line in payload.splitlines() if line.strip()]
        return (len(events) == 3 and events[0].get("type") == "policy_server_config"
                and events[1].get("endpoint") == "infer" and events[2].get("endpoint") == "reset"
                and events[1].get("result", {}).get("shape") == [50, 32]
                and events[2].get("result", {}).get("status") == "reset successful"
                and validate_sdk_stream(request, payload))
    except (ValueError, TypeError, AttributeError):
        return False


def validate_sdk_stream(request, payload, generation=False):
    """Check complete event sequences without retaining generated content."""
    try:
        operation = request["operation"]
        if operation in ("chat", "responses", "ollama-response", "response-get", "cohere-chat-stream", "router-model-events", "token-generation") or (
                request["backend"] == "llama-cpp" and operation == "stream" and request.get("path") == "/tools") or (
                request["backend"] == "vllm" and operation == "openpi-session") or (
                request["backend"] in ("text-generation-webui", "ollama", "llama-cpp", "vllm", "lm-studio", "koboldcpp") and operation == "messages") or (
                request["backend"] == "llama-cpp" and operation in ("completion", "infill")) or (
                request["backend"] == "koboldcpp" and operation == "kc-generation-stream") or (
                request["backend"] == "vllm" and operation in ("transcribe", "translate")) or (
                request["backend"] == "ollama" and operation in ("transcribe", "translate")) or (
                operation == "generate" and request["backend"] in ("ollama", "vllm", "text-generation-webui", "lm-studio", "koboldcpp")):
            root = pathlib.Path(__file__).resolve().parent.parent
            node = shutil.which("node")
            if not node:
                return False
            envelope = json.dumps({"request": request, "data_base64": base64.b64encode(payload).decode("ascii")})
            result = subprocess.run([node, str(root / "library/validate.cjs"), "--stream"],
                                    input=envelope.encode("utf-8"), capture_output=True, timeout=30)
            if result.returncode:
                print("SDK stream contract rejected", flush=True)
                return False
            if operation in ("cohere-chat-stream", "router-model-events", "token-generation", "openpi-session") or (
                    request["backend"] == "llama-cpp" and operation == "stream" and request.get("path") == "/tools") or (
                    request["backend"] in ("text-generation-webui", "ollama", "llama-cpp", "vllm", "lm-studio", "koboldcpp") and operation == "messages"):
                return True  # The SDK has already checked the protocol-specific terminal semantics.
        text = payload.decode("utf-8")
        backend = request["backend"]
        if (backend == "koboldcpp" and operation == "kc-generation-stream") or (
                backend in ("vllm", "ollama") and operation in ("transcribe", "translate")):
            return True  # The SDK validates these native SSE frames and their terminator.
        if (backend == "ollama" or backend == "koboldcpp" and request.get("parameters", {}).get("http_path")
                == ("/api/chat" if operation == "chat" else "/api/generate")) and operation in ("chat", "generate"):
            events = [json.loads(line) for line in text.splitlines() if line.strip()]
            if not events or events[-1].get("done") is not True or any(e.get("done") is True for e in events[:-1]):
                return False
            return any(isinstance(e.get("response") if operation == "generate" else e.get("message", {}).get("content"), str)
                       for e in events)
        data = [line[5:].strip() for line in text.splitlines() if line.startswith("data:")]
        if operation in ("responses", "ollama-response", "response-get"):
            events = [json.loads(line) for line in data if line != "[DONE]"]
            kinds = [event.get("type") for event in events]
            terminal = ("response.completed", "response.incomplete")
            return (bool(kinds) and kinds[-1] in terminal and sum(kind in terminal for kind in kinds) == 1
                    and isinstance(events[-1].get("response"), dict))
        if backend == "lm-studio" and not generation and request.get("parameters", {}).get("http_path") not in (
                "/v1/chat/completions", "/api/v0/chat/completions"):
            events = [json.loads(line) for line in data if line != "[DONE]"]
            kinds = [event.get("type") for event in events]
            return (bool(kinds) and kinds[0] == "chat.start" and kinds[-1] == "chat.end"
                    and kinds.count("chat.end") == 1 and isinstance(events[-1].get("result"), dict))
        if backend == "llama-cpp" and request["operation"] in ("completion", "infill"):
            # The native completion endpoint signals completion with stop, without [DONE].
            events = [json.loads(line) for line in data if line != "[DONE]"]
            return (bool(events) and events[-1].get("stop") is True
                    and not any(event.get("stop") is True for event in events[:-1])
                    and any(isinstance(event.get("content"), str) for event in events))
        if backend == "vllm" and request["operation"] in ("transcribe", "translate"):
            if not data or data[-1] != "[DONE]" or data.count("[DONE]") != 1:
                return False
            events = [json.loads(line) for line in data[:-1]]
            kind = "translation.chunk" if request["operation"] == "translate" else "transcription.chunk"
            return (bool(events) and any(event.get("object") == kind
                    and any(isinstance(choice.get("delta", {}).get("content"), str)
                            for choice in event.get("choices", [])) for event in events)
                    and not any(event.get("error") for event in events))
        if not data or data[-1] != "[DONE]" or data.count("[DONE]") != 1:
            return False
        events = [json.loads(line) for line in data[:-1]]
        if generation:
            return any(isinstance(e.get("content"), str) or any(isinstance(c.get("text"), str)
                       for c in e.get("choices", [])) for e in events)
        return any(any(isinstance(c.get("delta"), dict) for c in e.get("choices", [])) for e in events)
    except (UnicodeDecodeError, ValueError, AttributeError, TypeError, OSError, subprocess.TimeoutExpired):
        return False


def validate_generation_response(command, value):
    """Validate observable generation results without retaining generated content."""
    if command[:2] == ["responses", "create"]:
        return (isinstance(value, dict) and value.get("object") == "response"
                and value.get("status") in ("completed", "incomplete")
                and isinstance(value.get("output"), list) and any(
                    isinstance(item, dict) and item.get("type") in ("message", "reasoning", "function_call")
                    for item in value["output"]))
    if command[:2] == ["native-chat", "create"]:
        if not isinstance(value, dict) or value.get("error"):
            return False
        if isinstance(value.get("output"), list):
            return (isinstance(value.get("response_id"), str) and bool(value["response_id"])
                    and any(isinstance(item, dict) and item.get("type") in ("message", "reasoning")
                            and isinstance(item.get("content"), str) and item["content"].strip()
                            for item in value["output"]))
        message = value.get("message")
        if isinstance(message, dict):
            return any(isinstance(message.get(key), str) and message[key].strip()
                       for key in ("content", "thinking", "reasoning_content"))
        return isinstance(value.get("choices"), list) and bool(value["choices"])
    if command[:2] == ["native-generate", "create"]:
        return (isinstance(value, dict) and isinstance(value.get("response"), str)
                and bool(value["response"].strip()) and not value.get("error"))
    if command[:2] not in (["messages", "create"], ["messages", "count-tokens"],
                           ["completions", "create"], ["chat-completions", "create"]):
        return True
    if not isinstance(value, dict) or value.get("error"):
        return False
    if command[:2] == ["messages", "create"]:
        content = value.get("content")
        return (value.get("type") == "message" and value.get("role") == "assistant"
                and isinstance(content, list) and any(
                    isinstance(block, dict) and block.get("type") in ("text", "thinking")
                    and isinstance(block.get(block["type"]), str) and bool(block[block["type"]].strip())
                    for block in content))
    if command[:2] in (["completions", "create"], ["chat-completions", "create"]):
        choices = value.get("choices")
        if not isinstance(choices, list) or not choices:
            return False
        for choice in choices:
            if not isinstance(choice, dict) or not isinstance(choice.get("index"), int):
                return False
            message = choice.get("message")
            if command[0] == "chat-completions" and not isinstance(message, dict):
                return False
            text = choice.get("text") if command[0] == "completions" else message.get("content")
            if command[0] == "chat-completions" and not (isinstance(text, str) and text.strip()):
                text = message.get("reasoning_content")
            if not isinstance(text, str) or not text.strip():
                return False
        return True
    if command[:2] == ["messages", "count-tokens"]:
        return type(value.get("input_tokens")) is int and value["input_tokens"] >= 0
    return True


def validate_mp4_video(data):
    """Check ISO BMFF structure and a nonempty video track without retaining media."""
    def boxes(start, end):
        while start + 8 <= end:
            size, kind = struct.unpack_from(">I4s", data, start)
            header = 8
            if size == 1:
                if start + 16 > end:
                    raise ValueError("truncated extended box")
                size = struct.unpack_from(">Q", data, start + 8)[0]
                header = 16
            elif size == 0:
                size = end - start
            if size < header or start + size > end:
                raise ValueError("invalid box size")
            yield kind, start + header, start + size
            start += size
        if start != end:
            raise ValueError("trailing box data")

    try:
        top = list(boxes(0, len(data)))
        if not top or top[0][0] != b"ftyp" or not any(k == b"mdat" and e > s for k, s, e in top):
            return False
        for kind, start, end in top:
            if kind != b"moov":
                continue
            for kind, start, end in boxes(start, end):
                if kind != b"trak":
                    continue
                for kind, start, end in boxes(start, end):
                    if kind != b"mdia":
                        continue
                    children = list(boxes(start, end))
                    video = any(k == b"hdlr" and e - s >= 12 and data[s + 8:s + 12] == b"vide" for k, s, e in children)
                    if video:
                        return any(k == b"mdhd" and e - s >= 20 and data[s] in (0, 1) for k, s, e in children)
        return False
    except (ValueError, struct.error):
        return False


def validate_depth_archive(data, frame_count):
    """Check NPZ members and NPY headers without importing NumPy."""
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            if archive.testzip() is not None:
                return False
            names = [name for name in archive.namelist() if name.endswith('.npy')]
            for name in names:
                payload = archive.read(name)
                if payload[:6] != b'\x93NUMPY' or payload[6] not in (1, 2, 3):
                    continue
                length_size = 2 if payload[6] == 1 else 4
                header_end = 8 + length_size + int.from_bytes(payload[8:8 + length_size], 'little')
                header = ast.literal_eval(payload[8 + length_size:header_end].decode('latin1').strip())
                shape = header.get('shape', ())
                if len(shape) >= 3 and shape[0] == frame_count and all(isinstance(n, int) and n > 0 for n in shape) and len(payload) > header_end:
                    return True
    except (ValueError, SyntaxError, IndexError, OSError, zipfile.BadZipFile):
        pass
    return False


def validate_numeric_response(command, value):
    """Check the useful payload of token, embedding and ranking responses."""
    def numbers(items):
        return (isinstance(items, list) and bool(items)
                and all(type(item) in (int, float) and math.isfinite(item) for item in items))

    if command[:2] in (["messages", "count-tokens"], ["chat-completions", "count-tokens"], ["responses", "count-tokens"]):
        if not isinstance(value, dict) or value.get("error"):
            return False
        payload = value.get("response", value)
        return isinstance(payload, dict) and type(payload.get("input_tokens")) is int and payload["input_tokens"] >= 0

    if command[:2] == ["tokenize", "encode"]:
        if not isinstance(value, dict) or value.get("error"):
            return False
        tokens = value.get("tokens", value.get("ids"))
        return isinstance(tokens, list) and bool(tokens) and all(type(token) is int for token in tokens)
    if command[:2] == ["tokenize", "decode"]:
        return (isinstance(value, dict) and not value.get("error")
                and any(isinstance(value.get(key), str) and value[key].strip()
                        for key in ("prompt", "text", "result", "content")))
    if command[:2] == ["embeddings", "create"]:
        if isinstance(value, dict):
            if value.get("error"):
                return False
            if isinstance(value.get("data"), list):
                return bool(value["data"]) and all(
                    isinstance(item, dict) and numbers(item.get("embedding")) for item in value["data"])
            if "embeddings" in value:
                vectors = value["embeddings"]
                return isinstance(vectors, list) and bool(vectors) and all(numbers(v) for v in vectors)
            vector = value.get("embedding")
            return (numbers(vector) or isinstance(vector, list) and bool(vector)
                    and all(numbers(v) for v in vector))
        if isinstance(value, list) and value and all(isinstance(v, dict) for v in value):
            return all(numbers(v.get("embedding")) or isinstance(v.get("embedding"), list)
                       and bool(v["embedding"]) and all(numbers(row) for row in v["embedding"]) for v in value)
        return numbers(value) or isinstance(value, list) and bool(value) and all(numbers(v) for v in value)
    if command[:2] == ["rerank", "create"]:
        if isinstance(value, dict):
            if value.get("error"):
                return False
            value = value.get("results")
        return (isinstance(value, list) and bool(value) and all(
            isinstance(item, dict) and type(item.get("index")) is int
            and any(type(item.get(key)) in (int, float) and math.isfinite(item[key])
                    for key in ("relevance_score", "score")) for item in value))
    return True


def response_shape(value, depth=0):
    """Describe JSON structure without recording response content."""
    if depth >= 6:
        return type(value).__name__
    if isinstance(value, dict):
        return {key: (item if key in ("type", "role", "stop_reason") and item in
                      ("message", "assistant", "text", "thinking", "tool_use", "end_turn", "max_tokens", "stop_sequence")
                      else response_shape(item, depth + 1)) for key, item in value.items()
                if key in ("tokens", "ids", "prompt", "text", "result", "content", "embedding",
                           "embeddings", "data", "results", "index", "score", "relevance_score",
                           "type", "role", "stop_reason", "message", "error", "choices", "thinking")}
    if isinstance(value, list):
        return [len(value), response_shape(value[0], depth + 1)] if value else [0]
    return type(value).__name__


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("backend")
    parser.add_argument("port", type=int)
    parser.add_argument("hermit", type=pathlib.Path)
    parser.add_argument("cases", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--group")
    args = parser.parse_args()
    if not 0 < args.port < 65536:
        parser.error("invalid port")
    root = args.hermit.resolve().parent.parent
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"), str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    results = []
    values = {}
    values["live_model"] = os.environ.get("HERMIT_LIVE_MODEL", "hermit-live")
    values["ollama_model"] = os.environ.get("HERMIT_LIVE_OLLAMA_MODEL", "qwen2.5vl:7b")
    if args.group == "koboldcpp-authenticated-generation":
        values["kcpp_password"] = os.environ["HERMIT_LIVE_KCPP_PASSWORD"]
    if args.group == "koboldcpp-features":
        values["kcpp_admin_password"] = os.environ["HERMIT_LIVE_KCPP_ADMINPASSWORD"]
    values["session_id"] = "hermit-live-" + uuid.uuid4().hex
    if args.group in ("ollama-registry-push", "dll-live-ollama-push"):
        registry_port = int(os.environ["HERMIT_LIVE_REGISTRY_PORT"])
        registry_model = f"127.0.0.1:{registry_port}/library/hermit-live:latest"
        values["ollama_push_json"] = json.dumps({"model": registry_model, "stream": False})
    values["loopback_origin"] = f"http://127.0.0.1:{args.port}"
    fixture = args.output.parent / ("probe-audio-" + uuid.uuid4().hex + ".wav")
    fixture.parent.mkdir(parents=True, exist_ok=True)
    values["gradio_output_dir"] = str(fixture.with_name(fixture.stem + "-gradio").resolve()).replace("\\", "/")
    values["gradio_modern_fixture"] = str((root / ".tools/live-backends/fixtures/gradio-modern.txt").resolve()).replace("\\", "/")
    values["gradio_modern_url_path"] = urllib.parse.quote(values["gradio_modern_fixture"], safe="/")
    with wave.open(str(fixture), "wb") as audio:
        audio.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
        audio.writeframes(b"\x00\x00" * 1600)
    values["fixture_wav"] = urllib.parse.quote(str(fixture.resolve()), safe="")
    audio_multipart = fixture.with_suffix(".audio-form")
    speech_source = root / ".tools/live-backends/fixtures/speech-16k.wav"
    audio_multipart.write_bytes(b'--hermit-audio\r\nContent-Disposition: form-data; name="file"; filename="speech.wav"\r\nContent-Type: audio/wav\r\n\r\n'
        + (speech_source if speech_source.exists() else fixture).read_bytes()
        + b'\r\n--hermit-audio--\r\n')
    values["audio_multipart"] = str(audio_multipart.resolve()).replace("\\", "/")
    values["fixture_file"] = str(fixture.resolve()).replace("\\", "/")
    values["fixture_digest"] = "sha256:" + hashlib.sha256(fixture.read_bytes()).hexdigest()
    image = fixture.with_suffix(".png")
    image.write_bytes(base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/aX8AAAAASUVORK5CYII="))
    values["fixture_image"] = str(image.resolve()).replace("\\", "/")
    if args.group in ("vllm-omni-haru", "dll-live-vllm-omni-duplex", "dll-live-vllm-omni-haru-natural"):
        # Haru consumes 24 kHz float32 audio in 3200-sample frames.
        with wave.open(str(speech_source), "rb") as speech:
            if (speech.getnchannels(), speech.getsampwidth(), speech.getframerate()) != (1, 2, 16000):
                raise ValueError("Haru requires the mono 16 kHz speech fixture")
            raw = speech.readframes(speech.getnframes())
        samples = struct.unpack("<" + "h" * (len(raw) // 2), raw)
        resampled = []
        for i in range(len(samples) * 3 // 2):
            position = i * 2 / 3
            left = int(position)
            fraction = position - left
            value = samples[left] * (1 - fraction) + samples[min(left + 1, len(samples) - 1)] * fraction
            resampled.append(value / 32768)
        resampled.extend([0.0] * 12800)
        config = fixture.with_suffix(".ini")
        with config.open("w", encoding="utf-8", newline="\n") as output:
            for start in range(0, len(resampled), 3200):
                frame = resampled[start:start + 3200]
                frame.extend([0.0] * (3200 - len(frame)))
                audio = base64.b64encode(struct.pack("<3200f", *frame)).decode("ascii")
                event = {"type": "input_audio_buffer.append", "audio": audio,
                         "format": "pcm_f32le", "sample_rate_hz": 24000}
                output.write("websocket-send=" + json.dumps(event, separators=(",", ":")) + "\n")
            if args.group == "dll-live-vllm-omni-haru-natural":
                output.write('websocket-send={"type":"input_audio_buffer.commit","final":true,"response_create":true}\n')
            else:
                output.write('websocket-send={"type":"response.cancel"}\n')
        values["haru_config"] = str(config.resolve()).replace("\\", "/")
    upscale_image = fixture.with_name(fixture.stem + "-upscale.png")
    def png_chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    upscale_image.write_bytes(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">2I5B", 64, 64, 8, 2, 0, 0, 0))
        + png_chunk(b"IDAT", zlib.compress((b"\x00" + b"\x40\x80\xc0" * 64) * 64)) + png_chunk(b"IEND", b""))
    values["upscale_image"] = str(upscale_image.resolve()).replace("\\", "/")
    dataset = fixture.with_suffix("")
    dataset.mkdir()
    (dataset / "sample.png").write_bytes(image.read_bytes())
    values["fixture_dataset"] = str(dataset.resolve()).replace("\\", "/")
    log_dir = fixture.with_name(fixture.stem + "-training-log")
    values["fixture_log"] = str(log_dir.resolve()).replace("\\", "/")
    if args.group in ("stable-diffusion-training", "dll-live-sd-training"):
        (log_dir / datetime.date.today().isoformat() / "hermit-live").mkdir(parents=True)
    values["fixture_png_base64"] = base64.b64encode(image.read_bytes()).decode("ascii")
    video_events = fixture.with_suffix(".video-events.json")
    video_events.write_text(json.dumps([
        {"type": "video.frame", "data": base64.b64encode(upscale_image.read_bytes()).decode("ascii"),
         "frame_id": "fixture-frame", "pts_ms": 0},
        {"type": "video.query", "text": "Describe the image."},
    ]), encoding="utf-8")
    values["video_input_events"] = str(video_events.resolve()).replace("\\", "/")
    multipart = fixture.with_suffix(".multipart")
    multipart.write_bytes(b'--hermit-fixture\r\nContent-Disposition: form-data; name="files"; filename="sample.png"\r\nContent-Type: image/png\r\n\r\n' + image.read_bytes() + b'\r\n--hermit-fixture--\r\n')
    values["fixture_multipart"] = str(multipart.resolve()).replace("\\", "/")
    form = fixture.with_suffix(".form")
    form.write_bytes(urllib.parse.urlencode({"username": "hermit-probe", "password": "local-fixture"}).encode())
    values["fixture_form"] = str(form.resolve()).replace("\\", "/")
    values["output_wav"] = str(fixture.resolve().with_name(fixture.stem + "-output.wav")).replace("\\", "/")
    values["image_format_base"] = str(fixture.resolve().with_name(fixture.stem + "-format")).replace("\\", "/")
    values["depth_video"] = str((root / ".tools/live-backends/fixtures/depth-input.mp4").resolve()).replace("\\", "/")
    values["segment_video_single"] = os.environ.get("HERMIT_LIVE_SEGMENT_VIDEO", values["depth_video"])
    values["depth_output"] = str(fixture.with_name(fixture.stem + "-depth").resolve()).replace("\\", "/")
    values["output_video"] = str(fixture.resolve().with_name(fixture.stem + "-output.mp4")).replace("\\", "/")
    values["music_fixture"] = str((root / ".tools/live-backends/fixtures/kobold-music.wav").resolve()).replace("\\", "/")
    if args.group == "koboldcpp-music":
        pathlib.Path(values["music_fixture"]).parent.mkdir(parents=True, exist_ok=True)
    if args.group == "koboldcpp-music-transcribe":
        music_path = pathlib.Path(os.environ.get("HERMIT_LIVE_MUSIC_FIXTURE", values["music_fixture"]))
        if not music_path.is_file():
            raise FileNotFoundError("A reviewed music transcription fixture is required.")
        values["music_fixture"] = str(music_path.resolve()).replace("\\", "/")
        with wave.open(str(music_path), "rb") as audio:
            valid_format = (audio.getnchannels(), audio.getsampwidth(), audio.getframerate()) == (1, 2, 24000)
        if not valid_format:
            ffmpeg = shutil.which("ffmpeg")
            if not ffmpeg:
                raise FileNotFoundError("ffmpeg is required to resample the existing music fixture.")
            resampled = fixture.with_name(fixture.stem + "-music-transcription.wav")
            subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i", str(music_path),
                            "-ac", "1", "-ar", "24000", "-c:a", "pcm_s16le", str(resampled)],
                           check=True, capture_output=True, timeout=60)
            values["music_fixture"] = str(resampled.resolve()).replace("\\", "/")
            with wave.open(str(resampled), "rb") as audio:
                if (audio.getnchannels(), audio.getsampwidth(), audio.getframerate()) != (1, 2, 24000):
                    raise ValueError("Resampled music fixture has an unexpected format.")
    values["voice_sample"] = values["output_wav"]
    values["speech_text"] = "Hello world."
    negative_prompt = fixture.with_suffix(".txt")
    negative_prompt.write_text("", encoding="utf-8")
    values["negative_prompt_file"] = str(negative_prompt.resolve()).replace("\\", "/")
    pcm = fixture.with_suffix(".pcm")
    speech_fixture = root / ".tools/live-backends/fixtures/speech-16k.wav"
    if speech_fixture.exists():
        values["speech_wav"] = str(speech_fixture.resolve()).replace("\\", "/")
        with wave.open(str(speech_fixture), "rb") as speech:
            if (speech.getnchannels(), speech.getsampwidth(), speech.getframerate()) != (1, 2, 16000):
                raise ValueError("Unexpected speech fixture format")
            pcm.write_bytes(speech.readframes(speech.getnframes()))
    else:
        values["speech_wav"] = str(fixture.resolve()).replace("\\", "/")
        pcm.write_bytes(b"\x00\x00" * 16000)
    values["fixture_pcm"] = str(pcm.resolve()).replace("\\", "/")
    values["output_png"] = str(fixture.resolve().with_name(fixture.stem + "-output.png")).replace("\\", "/")
    values["lora_path"] = "/mnt/" + root.drive[0].lower() + root.as_posix()[2:] + "/.tools/live-backends/models/transformers/live-lora"
    values["vllm_patch_dir"] = "/mnt/" + root.drive[0].lower() + root.as_posix()[2:] + "/.tools/live-backends/fixtures/vllm-patches"
    values["style_model_file"] = str(root / ".tools/live-backends/style-bert-vits2/model_assets/jvnv-F1-jp/jvnv-F1-jp_e160_s14000.safetensors").replace("\\", "/")
    cases = json.loads(args.cases.read_text(encoding="utf-8-sig")).get(args.group or args.backend, [])
    if not has_backend_cases(cases, args.backend):
        parser.error("no cases for selected backend and group")
    proxy_fixture = None
    route_observations = []
    if args.group == "vllm-omni-bodies-route":
        class RouteObserver(BaseHTTPRequestHandler):
            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                if self.path != "/v1/videos/bodies" or not 0 < length <= 32 * 1024 * 1024:
                    self.send_error(400)
                    return
                body = self.rfile.read(length)
                connection = HTTPConnection("127.0.0.1", args.port, timeout=60)
                try:
                    connection.request("POST", self.path, body=body,
                        headers={"Content-Type": self.headers.get("Content-Type", "")})
                    response = connection.getresponse()
                    data = response.read()
                    route_observations.append((response.status, b"does not support 3D body estimation" in data,
                        b'name="video"' in body and b'name="frames"' in body))
                    self.send_response(response.status)
                    self.send_header("Content-Type", response.getheader("Content-Type", "application/json"))
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    self.wfile.write(data)
                finally:
                    connection.close()

            def log_message(self, *_):
                pass

        proxy_fixture = ThreadingHTTPServer(("127.0.0.1", 0), RouteObserver)
        threading.Thread(target=proxy_fixture.serve_forever, daemon=True).start()
    if args.group in ("llama-cpp-proxy", "dll-live-llama-proxy"):
        class ProxyFixture(BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(b'{"fixture":true,"method":"GET"}')

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(json.dumps({"fixture": True, "method": "POST", "body": json.loads(body)}).encode())

            def log_message(self, *_):
                pass

        proxy_fixture = ThreadingHTTPServer(("127.0.0.1", 0), ProxyFixture)
        threading.Thread(target=proxy_fixture.serve_forever, daemon=True).start()
        values["proxy_target"] = urllib.parse.quote(f"http://127.0.0.1:{proxy_fixture.server_port}/", safe="")
    if args.group in ("comfyui-assets", "dll-live-comfy-assets", "dll-live-comfy-lifecycle", "dll-live-comfy-export"):
        from urllib import request as http
        deadline = time.monotonic() + 120
        while True:
            with http.urlopen(f"http://127.0.0.1:{args.port}/api/assets/seed/status", timeout=10) as response:
                state = json.load(response)["state"]
            if state == "IDLE":
                break
            if time.monotonic() >= deadline:
                raise TimeoutError("ComfyUI startup scan did not finish")
            time.sleep(0.2)
    if args.group in ("comfyui-agent", "dll-live-comfy-agent"):
        from urllib import request as http, error
        deadline = time.monotonic() + 120
        while True:
            try:
                with http.urlopen(f"http://127.0.0.1:{args.port}/api/workflows", timeout=5) as response:
                    if response.status == 200:
                        break
            except (OSError, error.HTTPError):
                pass
            if time.monotonic() >= deadline:
                raise TimeoutError("Comfy agent did not become ready")
            time.sleep(1)
    if args.group in ("stable-diffusion-auth", "stable-diffusion-webui-ui", "dll-live-sd-gradio", "dll-live-sd-gradio-files", "dll-live-sd-gradio-status", "dll-live-sd-gradio-legacy", "dll-live-sd-gradio-stream"):
        from urllib import request as http, parse
        jar = CookieJar()
        opener = http.build_opener(http.HTTPCookieProcessor(jar))
        request = http.Request(f"http://127.0.0.1:{args.port}/login",
            data=parse.urlencode({"username": "hermit-probe", "password": "local-fixture"}).encode(),
            headers={"Content-Type": "application/x-www-form-urlencoded"})
        with opener.open(request, timeout=15):
            pass
        if not list(jar):
            raise RuntimeError("Gradio fixture login did not produce a cookie")
        values["gradio_cookie"] = "; ".join(f"{cookie.name}={cookie.value}" for cookie in jar)
    uploaded_path = None
    task_id = None
    conversation = "hermit-live-" + uuid.uuid4().hex
    for case_index, case in enumerate(cases):
        validate_check_version(case)
        if "dll_request" in case and case["dll_request"]["backend"] != args.backend:
            continue
        common = (["--comfyui-host", "127.0.0.1", "--comfyui-port", str(args.port), "--config", ""]
                  if args.backend == "comfyui" else
                  ["--stable-diffusion-webui-host", "127.0.0.1", "--stable-diffusion-webui-port", str(args.port), "--config", ""]
                  if args.backend == "stable-diffusion-webui" else
                  ["--backend", "style-bert-vits2" if args.backend == "style-bert-vits2-editor" else args.backend, "--backend-host", "127.0.0.1", "--backend-port", str(args.port), "--config", ""])
        if args.group == "stable-diffusion-kobold-batch-client":
            common = ["--backend", "koboldcpp", "--backend-host", "127.0.0.1", "--backend-port", str(args.port), "--config", ""]
        def expand(value):
            for key, replacement in values.items():
                value = value.replace("{" + key + "}", replacement)
            return value

        options = list(map(expand, case.get("options", [])))
        if "{roundtrip_ids}" in case.get("options", []):
            index = case["options"].index("{roundtrip_ids}")
            options[index:index + 1] = values["roundtrip_ids"].split(",")
        if args.group == "stable-diffusion-webui-ui" and (case.get("check", "").startswith("gradio_") or case["id"] == "SD-033"):
            options += ["--http-headers", json.dumps({"Cookie": values["gradio_cookie"]})]
        if args.group == "vllm-omni-haru":
            common[-1] = values["haru_config"]
        if args.group == "vllm-omni-bodies-route":
            common[common.index("--backend-port") + 1] = str(proxy_fixture.server_port)
        if "dll_request" in case:
            build = args.hermit.resolve().parent
            request_file = fixture.with_suffix(".jsonl")
            # Runtime fixture expansion must never change the fingerprinted definition.
            request = copy.deepcopy(case["dll_request"])
            if args.group == "dll-live-ollama-push":
                request["body"] = json.loads(values["ollama_push_json"])
            if case.get("check") == "dll_ollama_create":
                request["body"] = {**request["body"], "model": "hermit-probe-" + uuid.uuid4().hex + ":latest"}
            if case.get("check") == "dll_llama_proxy":
                request["path"] = expand(request["path"])
            if case.get("check") == "dll_ollama_blob":
                request["parameters"] = {"digest": values["fixture_digest"]}
                request["data_base64"] = base64.b64encode(fixture.read_bytes()).decode("ascii")
            if case.get("check") in ("dll_sd_gradio", "dll_sd_gradio_status", "dll_gradio_legacy", "dll_gradio_stream"):
                request["headers"] = {"Cookie": values["gradio_cookie"]}
            if case.get("check") == "dll_sd_interrogate":
                request["body"] = {"image": values["fixture_png_base64"], "model": "clip"}
            if case.get("check") == "dll_kobold_interrogate":
                request["media"] = {"fixture.png": values["fixture_png_base64"]}
            if case.get("check") == "dll_kobold_music_transcribe":
                request["body"]["audio_data"] = "data:audio/wav;base64," + base64.b64encode(
                    pathlib.Path(values["music_fixture"]).read_bytes()).decode("ascii")
            if case.get("check") == "dll_gradio_modern" and case["id"] == "SD-015":
                request["parameters"] = {**request["parameters"], "gradio_files": {"0": "fixture.txt"}}
                request["media"] = {"fixture.txt": base64.b64encode(
                    pathlib.Path(values["gradio_modern_fixture"]).read_bytes()).decode("ascii")}
            if case.get("check") == "dll_style_audio":
                request["parameters"] = {"audio_path": values["fixture_file"]}
            if case.get("check") == "dll_vllm_voice_lifecycle":
                # The audio parameter names an entry in media. Preserve the published request fields.
                attach_voice_fixture(request, pathlib.Path(values["speech_wav"]).read_bytes())
            if case.get("check") == "dll_vllm_weight_control":
                request["body"] = {"init_info": {"patch_dir": values["vllm_patch_dir"], "base_version": 0}}
            if case.get("check") == "dll_vllm_adapters":
                request["body"] = {key: expand(value) for key, value in request["body"].items()}
            if case.get("check") == "dll_sd_extra":
                encoded = base64.b64encode(upscale_image.read_bytes()).decode("ascii")
                request["body"] = dict(request["body"])
                if request["action"] == "extra-single-image":
                    request["body"]["image"] = encoded
                else:
                    request["body"]["imageList"] = [{"name": "fixture.png", "data": encoded}]
            if case.get("check") in ("dll_sd_training", "dll_sd_training_setup"):
                request["body"] = {key: expand(value) if isinstance(value, str) else value
                                   for key, value in request["body"].items()}
            if args.group == "dll-live-kobold-image-catalog" and request["operation"] == "image-result":
                seed_file = fixture.with_suffix(".jsonl")
                seed_file.write_text(json.dumps({"backend": "koboldcpp", "operation": "image",
                    "body": {"prompt": "blue square", "width": 256, "height": 256, "steps": 2,
                             "genkey": "hermit-live"}, "parameters": {"http_path": "/sdapi/v1/txt2img"}}) + "\n",
                    encoding="utf-8")
                try:
                    seed = subprocess.run([str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                        str(build / "hermit_library.dll"), str(seed_file), "1", "--host", "127.0.0.1",
                        "--port", str(args.port)], capture_output=True, timeout=300, env=env)
                    if seed.returncode or not seed.stdout:
                        results.append({"id": case["id"], "case_index": case_index, "exit": seed.returncode or 1, "valid": False})
                        continue
                finally:
                    seed_file.unlink(missing_ok=True)
            if case.get("fixture_audio"):
                audio_path = pathlib.Path(values["speech_wav"])
                request["data_base64"] = base64.b64encode(audio_path.read_bytes()).decode("ascii")
                request["filename"] = "speech.wav"
            if case.get("fixture_media_audio"):
                audio_path = pathlib.Path(values["speech_wav"])
                request["media"] = {"speech.wav": base64.b64encode(audio_path.read_bytes()).decode("ascii")}
            if case.get("fixture_media_pcm"):
                request["media"] = {"input.pcm": base64.b64encode(pathlib.Path(values["fixture_pcm"]).read_bytes()).decode("ascii")}
            if case.get("fixture_video_events"):
                request["media"] = {"events.json": base64.b64encode(video_events.read_bytes()).decode("ascii")}
            if case.get("check") in ("dll_vllm_duplex", "dll_vllm_duplex_natural"):
                messages = [json.loads(line.split("=", 1)[1])
                            for line in pathlib.Path(values["haru_config"]).read_text(encoding="utf-8").splitlines()
                            if line.startswith("websocket-send=")]
                request["messages"] = [{"text": json.dumps(event, separators=(",", ":"))} for event in messages]
            if case.get("fixture_media_image"):
                request["media"] = {"fixture.png": base64.b64encode(pathlib.Path(values["fixture_image"]).read_bytes()).decode("ascii")}
            if case.get("fixture_media_upscale"):
                request["media"] = {"fixture.png": base64.b64encode(upscale_image.read_bytes()).decode("ascii")}
                if case.get("check") in ("dll_kobold_batch_unavailable", "dll_kobold_batch_alternate"):
                    request["media"]["second.png"] = request["media"]["fixture.png"]
            if case.get("fixture_media_segment_video"):
                video = pathlib.Path(values["segment_video_single"])
                request["media"] = {"fixture.mp4": base64.b64encode(video.read_bytes()).decode("ascii")}
            if case.get("fixture_media_depth_video"):
                video = pathlib.Path(values["depth_video"])
                request["media"] = {"fixture.mp4": base64.b64encode(video.read_bytes()).decode("ascii")}
            if case.get("fixture_multipart_audio"):
                request["data_base64"] = base64.b64encode(audio_multipart.read_bytes()).decode("ascii")
            if "model" in request:
                request["model"] = expand(request["model"])
            if case.get("check") in ("dll_comfy_lifecycle", "dll_comfy_export", "dll_comfy_content"):
                request["media"] = {"fixture.png": base64.b64encode(pathlib.Path(values["fixture_image"]).read_bytes()).decode("ascii")}
            if "model" in request:
                request["model"] = expand(request["model"])
            if case.get("check") == "dll_model_lifecycle":
                request["body"] = {key: expand(value) for key, value in request["body"].items()}
            if "source" in case and request["operation"] == "derender":
                token_request = {"backend": "vllm", "operation": "token-generation",
                                 "body": {"model": "hermit-live", "token_ids": [1, 2],
                                          "sampling_params": {"max_tokens": 2}, "output_mode": "tokens"}}
                request_file.write_text(json.dumps(token_request) + "\n", encoding="utf-8")
                generated = subprocess.run([str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                    str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1",
                    "--port", str(args.port)], capture_output=True, timeout=120, env=env)
                if generated.returncode:
                    raise RuntimeError("SDK token generation failed")
                token_result = json.loads(generated.stdout)
                request["body"] = ({"generate_responses": [token_result], "completion_request": {"prompt": "Hello"}}
                                   if case["source"] == "completion" else
                                   {"generate_response": token_result, "chat_request": {
                                       "messages": [{"role": "user", "content": "Hello"}]}})
            request_file.write_text(json.dumps(request, ensure_ascii=False) + "\n", encoding="utf-8")
            try:
                arguments = [str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                    str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1",
                    "--port", str(args.port)]
                if case.get("check") in ("dll_stream", "dll_generation_stream", "dll_native_completion_stream", "dll_realtime", "dll_llama_tool_stream", "dll_vllm_openpi", "dll_vllm_video_stream", "dll_vllm_video_output", "dll_vllm_duplex", "dll_vllm_duplex_natural", "dll_cohere_stream") or request["operation"] in ("websocket", "stream") or (
                        request["operation"] == "token-generation" and request.get("body", {}).get("stream") is True):
                    arguments.append("--stream")
                if case.get("check") in ("dll_vllm_video_stream", "dll_vllm_video_output", "dll_vllm_duplex", "dll_vllm_duplex_natural"):
                    arguments.append("--json-lines")
                if request["operation"] == "kc-generation-stream":
                    arguments.append("--stream")
                if request["operation"] == "gradio":
                    arguments.extend(("--stream", "--json-lines"))
                if case.get("check") in ("dll_kobold_admin", "dll_kobold_admin_options"):
                    arguments += ["--key-env", "HERMIT_LIVE_KCPP_ADMINPASSWORD"]
                if case.get("check") == "dll_vllm_image_stream_single_stage":
                    arguments.extend(("--stream", "--discard-chunks"))
                if case.get("check") in ("dll_vllm_speech_sse", "dll_vllm_speech_pcm",
                                          "dll_vllm_speech_audio_wav", "dll_vllm_speech_audio_pcm"):
                    # Check the assembled audio result; callbacks carry transport bytes, including SSE.
                    arguments.append("--discard-chunks")
                try:
                    result = (subprocess.CompletedProcess(arguments, 0, b"", b"")
                          if (case.get("check") == "dll_style_transport" and request["operation"] == "stream") or case.get("check") in ("dll_llama_router_events", "dll_llama_tasks", "dll_vllm_abort_active", "dll_style_editor_synthesis", "dll_sd_gradio_files", "dll_kobold_view") else
                              subprocess.run(arguments, capture_output=True, timeout=case.get("timeout", 300), env=env))
                except subprocess.TimeoutExpired as error:
                    if case.get("check") not in ("dll_vllm_duplex", "dll_vllm_duplex_natural"):
                        raise
                    types = set()
                    for line in (error.stdout or b"").splitlines():
                        try:
                            types.add(json.loads(line).get("type", "unknown"))
                        except (ValueError, AttributeError):
                            pass
                    print(case["id"], "DLL duplex timed out; event types", sorted(types), flush=True)
                    result = subprocess.CompletedProcess(arguments, 1, error.stdout or b"", error.stderr or b"")
                    result.timed_out = True
                if case.get("check") == "dll_style_synthesis_assist":
                    valid = False
                    if result.returncode == 0:
                        try:
                            with wave.open(io.BytesIO(result.stdout), "rb") as audio:
                                valid = (audio.getnchannels() > 0 and audio.getsampwidth() > 0
                                         and audio.getframerate() > 0 and audio.getnframes() > 0
                                         and len(audio.readframes(audio.getnframes())) ==
                                         audio.getnframes() * audio.getnchannels() * audio.getsampwidth())
                        except (wave.Error, EOFError):
                            pass
                    try:
                        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
                        with opener.open(f"http://127.0.0.1:{args.port}/hermit-fixture/synthesis-check", timeout=5) as response:
                            valid &= json.load(response).get("matched") is True
                    except (OSError, ValueError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_style_synthesis_assist"})
                    print(case["id"], "DLL synthesis assist", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_voice_lifecycle":
                    def invoke_voice(item):
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=case.get("timeout", 300), env=env)
                    name = request["parameters"]["voice"]
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    registry_request = {"backend": "vllm", "operation": "voices"}
                    delete_request = {"backend": "vllm", "operation": "voice-delete", "parameters": {"voice": name}}
                    if valid:
                        registry = invoke_voice(registry_request)
                        valid = registry.returncode == 0 and check_sdk_response(registry_request, registry.stdout) and any(
                            item.get("name") == name for item in json.loads(registry.stdout)["uploaded_voices"])
                    if result.returncode == 0:
                        deleted = invoke_voice(delete_request)
                        valid = valid and deleted.returncode == 0 and check_sdk_response(delete_request, deleted.stdout)
                    if valid:
                        registry = invoke_voice(registry_request)
                        valid = registry.returncode == 0 and check_sdk_response(registry_request, registry.stdout) and all(
                            item.get("name") != name for item in json.loads(registry.stdout)["uploaded_voices"])
                    if not valid:
                        print("DLL voice diagnostic", "upload_exit", result.returncode,
                              "upload_status", re.findall(rb"Hermit status \d+, HTTP \d+", result.stderr),
                              "category", [label for label in (b"Invalid request or backend response.",
                                  b"Invalid JSON request or response.", b"Invalid backend response.",
                                  b"Transport or backend failure.") if label in result.stderr],
                              "registry_exit", registry.returncode if 'registry' in locals() else None,
                              "delete_exit", deleted.returncode if 'deleted' in locals() else None, flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_vllm_voice_lifecycle"})
                    print(case["id"], "DLL voice lifecycle", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_abort_active":
                    from urllib import request as http
                    request_id = "hermit-live-" + uuid.uuid4().hex
                    payload = {"request_id": request_id, "token_ids": [1, 2],
                               "sampling_params": {"max_tokens": 1900, "ignore_eos": True},
                               "output_mode": "tokens", "stream": True}
                    source = http.Request(f"http://127.0.0.1:{args.port}/inference/v1/generate",
                        data=json.dumps(payload).encode(), headers={"Content-Type": "application/json"})
                    valid = False
                    try:
                        with http.urlopen(source, timeout=120) as stream:
                            first = stream.readline()
                            if first.startswith(b"data:") and b"[DONE]" not in first:
                                request["parameters"] = {"abort_request_ids": ["generate-tokens-" + request_id],
                                                         "http_path": "/abort_requests"}
                                request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
                                abort = subprocess.run(arguments, capture_output=True, timeout=30, env=env)
                                remaining = stream.read()
                                valid = abort.returncode == 0 and b"data: [DONE]" in remaining and b'"length"' not in remaining
                    except (OSError, subprocess.TimeoutExpired):
                        pass
                    results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                                    "valid": valid, "check": "dll_vllm_abort_active"})
                    print(case["id"], "DLL vLLM active abort", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_llama_proxy":
                    try:
                        payload = json.loads(result.stdout)
                        valid = result.returncode == 0 and payload.get("fixture") is True and payload.get("method") == request["method"]
                        if request["method"] == "POST":
                            valid = valid and payload.get("body") == {"fixture": True}
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_llama_proxy", "path": "/cors-proxy"})
                    print(case["id"], "DLL llama proxy", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_llama_tasks":
                    def task_request(method, path, body=None):
                        item = {"backend": "llama-cpp", "operation": "request", "method": method, "path": path}
                        if body is not None:
                            item["body"] = body
                        task_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(task_args, capture_output=True, timeout=30, env=env)
                        if response.returncode:
                            raise ValueError("Task request failed")
                        return json.loads(response.stdout)
                    task_file = request_file.with_name(request_file.stem + "-task.jsonl")
                    task_args = arguments.copy()
                    task_args[2] = str(task_file)
                    conversation_id = str(uuid.uuid4())
                    request["headers"] = {"X-Conversation-Id": conversation_id}
                    task_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
                    process = subprocess.Popen(task_args + ["--stream"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
                    valid = False
                    task_id = None
                    try:
                        for _ in range(32):
                            line = process.stdout.readline()
                            if line.startswith(b"data:"):
                                task_id = json.loads(line[5:]).get("exec_id")
                                if task_id is not None:
                                    break
                            if not line:
                                break
                        if task_id is None:
                            raise ValueError("Missing task ID")
                        task = task_request("POST", "/tools/tasks", {"conv_id": conversation_id, "from_exec_id": task_id})
                        valid = task.get("id") == task_id and task.get("conv_id") == conversation_id and task.get("status") == "running"
                        if valid:
                            event_request = {"backend": "llama-cpp", "operation": "stream", "method": "GET",
                                             "path": f"/tools/tasks/events?conv_ids={conversation_id}"}
                            event_file = request_file.with_name(request_file.stem + "-events.jsonl")
                            event_file.write_text(json.dumps(event_request) + "\n", encoding="utf-8")
                            event_args = task_args.copy()
                            event_args[2] = str(event_file)
                            events = subprocess.Popen(event_args + ["--stream"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
                            try:
                                snapshot = {}
                                for _ in range(32):
                                    line = events.stdout.readline()
                                    if line.startswith(b"data:"):
                                        snapshot = json.loads(line[5:])
                                        break
                                    if not line:
                                        break
                                valid = snapshot.get("event") == "snapshot" and any(
                                    item.get("id") == task_id and item.get("conv_id") == conversation_id
                                    for item in snapshot.get("tasks", []))
                            finally:
                                events.terminate()
                                events.wait(timeout=10)
                                events.stdout.close()
                                event_file.unlink(missing_ok=True)
                        if valid:
                            output_task = task_request("GET", f"/tools/tasks/output?conv_id={conversation_id}&id={task_id}&from=0")
                            valid = isinstance(output_task.get("output"), str) and type(output_task.get("next")) is int
                    except (ValueError, TypeError):
                        valid = False
                    finally:
                        if task_id is not None:
                            try:
                                stopped = task_request("DELETE", f"/tools/tasks?conv_id={conversation_id}&id={task_id}&from=0")
                                valid = valid and stopped.get("status") == "stopped"
                            except ValueError:
                                valid = False
                        process.terminate()
                        process.wait(timeout=10)
                        process.stdout.close()
                        task_file.unlink(missing_ok=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": 0 if valid else 1, "valid": valid, "check": "dll_llama_tasks"})
                    print(case["id"], "DLL llama tasks", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_info_format":
                    try:
                        payload = json.loads(result.stdout)
                        valid = (result.returncode == 0 and isinstance(payload.get("vllm_config"), str)
                                 and check_sdk_response(request, result.stdout))
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_info_format"})
                    print(case["id"], "DLL vLLM info text", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_basic":
                    valid = result.returncode == 0
                    if case["id"] == "VLLM-014":
                        try:
                            payload = json.loads(result.stdout)
                            valid = valid and isinstance(payload.get("paths"), dict) and "/v1/chat/completions" in payload["paths"]
                        except (ValueError, AttributeError):
                            valid = False
                    else:
                        valid = valid and not result.stdout.strip()
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_basic"})
                    print(case["id"], "DLL vLLM basic", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_alias":
                    try:
                        payload = json.loads(result.stdout)
                        valid = result.returncode == 0 and isinstance(payload, list)
                        if case["id"] == "KC-078":
                            valid = valid and all(isinstance(item.get("title"), str) for item in payload)
                        else:
                            valid = valid and all(isinstance(item.get("name"), str) for item in payload)
                    except (ValueError, AttributeError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_alias", "path": request["path"]})
                    print(case["id"], "DLL Kobold alias", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_extension":
                    try:
                        payload = json.loads(result.stdout)
                        if request["operation"] == "websocket":
                            payload = json.loads(payload["text"])
                        valid = result.returncode == 0 and payload.get("probe") is True
                    except (ValueError, AttributeError, KeyError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_extension"})
                    print(case["id"], "DLL Comfy extension", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_create":
                    destination = request["body"]["model"]
                    def create_followup(operation, action=None, **fields):
                        item = {"backend": "ollama", "operation": operation, **fields}
                        if action:
                            item["action"] = action
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=300, env=env)
                    valid = result.returncode == 0
                    try:
                        valid = valid and check_sdk_response(request, result.stdout)
                        if valid:
                            shown = create_followup("show-model", model=destination)
                            valid = shown.returncode == 0 and check_sdk_response(
                                {"backend": "ollama", "operation": "show-model"}, shown.stdout)
                    finally:
                        deleted = create_followup("model", "delete", body={"model": destination})
                        valid = valid and deleted.returncode == 0
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_create"})
                    print(case["id"], "DLL Ollama create", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_management":
                    try:
                        payload = json.loads(result.stdout)
                        valid = result.returncode == 0
                        if case["id"] == "OLL-016":
                            valid = valid and check_sdk_response(request, result.stdout) and isinstance(payload.get("cloud", {}).get("disabled"), bool)
                        else:
                            vector = payload.get("embedding", [])
                            valid = valid and bool(vector) and all(type(v) in (int, float) for v in vector)
                    except (ValueError, AttributeError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_management"})
                    print(case["id"], "DLL Ollama management", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_edges":
                    if case["id"] == "KC-104":
                        valid = result.returncode != 0 and re.search(rb"HTTP 501\b", result.stderr) is not None
                    else:
                        valid = result.returncode == 0 and not result.stdout
                    results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                                    "valid": valid, "check": "dll_kobold_edges", "path": request["path"]})
                    print(case["id"], "DLL Kobold edge", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_pprof":
                    identity = case["id"]
                    valid = result.returncode == 0 and valid_ollama_pprof(identity, result.stdout)
                    results.append({"id": identity, "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_pprof", "path": request["path"]})
                    print(identity, "DLL Ollama pprof", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_codex":
                    valid = result.returncode == 0
                    try:
                        if request["method"] == "HEAD":
                            valid = valid and not result.stdout
                        else:
                            value = json.loads(result.stdout)
                            valid = valid and value.get("ok") is True
                            if request["path"].endswith("_status"):
                                valid = valid and all(type(value.get(k)) is int and value[k] >= 0
                                    for k in ("ollama_requests", "chatgpt_requests", "upstream_errors"))
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_codex", "path": request["path"]})
                    print(case["id"], "DLL Ollama codex", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_assets":
                    valid = result.returncode == 0 and b"@font-face" in result.stdout
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_assets", "path": request["path"]})
                    print(case["id"], "DLL static asset", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_comfy_agent", "dll_comfy_deploy"):
                    valid = result.returncode == 0
                    try:
                        value = json.loads(result.stdout)
                        if case["id"] == "CU-020":
                            valid = valid and isinstance(value, dict) and all(type(value.get(k)) is int for k in ("custom_nodes", "models"))
                        elif case["id"] == "CU-021":
                            valid = valid and isinstance(value, dict) and bool(value.get("user_id"))
                        else:
                            valid = valid and isinstance(value, (list, dict))
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"], "path": request["path"]})
                    print(case["id"], "DLL Comfy integration", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_style_transport":
                    if request["operation"] == "stream":
                        result = subprocess.run(arguments + ["--stream"] if "--stream" not in arguments else arguments, capture_output=True, timeout=120, env=env)
                    valid = result.returncode == 0
                    try:
                        if request["operation"] == "stream":
                            events = [json.loads(line[5:].strip()) for line in result.stdout.decode().splitlines() if line.startswith("data:")]
                            valid = valid and events == [{"probe": True}]
                        else:
                            value = json.loads(result.stdout)
                            if request["operation"] == "websocket":
                                value = json.loads(value["text"])
                            valid = valid and value == {"probe": True}
                    except (ValueError, KeyError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_style_transport", "path": request["path"]})
                    print(case["id"], "DLL extension transport", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_view":
                    valid = False
                    try:
                        identity = case["id"]
                        if identity == "KC-056":
                            request["content_type"] = "multipart/form-data; boundary=hermit-fixture"
                            request["data_base64"] = base64.b64encode(multipart.read_bytes()).decode()
                        request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=600, env=env)
                        valid = response.returncode == 0
                        if identity == "KC-057":
                            valid = valid and response.stdout.startswith(b"\x89PNG\r\n\x1a\n")
                        elif identity == "KC-017":
                            valid = valid and bool(response.stdout)
                        else:
                            value = json.loads(response.stdout) if response.stdout else None
                            valid = valid and isinstance(value, (dict, list, str))
                            if identity == "KC-055":
                                valid = valid and bool(value.get("prompt_id"))
                    except (ValueError, OSError, AttributeError, subprocess.TimeoutExpired):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                                    "valid": valid, "check": "dll_kobold_view", "path": request["path"]})
                    print(case["id"], "DLL Kobold route", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_legacy_voice":
                    valid = (result.returncode == 0 and len(result.stdout) >= 12
                             and result.stdout[:4] == b"RIFF" and result.stdout[8:12] == b"WAVE") or (
                        result.returncode != 0 and re.search(rb"HTTP (404|405|501)\b", result.stderr) is not None)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_legacy_voice", "path": "/voice/vits"})
                    continue
                if case.get("check") == "dll_kobold_completion":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                        if case["id"] == "KC-009":
                            valid = valid and validate_kobold_native_route("KC-009", value)
                        else:
                            valid = valid and any(isinstance(c.get("message", {}).get("content"), str)
                                                  for c in value.get("choices", []))
                    except (ValueError, AttributeError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_completion"})
                    continue
                if case.get("check") in ("dll_kobold_model_list", "dll_kobold_native_conversation"):
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                        if case["id"] == "KC-042":
                            valid = valid and bool(value.get("data")) and validate_kobold_native_route("KC-042", value)
                        else:
                            valid = valid and validate_kobold_native_route(case["id"], value)
                    except (ValueError, AttributeError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                      **({"timed_out": True} if getattr(result, "timed_out", False) else {}),
                                    "valid": valid, "check": case["check"]})
                    continue
                if case.get("check") == "dll_kobold_native_route":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and validate_kobold_native_route(case["id"], value)
                    except (ValueError, AttributeError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_native_route"})
                    continue
                if case.get("check") == "dll_kobold_responses":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and isinstance(value.get("id"), str) and isinstance(value.get("output"), list) and check_sdk_response(request, result.stdout)
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_responses"})
                    continue
                if case.get("check") == "dll_kobold_batch_alternate":
                    try:
                        images = json.loads(result.stdout)
                        valid = result.returncode == 0 and isinstance(images, list) and len(images) == 2
                        if valid:
                            for item in images:
                                data = base64.b64decode(item["data_base64"], validate=True)
                                valid = valid and item["content_type"].startswith("image/") and data.startswith(bytes.fromhex("89504e470d0a1a0a")) and len(data) > 33
                    except (ValueError, TypeError, KeyError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_batch_alternate"})
                    continue
                if case.get("check") == "dll_kobold_batch_unavailable":
                    valid = result.returncode != 0 and b"HTTP 404" in result.stderr
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_batch_unavailable"})
                    print(case["id"], "DLL Kobold unavailable batch", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_vllm_fault_status", "dll_vllm_fault_ack"):
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                        if case["check"] == "dll_vllm_fault_status":
                            valid = valid and value.get("schema_version") == 1 and value.get("total_engines") == len(value.get("engines", [])) and bool(value.get("engines"))
                        else:
                            valid = valid and value.get("request_id") == "hermit-live-retry" and bool(value.get("message"))
                    except (ValueError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], "DLL vLLM fault router", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_signed_out":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and isinstance(value.get("error"), str) and isinstance(value.get("signin_url"), str)
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_signed_out"})
                    print(case["id"], "DLL Ollama signed out", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_shutdown":
                    valid = False
                    deadline = time.monotonic() + 20
                    while result.returncode == 0 and time.monotonic() < deadline:
                        connection = HTTPConnection("127.0.0.1", args.port, timeout=2)
                        try:
                            connection.request("GET", "/api/v1/model")
                            connection.getresponse()
                        except OSError:
                            valid = True
                            break
                        finally:
                            connection.close()
                        time.sleep(0.25)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_shutdown"})
                    print(case["id"], "DLL Kobold shutdown", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("kobold_mcp_initialize", "kobold_mcp_real_list", "kobold_mcp_real_call"):
                    try:
                        response = json.loads(result.stdout)
                        value = response.get("result", {})
                        valid = result.returncode == 0 and response.get("jsonrpc") == "2.0" and check_sdk_response(request, result.stdout)
                        if case["check"] == "kobold_mcp_initialize":
                            valid = valid and response.get("id") == 1 and isinstance(value.get("protocolVersion"), str) and isinstance(value.get("capabilities"), dict) and isinstance(value.get("serverInfo", {}).get("name"), str)
                        elif case["check"] == "kobold_mcp_real_list":
                            valid = valid and response.get("id") == 2 and any(tool.get("name", "").endswith("echo") and isinstance(tool.get("inputSchema"), dict) for tool in value.get("tools", []))
                        else:
                            valid = valid and response.get("id") == 3 and value.get("isError") is not True and any(item.get("text") == "Echo: hermit-probe" for item in value.get("content", []))
                    except (ValueError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], "DLL Kobold MCP", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_native_stream":
                    valid = result.returncode == 0 and validate_sdk_stream(request, result.stdout)
                    if valid:
                        cancel = subprocess.run(arguments + ["--cancel"], capture_output=True,
                                                timeout=case.get("timeout", 300), env=env)
                        valid = cancel.returncode == 0 and bool(cancel.stdout)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_native_stream"})
                    print(case["id"], "DLL Kobold native stream", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_web":
                    try:
                        valid = result.returncode == 0 and isinstance(json.loads(result.stdout), list)
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_web"})
                    print(case["id"], "DLL Kobold web", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_gradio_stream":
                    try:
                        events = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
                        files = [base64.b64decode(event["data_base64"], validate=True)
                                 for event in events if isinstance(event, dict) and "data_base64" in event]
                        valid = result.returncode == 0 and b"RIFFhermit-stream-audio" in files and any(
                            isinstance(event, dict) and event.get("msg") == "process_completed" for event in events)
                        if not valid:
                            print(case["id"], "stream event categories", [event.get("msg", "file") for event in events
                                  if isinstance(event, dict)], "file sizes", [len(data) for data in files], flush=True)
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_gradio_stream"})
                    print(case["id"], "DLL Gradio stream", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_gradio_legacy":
                    try:
                        events = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
                        valid = (result.returncode == 0 and any(isinstance(event, dict)
                                 and event.get("msg") == "process_completed"
                                 and isinstance(event.get("output", {}).get("data"), list) for event in events))
                    except (ValueError, AttributeError):
                        valid = False
                    if not valid:
                        print(case["id"], "legacy diagnostic", result.returncode, "bytes", len(result.stdout),
                              "event types", [event.get("msg") for event in locals().get("events", []) if isinstance(event, dict)],
                              "status", re.findall(rb"Hermit status \d+, HTTP \d+", result.stderr), flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_gradio_legacy"})
                    print(case["id"], "DLL legacy Gradio", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_kobold_music", "dll_kobold_music_transcribe", "dll_kobold_interrogate"):
                    valid = False
                    try:
                        if case["check"] == "dll_kobold_music":
                            plan = json.loads(result.stdout)
                            valid = result.returncode == 0 and isinstance(plan, dict) and bool(plan)
                            if valid:
                                valid = check_sdk_response(request, result.stdout)
                            if valid:
                                generated_request = {"backend": "koboldcpp", "operation": "music", "body": plan}
                                request_file.write_text(json.dumps(generated_request) + "\n", encoding="utf-8")
                                generated = subprocess.run(arguments, capture_output=True, timeout=1250, env=env)
                                node = shutil.which("node")
                                root = pathlib.Path(__file__).resolve().parent.parent
                                envelope = json.dumps({"request": generated_request,
                                    "data_base64": base64.b64encode(generated.stdout).decode("ascii")}).encode("utf-8")
                                valid = generated.returncode == 0 and bool(node) and subprocess.run(
                                    [node, str(root / "library/validate.cjs"), "--bytes"], input=envelope,
                                    capture_output=True, timeout=30).returncode == 0
                        elif case["check"] == "dll_kobold_interrogate":
                            valid = result.returncode == 0 and bool(result.stdout.strip())
                        else:
                            value = json.loads(result.stdout)
                            valid = (result.returncode == 0 and isinstance(value, dict) and isinstance(value.get("text"), str)
                                     and isinstance(value.get("abc"), str) and bool(value["abc"].strip()))
                    except (ValueError, OSError, subprocess.TimeoutExpired):
                        valid = False
                    if not valid:
                        print(case["id"], "DLL media diagnostic", "exit", result.returncode,
                              "stdout_bytes", len(result.stdout), "stderr_bytes", len(result.stderr),
                              "status", re.findall(rb"Hermit status \d+, HTTP \d+", result.stderr), flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], "DLL Kobold media", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_gradio_modern":
                    try:
                        events = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
                        files = [base64.b64decode(event["data_base64"], validate=True)
                                 for event in events if isinstance(event, dict) and "data_base64" in event]
                        completed = any(isinstance(event, list) for event in events)
                        valid = result.returncode == 0 and completed and (
                            files == [b"hermit modern fixture"] if case["id"] != "SD-027" else not files)
                    except (ValueError, KeyError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_gradio_modern"})
                    print(case["id"], "DLL modern Gradio", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_gradio_status":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and (
                            isinstance(value, bool) if case["id"] == "SD-014" else
                            isinstance(value, dict) and isinstance(value.get("success"), bool) if case["id"] == "SD-034" else
                            isinstance(value, dict) and isinstance(value.get("queue_size"), int)
                            and isinstance(value.get("queue_eta"), (int, float)))
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_gradio_status"})
                    print(case["id"], "DLL Gradio status", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_interrogate":
                    try:
                        caption = json.loads(result.stdout).get("caption")
                        valid = result.returncode == 0 and isinstance(caption, str) and bool(caption.strip()) and "<error>" not in caption
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_interrogate"})
                    print(case["id"], "DLL interrogation", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_gradio_files":
                    from urllib.parse import quote
                    valid = False
                    try:
                        identity = case["id"]
                        if identity == "SD-039":
                            request.update({"content_type": "application/x-www-form-urlencoded",
                                "data_base64": base64.b64encode(b"username=hermit-probe&password=local-fixture").decode()})
                        elif identity == "SD-030":
                            request.update({"content_type": "multipart/form-data; boundary=hermit-fixture",
                                "headers": {"Cookie": values["gradio_cookie"]}})
                            upload_bytes = (b'--hermit-fixture\r\nContent-Disposition: form-data; name="files"; filename="fixture.png"\r\n'
                                         b'Content-Type: image/png\r\n\r\n' + image.read_bytes() + b'\r\n--hermit-fixture--\r\n')
                            request["data_base64"] = base64.b64encode(upload_bytes).decode()
                        else:
                            request.update({"path": "/file=" + quote(uploaded_path, safe=""),
                                            "headers": {"Cookie": values["gradio_cookie"]}})
                        request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                        valid = response.returncode == 0
                        if identity == "SD-030" and valid:
                            paths = json.loads(response.stdout)
                            valid = isinstance(paths, list) and len(paths) == 1 and isinstance(paths[0], str)
                            if valid:
                                uploaded_path = paths[0]
                        elif identity == "SD-040":
                            if not valid or response.stdout != image.read_bytes():
                                print("DLL file response", response.returncode, "bytes", len(response.stdout), "expected", image.stat().st_size, flush=True)
                            valid = valid and response.stdout == image.read_bytes()
                        elif identity == "SD-039":
                            valid = valid and bool(response.stdout)
                    except (ValueError, OSError, subprocess.TimeoutExpired, UnboundLocalError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                                    "valid": valid, "check": "dll_sd_gradio_files"})
                    print(case["id"], "DLL Gradio files", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_gradio":
                    valid = result.returncode == 0
                    try:
                        identity = case["id"]
                        value = json.loads(result.stdout) if result.stdout else None
                        if identity == "SD-029":
                            valid = valid and isinstance(value, dict) and isinstance(value.get("components"), list) and isinstance(value.get("dependencies"), list)
                        elif identity == "SD-035":
                            valid = valid and value == "hermit-probe"
                        elif identity == "SD-036":
                            valid = valid and value is None
                        elif identity == "SD-037":
                            valid = valid and isinstance(value, dict) and value.get("user") == "hermit-probe" and bool(value.get("token"))
                        elif identity == "SD-038":
                            valid = valid and isinstance(value, dict) and type(value.get("app_id")) is int
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_gradio", "path": request["path"]})
                    print(case["id"], "DLL Gradio", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_style_editor_synthesis":
                    valid = False
                    audio_exit = 1
                    try:
                        g2p = {"backend": "style-bert-vits2", "operation": "request", "method": "POST",
                               "path": "/api/g2p", "body": {"text": "こんにちは。"}}
                        request_file.write_text(json.dumps(g2p) + "\n", encoding="utf-8")
                        tones = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                        if tones.returncode == 0:
                            mora = json.loads(tones.stdout)
                            if isinstance(mora, list) and mora:
                                line = {"model": "jvnv-F1-jp", "modelFile": values["style_model_file"],
                                        "text": "こんにちは。", "moraToneList": mora}
                                request["body"] = {"lines": [{**line, "silenceAfter": 0.5}, line]} if case["id"] == "SB-011" else line
                                request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
                                audio = subprocess.run(arguments, capture_output=True, timeout=600, env=env)
                                audio_exit = audio.returncode
                                valid = audio.returncode == 0 and valid_style_editor_audio(audio.stdout, case["id"] == "SB-011")
                    except (ValueError, OSError, subprocess.TimeoutExpired):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_style_editor_synthesis"})
                    print(case["id"], "DLL Style editor synthesis", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_style_refresh", "dll_style_audio"):
                    if case["check"] == "dll_style_audio":
                        valid = result.returncode == 0 and result.stdout[:4] == b"RIFF" and result.stdout[8:12] == b"WAVE" and len(result.stdout) > 44
                    else:
                        try:
                            valid = result.returncode == 0 and isinstance(json.loads(result.stdout), dict)
                        except ValueError:
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], "DLL Style runtime", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_style_editor":
                    valid = result.returncode == 0
                    try:
                        identity = case["id"]
                        if identity in ("SB-018", "SB-019"):
                            valid = valid and (b"swagger" if identity == "SB-018" else b"redoc") in result.stdout.lower()
                        else:
                            payload = json.loads(result.stdout)
                            if identity in ("SB-007", "SB-008", "SB-015", "SB-009", "SB-013"):
                                valid = valid and check_sdk_response(request, result.stdout)
                            if identity == "SB-006":
                                valid = valid and isinstance(payload.get("paths"), dict) and "/api/g2p" in payload["paths"] and "/api/user_dict" in payload["paths"]
                            elif identity == "SB-007":
                                valid = valid and isinstance(payload, (str, dict)) and bool(payload)
                            elif identity == "SB-008":
                                valid = valid and isinstance(payload, list) and bool(payload) and all(
                                    isinstance(item.get("mora"), str) and isinstance(item.get("tone"), int) for item in payload)
                            elif identity == "SB-015":
                                valid = valid and isinstance(payload, str) and bool(payload)
                            elif identity == "SB-009":
                                valid = valid and isinstance(payload, list)
                            elif identity == "SB-013":
                                word_id = payload["uuid"]
                                valid = valid and bool(re.fullmatch(r"[0-9a-f-]{36}", word_id))
                                def editor_request(method, path, body=None):
                                    item = {"backend": "style-bert-vits2", "operation": "request", "method": method, "path": path}
                                    if body is not None:
                                        item["body"] = body
                                    request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                                    response = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                                    if response.returncode:
                                        raise ValueError("Editor request failed")
                                    if not check_sdk_response(item, response.stdout):
                                        raise ValueError("Editor response contract failed")
                                    return json.loads(response.stdout)
                                try:
                                    listed = editor_request("GET", "/api/user_dict")
                                    updated = editor_request("PUT", "/api/user_dict_word/" + word_id,
                                        {"surface": "検証語", "pronunciation": "ケンショウゴ", "accent_type": 1})
                                    listed_after = editor_request("GET", "/api/user_dict")
                                    valid = valid and word_id in listed and updated.get("uuid") == word_id and listed_after[word_id]["accent_type"] == 1
                                finally:
                                    deleted = editor_request("DELETE", "/api/user_dict_word/" + word_id)
                                valid = valid and deleted.get("uuid") == word_id and word_id not in editor_request("GET", "/api/user_dict")
                    except (ValueError, KeyError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "related_ids": case.get("related_ids", []), "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_style_editor"})
                    print(case["id"], "DLL Style editor", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_metadata":
                    valid = False
                    if result.returncode == 0:
                        try:
                            value = json.loads(result.stdout)
                            operation = request["operation"]
                            valid = (isinstance(value, dict) and
                                     (operation == "show-model" or
                                      operation == "running-models" and isinstance(value.get("models"), list)
                                      and all(isinstance(item, dict) for item in value["models"]) or
                                      operation == "version" and isinstance(value.get("version"), str)
                                      and bool(value["version"])) and check_sdk_response(request, result.stdout))
                        except (ValueError, TypeError, AttributeError):
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_metadata"})
                    print(case["id"], "DLL Kobold metadata", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_info":
                    try:
                        payload = json.loads(result.stdout)
                        valid = result.returncode == 0 and isinstance(payload, (dict, list))
                        if case["id"] in ("KC-080", "KC-081", "KC-086"):
                            valid = valid and isinstance(payload.get("value"), (int, float))
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_info"})
                    print(case["id"], "DLL Kobold info", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_tg_options":
                    try:
                        valid = result.returncode == 0 and json.loads(result.stdout) == "OK"
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_tg_options", "path": "/"})
                    print(case["id"], "DLL TextGen options", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_utility":
                    valid = result.returncode == 0 and bool(result.stdout.strip())
                    try:
                        identity = case["id"]
                        if identity in ("KC-014", "KC-095", "KC-098", "KC-099", "KC-101", "KC-102"):
                            valid = valid and b"<html" in result.stdout.lower()
                        elif identity in ("KC-096", "KC-100"):
                            valid = valid and bool(result.stdout.strip())
                        else:
                            payload = json.loads(result.stdout)
                            if identity == "KC-076":
                                valid = valid and isinstance(payload.get("system"), dict) and isinstance(payload.get("devices"), list)
                            elif identity == "KC-077":
                                valid = valid and isinstance(payload, dict) and bool(payload) and all(isinstance(n, dict) for n in payload.values())
                            elif identity == "KC-106":
                                seqs = payload.get("data", payload).get("seqs")
                                valid = valid and isinstance(seqs, list) and bool(seqs) and all(isinstance(s, str) for s in seqs)
                            else:
                                valid = valid and isinstance(payload, (dict, list))
                    except (ValueError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_utility", "path": request["path"]})
                    print(case["id"], "DLL Kobold utility", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_plugin":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and value.get("fixture") is True
                        if request["method"] == "POST":
                            valid = valid and value.get("body") == {"probe": True} and value.get("query") == "live" and value.get("header") == "live"
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_plugin", "path": request["path"]})
                    print(case["id"], "DLL vLLM plugin", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_elastic":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and isinstance(value, dict) and (
                            isinstance(value.get("is_scaling_elastic_ep"), bool) if case["id"] == "VLLM-093"
                            else isinstance(value.get("message"), str))
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_elastic"})
                    print(case["id"], "DLL elastic", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_draft_control":
                    try:
                        value = json.loads(result.stdout) if result.stdout.strip() else None
                        valid = result.returncode == 0 and (value is None or isinstance(value, (dict, str)))
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_draft_control"})
                    print(case["id"], "DLL draft control", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_weight_control":
                    valid = result.returncode == 0
                    def weight_action(action, body=None):
                        item = {"backend": "vllm", "operation": "server-action", "action": action}
                        if body is not None:
                            item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=300, env=env)
                    try:
                        for action, body in [
                            ("start-weight-update", None),
                            ("update-weights", {"update_info": {"version": 1}}),
                            ("finish-weight-update", {"weight_version": "hermit-live"}),
                            ("set-weight-version", {"new_version": "hermit-live-2"}),
                        ]:
                            if not valid:
                                break
                            response = weight_action(action, body)
                            valid = response.returncode == 0
                            if action == "set-weight-version" and valid:
                                value = json.loads(response.stdout)
                                valid = value.get("success") is True and value.get("new_version") == "hermit-live-2"
                    except (ValueError, OSError, subprocess.TimeoutExpired):
                        valid = False
                    finally:
                        stopped = weight_action("shutdown-weight-transfer")
                        valid = valid and stopped.returncode == 0
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_vllm_weight_control"})
                    print(case["id"], "DLL vLLM weight control", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_checkpoint":
                    valid = result.returncode == 0
                    def checkpoint_action(action):
                        item = {"backend": "vllm", "operation": "server-action", "action": action}
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=600, env=env)
                    try:
                        if valid:
                            valid = isinstance(json.loads(result.stdout).get("state"), str)
                        deadline = time.monotonic() + 120
                        while valid and time.monotonic() < deadline:
                            status = checkpoint_action("checkpoint-status")
                            if status.returncode:
                                valid = False
                                break
                            state = json.loads(status.stdout).get("state")
                            if state == "prepared": break
                            if state == "failed":
                                valid = False
                                break
                            time.sleep(1)
                        else:
                            valid = False
                    except (ValueError, AttributeError):
                        valid = False
                    finally:
                        restored = checkpoint_action("checkpoint-restore")
                    valid = valid and restored.returncode == 0 and isinstance(json.loads(restored.stdout).get("state"), str)
                    results.append({"id": case["id"], "related_ids": ["VLLM-088", "VLLM-089"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_vllm_checkpoint"})
                    print(case["id"], "DLL vLLM checkpoint", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_control_extra":
                    valid = result.returncode == 0
                    if case["id"] == "VLLM-066":
                        valid = valid and b"# HELP" in result.stdout and b"vllm:" in result.stdout
                    elif case["id"] == "VLLM-065":
                        valid = valid and not result.stdout
                    elif case["id"] in ("VLLM-028", "VLLM-029"):
                        try:
                            value = json.loads(result.stdout)
                            valid = valid and (valid_vllm_abort_response(value)
                                if case["id"] == "VLLM-028" else isinstance(value.get("success"), bool))
                        except (ValueError, AttributeError):
                            valid = False
                    else:
                        if result.stdout:
                            try:
                                value = json.loads(result.stdout)
                                valid = valid and isinstance(value, (dict, str, bool, type(None)))
                            except ValueError:
                                valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_control_extra",
                                    **({"path": request["path"]} if "path" in request else {})})
                    print(case["id"], "DLL vLLM control", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_profile":
                    valid = result.returncode == 0
                    item = {"backend": "vllm", "operation": "server-action", "action": "stop-profile"}
                    request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                    stopped = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                    valid = valid and stopped.returncode == 0
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_vllm_profile"})
                    print(case["id"], "DLL vLLM profile", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_docs":
                    valid = result.returncode == 0
                    if request["method"] == "HEAD":
                        valid = valid and not result.stdout
                    else:
                        markers = {"VLLM-075": b"swagger", "VLLM-076": b"redoc", "VLLM-110": b"oauth"}
                        valid = valid and b"<html" in result.stdout.lower() and markers[case["id"]] in result.stdout.lower()
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_docs", "path": request["path"]})
                    print(case["id"], "DLL vLLM docs", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_transfer":
                    valid = result.returncode == 0
                    try:
                        valid = valid and json.loads(result.stdout).get("status") == "success"
                        if valid and case["id"] == "OLL-034":
                            from urllib import request as http
                            import ssl
                            context = ssl.create_default_context(cafile=str(root / ".tools/live-backends/oci-registry/localhost.crt"))
                            opener = http.build_opener(http.ProxyHandler({}), http.HTTPSHandler(context=context))
                            base = f"https://127.0.0.1:{registry_port}/v2/library/hermit-live"
                            with opener.open(base + "/manifests/latest", timeout=30) as response:
                                manifest = json.load(response)
                            valid = bool(manifest.get("layers"))
                            for layer in [manifest["config"], *manifest["layers"]]:
                                with opener.open(http.Request(base + "/blobs/" + layer["digest"], method="HEAD"), timeout=30) as response:
                                    valid = valid and response.status == 200 and int(response.headers["Content-Length"]) == layer["size"]
                    except (ValueError, KeyError, OSError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_transfer"})
                    print(case["id"], "DLL Ollama transfer", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_create":
                    valid = result.returncode == 0
                    try:
                        value = json.loads(result.stdout)
                        valid = valid and isinstance(value, dict) and isinstance(value.get("info"), str) and bool(value["info"])
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_create"})
                    print(case["id"], "DLL SD create", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_runtime":
                    valid = result.returncode == 0
                    try:
                        value = json.loads(result.stdout)
                        if case["id"] in ("SD-022", "SD-023", "SD-054", "SD-055"):
                            valid = valid and value in (None, {}, "")
                        elif case["id"] == "SD-061":
                            valid = valid and value == {}
                        else:
                            valid = valid and isinstance(value, (dict, str)) and bool(value)
                    except (ValueError, TypeError):
                        valid = valid and not result.stdout.strip() and case["id"] in ("SD-022", "SD-023", "SD-054", "SD-055")
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_runtime"})
                    print(case["id"], "DLL SD runtime", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_management":
                    valid = result.returncode == 0
                    try:
                        if case["id"] in ("SD-025", "SD-026"):
                            valid = valid and b"<html" in result.stdout.lower() and b"redoc" in result.stdout.lower() if case["id"] == "SD-026" else valid and b"swagger" in result.stdout.lower()
                        elif case["id"] in ("SD-006", "SD-017", "SD-018"):
                            valid = valid and result.stdout.strip() in (b"", b"null", b"{}")
                            if not valid:
                                print(case["id"], "response size", len(result.stdout), "exit", result.returncode, flush=True)
                        elif case["id"] == "SD-011":
                            payload = json.loads(result.stdout)
                            valid = valid and isinstance(payload, list) and bool(payload) and all(
                                isinstance(item.get("name"), str) and isinstance(item.get("label"), str) for item in payload)
                        else:
                            payload = json.loads(result.stdout)
                            valid = valid and isinstance(payload, dict)
                            if case["id"] == "SD-012":
                                valid = valid and isinstance(payload.get("paths"), dict) and "/sdapi/v1/txt2img" in payload["paths"]
                            elif case["id"] == "SD-024":
                                valid = valid and isinstance(payload.get("completed"), bool) and isinstance(payload.get("active"), bool)
                            elif case["id"] == "SD-010":
                                valid = valid and isinstance(payload.get("tasks"), list) and payload.get("size") == len(payload["tasks"])
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_management"})
                    print(case["id"], "DLL SD management", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_blob":
                    def blob_check():
                        item = {"backend": "ollama", "operation": "blob-check",
                                "parameters": {"digest": values["fixture_digest"]}}
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                        return response.returncode == 0 and json.loads(response.stdout).get("exists") is True
                    try:
                        valid = result.returncode == 0 and result.stdout in (b"created", b"exists") and blob_check()
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_ollama_blob"})
                    print(case["id"], "DLL Ollama blob", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_health":
                    valid = result.returncode == 0 and (result.stdout == b"Ollama is running"
                        if case["id"] == "OLL-027" else not result.stdout)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_health"})
                    print(case["id"], "DLL Ollama health", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_openai":
                    valid = result.returncode == 0
                    try:
                        payload = json.loads(result.stdout)
                        if case["id"] == "OLL-006":
                            valid = valid and payload.get("object") == "list" and any(
                                model.get("id") == "qwen2.5vl:7b" for model in payload.get("data", []))
                        else:
                            choices = payload.get("choices", [])
                            valid = valid and bool(choices) and isinstance(payload.get("usage"), dict)
                            if case["id"] == "OLL-011":
                                valid = valid and isinstance(choices[0].get("text"), str)
                            else:
                                valid = valid and isinstance(choices[0].get("message", {}).get("content"), str)
                    except (ValueError, TypeError, IndexError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_openai", "path": request["path"]})
                    print(case["id"], "DLL Ollama OpenAI", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_static":
                    valid = result.returncode == 0
                    try:
                        marker = {"CU-082": b"{}", "CU-083": b"<html", "CU-084": b"export",
                                  "CU-085": b"nodes", "CU-086": b"#", "CU-087": b"<html"}.get(case["id"])
                        if case["id"] == "CU-079":
                            payload = json.loads(result.stdout)
                            valid = valid and isinstance(payload, list) and bool(payload) and all(
                                isinstance(path, str) and path.startswith("/extensions/") for path in payload)
                        elif marker:
                            valid = valid and marker in result.stdout.lower()
                            if case["id"] == "CU-085":
                                valid = valid and isinstance(json.loads(result.stdout).get("nodes"), list)
                        else:
                            valid = valid and not result.stdout
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_static",
                                    **({"path": request["path"]} if request["operation"] == "request" else {})})
                    print(case["id"], "DLL Comfy static", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_model_catalog":
                    valid = result.returncode == 0
                    try:
                        payload = json.loads(result.stdout)
                        if request["action"] == "object-info":
                            valid = valid and "EmptyImage" in payload and isinstance(payload["EmptyImage"], dict)
                        else:
                            valid = valid and isinstance(payload, list) and "hermit.safetensors" in payload
                        valid = valid and check_sdk_response(request, result.stdout)
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_model_catalog"})
                    print(case["id"], "DLL Comfy model catalog", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_settings":
                    valid = result.returncode == 0 and not result.stdout.strip()
                    def setting_request(action, body=None):
                        item = {"backend": "comfyui", "operation": "comfy", "action": action,
                                "parameters": {"setting_id": "hermit.live"}}
                        if body is not None:
                            item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                    try:
                        before = setting_request("settings-get")
                        valid = valid and before.returncode == 0 and json.loads(before.stdout) == "initial"
                        updated = setting_request("settings-set", "updated")
                        after = setting_request("settings-get")
                        valid = valid and updated.returncode == 0 and not updated.stdout.strip() and after.returncode == 0 and json.loads(after.stdout) == "updated"
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_comfy_settings"})
                    print(case["id"], "DLL Comfy settings", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_upload_view":
                    valid = result.returncode == 0
                    try:
                        uploaded = json.loads(result.stdout) if valid else {}
                        name = uploaded.get("name")
                        valid = isinstance(name, str) and bool(name) and bool(check_sdk_response(request, result.stdout))
                        if valid:
                            mask = {"backend": "comfyui", "operation": "comfy", "action": "upload-mask",
                                    "parameters": {"upload": "fixture.png"}, "media": request["media"],
                                    "body": {"original_ref": {"filename": name, "subfolder": uploaded.get("subfolder", ""), "type": "input"}}}
                            request_file.write_text(json.dumps(mask) + "\n", encoding="utf-8")
                            masked = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                            valid = masked.returncode == 0 and check_sdk_response(mask, masked.stdout)
                        if valid:
                            view = {"backend": "comfyui", "operation": "comfy", "action": "view",
                                    "body": {"filename": name, "type": "input", "subfolder": uploaded.get("subfolder", "")}}
                            request_file.write_text(json.dumps(view) + "\n", encoding="utf-8")
                            viewed = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                            valid = viewed.returncode == 0 and viewed.stdout == pathlib.Path(values["fixture_image"]).read_bytes()
                    except (ValueError, KeyError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_comfy_upload_view"})
                    print(case["id"], "DLL Comfy upload/view", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_userdata":
                    valid = result.returncode == 0
                    def userdata(action, path, destination=None):
                        parameters = {"userdata_path": path}
                        if destination:
                            parameters["userdata_destination"] = destination
                        item = {"backend": "comfyui", "operation": "comfy", "action": action, "parameters": parameters}
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                    original, moved = "hermit-probe/fixture.txt", "hermit-probe/moved.txt"
                    try:
                        if valid:
                            fetched = userdata("userdata-get", original)
                            valid = fetched.returncode == 0 and fetched.stdout == b"hello"
                        if valid:
                            moved_result = userdata("userdata-move", original, moved)
                            fetched = userdata("userdata-get", moved)
                            valid = moved_result.returncode == 0 and fetched.returncode == 0 and fetched.stdout == b"hello"
                        if valid:
                            listing = {"backend": "comfyui", "operation": "comfy", "action": "userdata-list",
                                       "body": {"dir": "hermit-probe"}}
                            request_file.write_text(json.dumps(listing) + "\n", encoding="utf-8")
                            listed = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                            valid = listed.returncode == 0 and check_sdk_response(listing, listed.stdout) and b"moved.txt" in listed.stdout
                    finally:
                        deleted = userdata("userdata-delete", moved)
                        userdata("userdata-delete", original)
                    valid = valid and deleted.returncode == 0
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_comfy_userdata"})
                    print(case["id"], "DLL Comfy userdata", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_queue":
                    valid = result.returncode == 0
                    if request["action"] == "history-item":
                        try:
                            valid = valid and isinstance(json.loads(result.stdout), dict) and check_sdk_response(request, result.stdout)
                        except ValueError:
                            valid = False
                    else:
                        valid = valid and not result.stdout.strip()
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_queue"})
                    print(case["id"], "DLL Comfy queue", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_ollama_transcript":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    try:
                        value = json.loads(result.stdout) if valid else {}
                        valid = isinstance(value.get("text"), str) and bool(value["text"].strip())
                    except (ValueError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_ollama_transcript"})
                    print(case["id"], "DLL Ollama transcript", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_controls":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    try:
                        value = json.loads(result.stdout) if valid else None
                        rpc_results = value.get("results") if isinstance(value, dict) else value
                        valid = isinstance(rpc_results, list) and bool(rpc_results) and all(
                            type(item) is bool or isinstance(item, str) and item in ("True", "False", "true", "false") for item in rpc_results)
                        if not valid:
                            print(case["id"], "RPC shape", type(value).__name__,
                                  [type(item).__name__ for item in rpc_results] if isinstance(rpc_results, list) else type(rpc_results).__name__,
                                  "exit", result.returncode, flush=True)
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_controls"})
                    print(case["id"], "DLL collective RPC", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_scale":
                    valid = result.returncode == 0
                    try:
                        if case["id"] == "VLLM-090":
                            valid = valid and not result.stdout
                        else:
                            value = json.loads(result.stdout) if valid else None
                            if case["id"] == "VLLM-033":
                                records = value if isinstance(value, list) else [value]
                                valid = bool(records) and all(isinstance(r, dict) and check_sdk_response(request, json.dumps(r))
                                    and r.get("output_mode") == "tokens" and bool(r.get("choices"))
                                    and all(bool(choice.get("token_ids")) and all(type(t) is int and t >= 0 for t in choice["token_ids"])
                                            for choice in r["choices"]) for r in records)
                            else:
                                valid = isinstance(value, dict) and isinstance(value.get("choices"), list) and bool(value["choices"])
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_scale"})
                    print(case["id"], "DLL scale-out", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_weight_checker":
                    def weight_sdk(body):
                        item = {"backend": "vllm", "operation": "server-action", "action": "weight-checker", "body": body}
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=600, env=env)
                        if response.returncode or not check_sdk_response(item, response.stdout):
                            raise ValueError("Invalid SDK weight checker response")
                        return json.loads(response.stdout)
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    try:
                        baseline = json.loads(result.stdout).get("checksums", {}) if valid else {}
                        valid = bool(baseline) and all(isinstance(v, str) and re.fullmatch(r"[0-9a-fA-F]{64}", v) for v in baseline.values())
                        if valid:
                            matched = weight_sdk({"action": "compare", "baseline": baseline})
                            changed = dict(baseline)
                            key = next(iter(changed))
                            changed[key] = ("0" if changed[key][0] != "0" else "1") + changed[key][1:]
                            mismatched = weight_sdk({"action": "compare", "baseline": changed})
                            valid = matched.get("match") is True and matched.get("mismatches") == [] and mismatched.get("match") is False and mismatched.get("mismatches") == [key]
                        if valid:
                            reset = weight_sdk({"action": "reset"})
                            after = weight_sdk({"action": "compare", "baseline": baseline})
                            valid = reset.get("status") == "reset" and after.get("match") is False and bool(after.get("mismatches"))
                    except (ValueError, KeyError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_weight_checker"})
                    print(case["id"], "DLL weight checker", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_render":
                    try:
                        rendered = json.loads(result.stdout) if result.returncode == 0 else None
                        records = rendered if isinstance(rendered, list) else [rendered]
                        valid = bool(records) and all(isinstance(record, dict) and record and not record.get("error")
                                                      for record in records)
                        if valid:
                            valid = all(isinstance(tokens := record.get("token_ids", record.get("tokens")), list)
                                        and bool(tokens) and all(type(t) is int and t >= 0 for t in tokens) for record in records)
                        if not valid:
                            print(case["id"], "render shape", type(rendered).__name__,
                                  {k: (type(v).__name__, type(v[0]).__name__ if isinstance(v, list) and v else "")
                                   for k, v in rendered.items()} if isinstance(rendered, dict) else "", flush=True)
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_render"})
                    print(case["id"], "DLL render tokens", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_adapters":
                    valid = result.returncode == 0
                    def adapter_request(item):
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=300, env=env)
                    def adapter_action(action, body):
                        response = adapter_request({"backend": "vllm", "operation": "lora", "action": action, "body": body})
                        if response.returncode:
                            return False
                        if action in ("load", "unload"):
                            verb = "added" if action == "load" else "removed"
                            expected = f"Success: LoRA adapter '{body['lora_name']}' {verb} successfully."
                            return response.stdout.decode("utf-8").strip() == expected
                        return True
                    def adapter_present():
                        item = {"backend": "vllm", "operation": "loras"}
                        response = adapter_request(item)
                        if response.returncode or not check_sdk_response(item, response.stdout):
                            raise ValueError("Cannot verify adapter catalog")
                        return any(model.get("id") == request["body"]["lora_name"]
                                   for model in json.loads(response.stdout)["data"])
                    unload_body = {"lora_name": request["body"]["lora_name"]}
                    try:
                        if valid:
                            valid = adapter_present() and adapter_action("unload", unload_body) and not adapter_present()
                        if valid:
                            valid = adapter_action("sagemaker-load", request["body"]) and adapter_present()
                        if valid:
                            valid = adapter_action("sagemaker-unload", unload_body) and not adapter_present()
                    finally:
                        # The isolated server is ours. Check state even if a response
                        # could not be parsed after the server applied a mutation.
                        if adapter_present() and not adapter_action("unload", unload_body):
                            valid = False
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_vllm_adapters"})
                    print(case["id"], "DLL adapter lifecycle", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_pause_lifecycle":
                    def pause_sdk(action, mode=None, clear_cache=True):
                        item = {"backend": "vllm", "operation": "server-action", "action": action}
                        if mode:
                            item["parameters"] = {"pause_mode": mode, "pause_clear_cache": clear_cache}
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                        if response.returncode or not check_sdk_response(item, response.stdout):
                            raise ValueError("Invalid SDK pause response: " + action)
                        return json.loads(response.stdout)
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    try:
                        valid = valid and json.loads(result.stdout).get("is_paused") is False
                        for mode in ("abort", "wait", "keep"):
                            if not valid:
                                break
                            pause_sdk("pause", mode, clear_cache=mode != "keep")
                            try:
                                during = pause_sdk("is-paused")
                            finally:
                                pause_sdk("resume")
                            final = pause_sdk("is-paused")
                            valid = during.get("is_paused") is True and final.get("is_paused") is False
                    except (ValueError, KeyError):
                        valid = False
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_vllm_pause_lifecycle"})
                    print(case["id"], "DLL pause lifecycle", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_sleep_lifecycle":
                    def sdk_server_action(action, parameters=None):
                        item = {"backend": "vllm", "operation": "server-action", "action": action}
                        if parameters:
                            item["parameters"] = parameters
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=600, env=env)
                        if response.returncode or not check_sdk_response(item, response.stdout):
                            raise ValueError("Invalid SDK server response: " + action)
                        return json.loads(response.stdout)
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    try:
                        valid = valid and json.loads(result.stdout).get("is_sleeping") is False
                        if valid:
                            sleeping = sdk_server_action("sleep", {"sleep_level": 0})
                            try:
                                asleep = sdk_server_action("is-sleeping")
                                released = sdk_server_action("release-kv-cache")
                            finally:
                                awake = sdk_server_action("wake-up", {"wake_up_tags": ["kv_cache", "scheduling"]})
                            final = sdk_server_action("is-sleeping")
                            valid = (sleeping.get("status") == "sleeping" and asleep.get("is_sleeping") is True
                                     and released.get("status") == "kv_cache_released" and awake.get("status") == "awake"
                                     and final.get("is_sleeping") is False)
                    except (ValueError, KeyError):
                        valid = False
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_vllm_sleep_lifecycle"})
                    print(case["id"], "DLL sleep lifecycle", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_extra":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    if valid:
                        payload = json.loads(result.stdout)
                        images = payload.get("images", []) if request["action"] == "extra-batch-images" else [payload.get("image", "")]
                        try:
                            decoded = [base64.b64decode(image.split(",")[-1], validate=True) for image in images]
                            valid = len(decoded) == 1 and all(len(png) >= 33 and png.startswith(b"\x89PNG\r\n\x1a\n")
                                     and png[12:16] == b"IHDR" and struct.unpack(">II", png[16:24]) == (64, 64) for png in decoded)
                        except (ValueError, TypeError):
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_png"})
                    print(case["id"], "DLL extra image", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_tg_token_count":
                    value = json.loads(result.stdout) if result.returncode == 0 else {}
                    count = value.get("length") if isinstance(value, dict) else None
                    valid = result.returncode == 0 and type(count) is int and count > 0
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_generic"})
                    continue
                if case.get("check") == "dll_llama_tool_stream":
                    events = [json.loads(line[5:].strip()) for line in result.stdout.decode("utf-8").splitlines() if line.startswith("data:")]
                    valid = (result.returncode == 0 and bool(events) and events[-1].get("done") is True
                             and not events[-1].get("error") and any(event.get("chunk") for event in events)
                             and validate_sdk_stream(request, result.stdout))
                    if valid:
                        cancelled = subprocess.run(arguments[:-1] + ["--cancel"], capture_output=True,
                                                   timeout=case.get("timeout", 300), env=env)
                        valid = cancelled.returncode == 0 and bool(cancelled.stdout)
                    if not valid:
                        print(case["id"], "tool stream exit", result.returncode, "status",
                              re.findall(rb"Hermit status (\d+), HTTP (\d+)", result.stderr),
                              "event fields", [list(event) for event in events], flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_generic_stream_cancel"})
                    continue
                if case.get("check") == "dll_llama_generic":
                    value = json.loads(result.stdout) if result.returncode == 0 else {}
                    if request["path"] == "/props":
                        valid = value.get("success") is True
                    elif request["path"] == "/tools" and request["method"] == "GET":
                        valid = valid_llama_tools_catalog(value)
                    elif request["method"] == "GET":
                        valid = isinstance(value, (list, dict)) and bool(value)
                    else:
                        valid = (isinstance(value, dict) and isinstance(value.get("cwd"), str) and bool(value["cwd"])
                                 and isinstance(value.get("os"), str) and bool(value["os"]) and not value.get("error"))
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_generic"})
                    continue
                if case.get("check") == "dll_comfy_generation":
                    try:
                        payload = result.stdout if result.returncode == 0 else b"[]"
                        files = json.loads(payload)
                    except ValueError:
                        files = []
                    valid = result.returncode == 0 and isinstance(files, list) and len(files) == 1 and check_sdk_response(request, payload)
                    generated_image = b""
                    if valid:
                        try:
                            generated_image = base64.b64decode(files[0]["data_base64"], validate=True)
                            valid = (bool(files[0]["name"]) and len(generated_image) >= 33
                                     and generated_image.startswith(b"\x89PNG\r\n\x1a\n") and generated_image[12:16] == b"IHDR"
                                     and struct.unpack(">II", generated_image[16:24]) == (64, 64))
                        except (KeyError, ValueError, TypeError):
                            valid = False
                    if not valid:
                        print(case["id"], "SDK generation", "exit", result.returncode, "files", len(files),
                              "contract", check_sdk_response(request, payload) if result.returncode == 0 else False,
                              "image_dimensions", struct.unpack(">II", generated_image[16:24])
                              if len(generated_image) >= 24 else None, flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_generation"})
                    continue
                if case.get("check") == "dll_lms_download_job":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    job = json.loads(result.stdout).get("job_id") if valid else None
                    valid = valid and isinstance(job, str) and bool(job)
                    if valid:
                        status_request = {"backend": "lm-studio", "operation": "model", "action": "download-status",
                                          "body": {"job_id": job}}
                        request_file.write_text(json.dumps(status_request) + "\n", encoding="utf-8")
                        status = subprocess.run(arguments, capture_output=True, timeout=300, env=env)
                        valid = status.returncode == 0 and check_sdk_response(status_request, status.stdout)
                        if valid:
                            value = json.loads(status.stdout)
                            valid = value.get("job_id") == job and value.get("status") in ("downloading", "paused", "completed")
                    if not valid:
                        response = json.loads(result.stdout) if result.returncode == 0 and check_sdk_response(request, result.stdout) else {}
                        print(case["id"], "download response status", response.get("status", "unavailable"),
                              "job present", bool(job), flush=True)
                    results.append({"id": case["id"], "related_ids": ["LMS-006"] if valid else [], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_lms_download_job"})
                    print(case["id"], "DLL download job", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_lms_download":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    related = []
                    if valid:
                        download = json.loads(result.stdout)
                        job = download.get("job_id")
                        valid = download.get("status") in ("downloading", "paused", "completed", "already_downloaded")
                        if job:
                            status_request = {"backend": "lm-studio", "operation": "model", "action": "download-status",
                                              "body": {"job_id": job}}
                            request_file.write_text(json.dumps(status_request) + "\n", encoding="utf-8")
                            status = subprocess.run(arguments, capture_output=True, timeout=300, env=env)
                            valid = status.returncode == 0 and check_sdk_response(status_request, status.stdout)
                            if valid:
                                related.append("LMS-006")
                    results.append({"id": case["id"], "related_ids": related, "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_lms_download"})
                    print(case["id"], "DLL download", "passed" if valid else "failed", "status verified", bool(related), flush=True)
                    continue
                if case.get("check") == "dll_scalar":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_scalar"})
                    print(case["id"], "DLL scalar", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_llama_download":
                    from urllib import request as http
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    deadline = time.monotonic() + 240
                    while valid and time.monotonic() < deadline:
                        with http.urlopen(f"http://127.0.0.1:{args.port}/models", timeout=10) as response:
                            models = json.load(response).get("data", [])
                        if any(model.get("id") == request["body"]["model"] and
                               model.get("status", {}).get("value") not in ("downloading", "incomplete")
                               for model in models):
                            break
                        time.sleep(1)
                    else:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_llama_download"})
                    print(case["id"], "DLL download", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_realtime":
                    valid = result.returncode == 0 and bool(result.stdout.strip())
                    if not valid:
                        status = re.search(rb"Hermit status (\d+), HTTP (\d+)", result.stderr)
                        print(case["id"], "DLL realtime status", status.groups() if status else result.returncode, flush=True)
                    if valid:
                        cancel = subprocess.run(arguments[:-1] + ["--cancel"], capture_output=True,
                                                timeout=case.get("timeout", 600), env=env)
                        valid = cancel.returncode == 0 and bool(cancel.stdout)
                        if not valid:
                            status = re.search(rb"Hermit status (\d+), HTTP (\d+)", cancel.stderr)
                            print(case["id"], "DLL realtime cancellation", status.groups() if status else cancel.returncode,
                                  "bytes", len(cancel.stdout), flush=True)
                    print(case["id"], "DLL realtime", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_realtime"})
                    continue
                if case.get("check") in ("dll_vllm_duplex", "dll_vllm_duplex_natural"):
                    valid = False
                    if result.returncode == 0:
                        try:
                            events = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
                            types = [event.get("type") for event in events]
                            valid = ("session.created" in types and "response.done" in types and "session.closed" in types
                                     and "error" not in types and any(valid_duplex_audio(event) for event in events))
                            if case["check"] == "dll_vllm_duplex_natural":
                                valid = valid_duplex_natural(events)
                        except (ValueError, TypeError, AttributeError):
                            valid = False
                    if not valid:
                        diagnostic = result.stderr.decode("utf-8", errors="replace")
                        categories = [marker for marker in ("unavailable advertised capability", "server reported an error",
                                      "session.created requires", "ended before", "HTTP", "timed out", "runtime error",
                                      "usage error", "server_event_seq") if marker in diagnostic]
                        status = re.search(r"Hermit status (\d+), HTTP (\d+)", diagnostic)
                        print(case["id"], "DLL duplex diagnostics", result.returncode, categories,
                              status.groups() if status else (), "output bytes", len(result.stdout), flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"],
                                    **({"timed_out": True} if getattr(result, "timed_out", False) else {})})
                    print(case["id"], "DLL duplex", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_vllm_video_stream", "dll_vllm_video_output"):
                    valid = False
                    diagnostics = {"output_bytes": len(result.stdout), "lines": len(result.stdout.splitlines())}
                    if result.returncode == 0:
                        try:
                            events = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
                            if case["check"] == "dll_vllm_video_stream":
                                types = [event.get("type") for event in events]
                                valid = ("response.text.done" in types and "session.done" in types
                                         and "error" not in types and any(event.get("type") == "response.text.done"
                                         and bool(event.get("text", "").strip()) for event in events))
                            else:
                                video = b"".join(base64.b64decode(event["video_chunk_base64"], validate=True)
                                                 for event in events if "video_chunk_base64" in event)
                                valid = validate_mp4_video(video)
                                diagnostics.update(video_bytes=len(video), events=len(events),
                                    box_markers={name: video.count(name.encode("ascii"))
                                                 for name in ("ftyp", "moov", "moof", "mdat", "vide")})
                                if not valid:
                                    print(case["id"], "video structure", "events", len(events), "bytes", len(video),
                                          "box markers", {name: video.count(name.encode("ascii"))
                                                          for name in ("ftyp", "moov", "moof", "mdat", "vide")},
                                          "event types", sorted({event.get("type", "chunk") for event in events}), flush=True)
                        except (ValueError, KeyError, TypeError, AttributeError) as error:
                            diagnostics["error_type"] = type(error).__name__
                            print(case["id"], "video stream validation", type(error).__name__,
                                  "output bytes", len(result.stdout), "lines", len(result.stdout.splitlines()), flush=True)
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"], "diagnostics": diagnostics})
                    print(case["id"], "DLL video stream", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_openpi":
                    valid = result.returncode == 0 and valid_openpi_stream(request, result.stdout)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_openpi"})
                    print(case["id"], "DLL OpenPI", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_speech_stream":
                    valid = False
                    if result.returncode == 0:
                        try:
                            chunks = json.loads(result.stdout)
                            valid = isinstance(chunks, list) and bool(chunks) and check_sdk_response(request, result.stdout)
                            if valid:
                                payload = b"".join(base64.b64decode(chunk, validate=True) for chunk in chunks)
                                with wave.open(io.BytesIO(payload), "rb") as audio:
                                    valid = audio.getnframes() > 0 and audio.getframerate() > 0
                        except (ValueError, TypeError, wave.Error, EOFError):
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_speech_stream"})
                    print(case["id"], "DLL speech stream", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_omni_run":
                    valid = False
                    if result.returncode == 0:
                        try:
                            value = json.loads(result.stdout)
                            valid = (isinstance(value, dict) and bool(value.get("output") or value.get("stage_input"))
                                     and check_sdk_response(request, result.stdout))
                        except (ValueError, TypeError):
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_omni_run"})
                    print(case["id"], "DLL Omni run", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_omni_control":
                    valid = False
                    if result.returncode == 0:
                        try:
                            value = json.loads(result.stdout)
                            acks = value.get("acks") if isinstance(value, dict) and value.get("status") == "SUCCESS" else value
                            valid = (isinstance(acks, list) and bool(acks)
                                     and all(isinstance(ack, dict) and ack.get("status") == "SUCCESS"
                                             and ack.get("stage_id") == 0 for ack in acks)
                                     and check_sdk_response(request, result.stdout))
                        except (ValueError, TypeError):
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_omni_control"})
                    print(case["id"], "DLL Omni control", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_speech_batch":
                    valid = False
                    if result.returncode == 0:
                        try:
                            value = json.loads(result.stdout)
                            items = value["results"]
                            valid = (len(items) == 1 and value["succeeded"] == 1 and value["failed"] == 0
                                     and items[0]["status"] == "success" and items[0]["media_type"] == "audio/wav"
                                     and check_sdk_response(request, result.stdout))
                            with wave.open(io.BytesIO(base64.b64decode(items[0]["audio_data"], validate=True)), "rb") as audio:
                                valid = valid and audio.getnframes() > 0 and audio.getframerate() > 0
                        except (ValueError, KeyError, TypeError, IndexError, wave.Error, EOFError):
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_speech_batch"})
                    print(case["id"], "DLL speech batch", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_vllm_speech_pcm", "dll_vllm_speech_audio_pcm"):
                    valid = result.returncode == 0 and len(result.stdout) > 0 and len(result.stdout) % 2 == 0
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], case["check"], "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_vllm_speech_sse", "dll_vllm_speech_audio_wav"):
                    valid = False
                    if result.returncode == 0:
                        try:
                            with wave.open(io.BytesIO(result.stdout), "rb") as audio:
                                frames = audio.getnframes()
                                frame_size = audio.getnchannels() * audio.getsampwidth()
                                # Streaming WAV may use an unknown data length until the connection closes.
                                data = audio.readframes(min(frames, len(result.stdout)))
                                valid = (frames > 0 and audio.getframerate() > 0 and frame_size > 0
                                         and len(data) > 0 and len(data) % frame_size == 0
                                         and (len(data) == frames * frame_size or frames * frame_size >= 0x7ffffffe))
                        except (ValueError, wave.Error, EOFError):
                            valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], case["check"], "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_audio_format":
                    data = result.stdout
                    fmt = request["body"]["response_format"]
                    if request["backend"] == "vllm" and request["operation"] in ("audio-generate", "speech"):
                        node = shutil.which("node")
                        root = pathlib.Path(__file__).resolve().parent.parent
                        envelope = json.dumps({"request": request,
                            "data_base64": base64.b64encode(data).decode("ascii")}).encode("utf-8")
                        valid = result.returncode == 0 and bool(node) and subprocess.run(
                            [node, str(root / "library/validate.cjs"), "--bytes"], input=envelope,
                            capture_output=True, timeout=30).returncode == 0
                    else:
                        valid = result.returncode == 0 and (
                            (fmt == "mp3" and len(data) > 4 and
                             (data.startswith(b"ID3") or (data[0] == 255 and data[1] & 0xe0 == 0xe0)))
                            or (fmt == "flac" and len(data) > 42 and data.startswith(b"fLaC"))
                            or (fmt == "opus" and data.startswith(b"OggS") and b"OpusHead" in data[:128])
                            or (fmt == "pcm" and len(data) > 0 and len(data) % 2 == 0))
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_audio_format_" + fmt})
                    print(case["id"], "DLL audio", fmt, "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_wav":
                    valid = (result.returncode == 0 and result.stdout.startswith(b"RIFF")
                             and result.stdout[8:12] == b"WAVE" and len(result.stdout) > 44)
                    print(case["id"], "DLL WAV", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_wav"})
                    continue
                if case.get("check") == "dll_tg_lora":
                    item = {"backend": "text-generation-webui", "operation": "lora", "action": "unload"}
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    # The isolated server has no user adapters. Always attempt cleanup.
                    request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                    unloaded = subprocess.run(arguments, capture_output=True, timeout=300, env=env)
                    valid = valid and unloaded.returncode == 0 and check_sdk_response(item, unloaded.stdout)
                    print(case["id"], "DLL TextGen LoRA", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid})
                    continue
                if case.get("check") == "dll_tg_lifecycle":
                    def tg_action(action, body=None):
                        item = {"backend": "text-generation-webui", "operation": "model", "action": action}
                        if body is not None:
                            item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=300, env=env)
                        return response.returncode == 0 and check_sdk_response(item, response.stdout)
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    if valid:
                        valid = tg_action("load", {"model_name": values["live_model"]})
                    print(case["id"], "DLL TextGen lifecycle", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid})
                    continue
                if case.get("check") == "dll_kobold_story":
                    def story_action(action, body=None):
                        item = {"backend": "koboldcpp", "operation": "server-feature", "action": action}
                        if body is not None:
                            item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                        return response, item
                    def story_json(action, body=None):
                        response, item = story_action(action, body)
                        if response.returncode or not check_sdk_response(item, response.stdout):
                            raise ValueError("Invalid story response: " + action)
                        return json.loads(response.stdout)
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    if not valid:
                        print(case["id"], "initial status failed", result.returncode, flush=True)
                    try:
                        if valid:
                            story_json("shared-story-set", {"full_update": True, "sender": "hermit",
                                "data_format": "kcpp_lzma_b64", "data": "eA=="})
                            response, _ = story_action("shared-story-get")
                            valid = response.returncode == 0 and bool(response.stdout)
                            if not valid:
                                print(case["id"], "story get failed", response.returncode, flush=True)
                        if valid:
                            story_json("server-saves-list")
                            story_json("server-saves-save", {"slot": "1", "format": "kcpp_lzma_b64",
                                "title": "Hermit", "data": "eA=="})
                            saved = story_json("server-saves-load", {"slot": "1"})
                            valid = saved.get("data", {}).get("data") == "eA=="
                            if not valid:
                                print(case["id"], "saved data mismatch", flush=True)
                    except (ValueError, AttributeError) as error:
                        print(case["id"], str(error) if isinstance(error, ValueError) else "Invalid save data", flush=True)
                        valid = False
                    print(case["id"], "DLL story and saves", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_kobold_story"})
                    continue
                if case.get("check") == "dll_kobold_admin_options":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and (isinstance(value, list) if case["id"] == "KC-013"
                                                           else isinstance(value, dict) and value.get("success") is True)
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_admin_options"})
                    print(case["id"], "DLL admin options", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_admin":
                    def admin_action(action, slot=None):
                        item = {"backend": "koboldcpp", "operation": "admin-state", "action": action}
                        if slot is not None:
                            item["body"] = {"slot": slot}
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        response = subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                        return response.returncode == 0 and check_sdk_response(item, response.stdout), response
                    checked, result = admin_action("check")
                    valid = checked
                    try:
                        for action in ("save", "load"):
                            if valid:
                                valid, _ = admin_action(action, 1)
                    finally:
                        cleared, _ = admin_action("clear")
                        valid = valid and cleared
                    print(case["id"], "DLL admin lifecycle", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_kobold_admin"})
                    continue
                if case.get("check") == "dll_native_completion_stream":
                    valid = result.returncode == 0 and validate_sdk_stream(request, result.stdout, generation=True)
                    if valid:
                        cancel = subprocess.run(arguments[:-1] + ["--cancel"], capture_output=True,
                                                timeout=case.get("timeout", 300), env=env)
                        valid = cancel.returncode == 0 and bool(cancel.stdout)
                        if not valid:
                            print(case["id"], "DLL cancellation exit", cancel.returncode,
                                  "callback bytes", len(cancel.stdout), flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_native_completion_stream"})
                    continue
                if case.get("check") == "dll_generation_stream":
                    valid = False
                    if result.returncode == 0:
                        valid = validate_sdk_stream(request, result.stdout, generation=True)
                        if valid:
                            cancel = subprocess.run(arguments[:-1] + ["--cancel"], capture_output=True,
                                                    timeout=case.get("timeout", 300), env=env)
                            valid = cancel.returncode == 0 and bool(cancel.stdout)
                    print(case["id"], "DLL generation stream", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_generation_stream"})
                    continue
                if case.get("check") == "dll_kobold_speaker_details":
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and isinstance(value, list) and all(isinstance(item, dict) for item in value)
                    except ValueError:
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_speaker_details"})
                    print(case["id"], "DLL speaker details", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_kobold_voices", "dll_kobold_transcribe"):
                    valid = result.returncode == 0
                    try:
                        value = json.loads(result.stdout)
                        if case["check"] == "dll_kobold_transcribe":
                            valid = valid and isinstance(value.get("text"), str) and bool(value["text"].strip())
                        else:
                            voices = value.get("voices") if isinstance(value, dict) else value
                            valid = valid and isinstance(voices, list) and all(isinstance(v, str) for v in voices)
                    except (ValueError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], "DLL Kobold audio", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_kobold_generation_state":
                    valid = result.returncode == 0
                    try:
                        value = json.loads(result.stdout)
                        valid = valid and isinstance(value, dict) and bool(value)
                        if case["id"] == "KC-031":
                            valid = valid and "success" in value and "done" in value
                        elif case["id"] in ("KC-004", "KC-032"):
                            valid = valid and "logprobs" in value
                    except (ValueError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_generation_state", "path": request["path"]})
                    print(case["id"], "DLL Kobold generation state", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_chat":
                    root = pathlib.Path(__file__).resolve().parent.parent
                    chat = subprocess.run([sys.executable, str(root / "scripts/test-live-comfy-chat.py"),
                        str(args.port), str(build)], capture_output=True, timeout=120, env=env)
                    valid = result.returncode == 0 and chat.returncode == 0
                    for line in chat.stdout.decode("utf-8", errors="replace").splitlines():
                        if line.startswith("Targeted interrupt "):
                            print(line, flush=True)
                    if not valid:
                        print("Comfy chat probe failed", flush=True)
                        errors = re.findall(rb"(?m)^([A-Za-z]+(?:Error|Exception)):", chat.stderr)
                        if errors:
                            print("Comfy chat error type", errors[-1].decode("ascii"), flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": chat.returncode, "valid": valid, "check": "dll_comfy_chat"})
                    print(case["id"], "DLL Comfy chat", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_internal":
                    valid = result.returncode == 0
                    try:
                        identity = case["id"]
                        if identity == "CU-014":
                            valid = valid and b"<html" in result.stdout.lower()
                        elif identity == "CU-018":
                            valid = valid and isinstance(json.loads(result.stdout), str)
                        elif identity == "CU-038":
                            value = json.loads(result.stdout)
                            valid = valid and isinstance(value.get("entries"), list) and isinstance(value.get("size"), dict)
                        elif identity == "CU-039":
                            valid = valid and isinstance(json.loads(result.stdout), dict) and bool(json.loads(result.stdout))
                        elif identity == "CU-040":
                            valid = valid and isinstance(json.loads(result.stdout), list)
                        elif identity == "CU-041":
                            valid = valid and not result.stdout
                            item = {**request, "body": {"clientId": "hermit-live", "enabled": False}}
                            request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                            valid = subprocess.run(arguments, capture_output=True, timeout=30, env=env).returncode == 0 and valid
                    except (ValueError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_internal",
                                    **({"path": request["path"]} if request["operation"] == "request" else {})})
                    print(case["id"], "DLL Comfy internal", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_users":
                    valid = result.returncode == 0
                    try:
                        if request["action"] == "model-preview":
                            valid = valid and result.stdout[:4] == b"RIFF" and result.stdout[8:12] == b"WEBP"
                        else:
                            value = json.loads(result.stdout)
                            if request["action"] == "view-metadata":
                                valid = valid and value.get("description") == "hermit fixture"
                            elif request["action"] == "models-experimental-folder":
                                valid = valid and isinstance(value, list) and any(
                                    item.get("name") == "hermit.safetensors" for item in value)
                            elif request["action"] == "user-create":
                                valid = valid and isinstance(value, str) and bool(value)
                            else:
                                valid = valid and isinstance(value, dict)
                    except (ValueError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_users"})
                    print(case["id"], "DLL Comfy user/model", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_events":
                    valid = False
                    if result.returncode == 0:
                        for line in result.stdout.splitlines():
                            if line.strip():
                                frame = json.loads(line)
                                event = json.loads(frame["text"]) if "text" in frame else frame
                                valid |= event.get("type") == "status" and "data" in event
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_comfy_events"})
                    print(case["id"], "DLL Comfy events", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_jobs":
                    valid = result.returncode == 0
                    job_id = json.loads(result.stdout).get("prompt_id") if valid else None
                    valid = bool(job_id)
                    def job_action(action, parameters=None, body=None):
                        item = {"backend": "comfyui", "operation": "comfy", "action": action}
                        if parameters: item["parameters"] = parameters
                        if body is not None: item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=60, env=env), item
                    if job_id:
                        deadline = time.monotonic() + 60
                        while time.monotonic() < deadline:
                            response, item = job_action("job", {"prompt_id": job_id})
                            if response.returncode or not check_sdk_response(item, response.stdout):
                                valid = False
                                break
                            job = json.loads(response.stdout)
                            if job.get("status") in ("completed", "failed", "cancelled"):
                                valid = job.get("status") == "completed"
                                break
                            time.sleep(0.2)
                        else:
                            valid = False
                        for action, parameters, body in (("job-cancel", {"prompt_id": job_id}, None),
                                ("jobs-cancel", None, {"job_ids": [job_id]})):
                            response, item = job_action(action, parameters, body)
                            valid = valid and response.returncode == 0 and json.loads(response.stdout).get("cancelled") is False
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_comfy_jobs"})
                    print(case["id"], "DLL Comfy jobs", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_comfy_seed", "dll_comfy_prune"):
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    if valid:
                        payload = json.loads(result.stdout)
                        valid = (payload.get("status") == "completed" and not payload.get("errors")
                                 if case["check"] == "dll_comfy_seed" else payload.get("status") == "completed"
                                 and isinstance(payload.get("marked"), int))
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], "DLL asset scan", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_content":
                    created = json.loads(result.stdout) if result.returncode == 0 else {}
                    asset_id = created.get("id") if created.get("created_new") is True else None
                    valid = bool(asset_id and created.get("hash") and check_sdk_response(request, result.stdout))
                    stage = "upload"
                    def content_action(action, parameters=None, body=None):
                        item = {"backend": "comfyui", "operation": "comfy", "action": action}
                        if parameters: item["parameters"] = parameters
                        if body is not None: item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=60, env=env), item
                    if asset_id:
                        try:
                            if valid:
                                stage = "hash"
                                response, item = content_action("asset-hash-exists", {"asset_hash": created["hash"]})
                                valid = response.returncode == 0 and json.loads(response.stdout).get("exists") is True
                            if valid:
                                stage = "content"
                                response, item = content_action("asset-content", {"asset_id": asset_id})
                                valid = response.returncode == 0 and response.stdout == pathlib.Path(values["fixture_image"]).read_bytes()
                            if valid:
                                stage = "create-from-hash"
                                response, item = content_action("asset-create-from-hash", body={"hash": created["hash"], "tags": ["input"]})
                                valid = response.returncode == 0 and check_sdk_response(item, response.stdout)
                                if valid:
                                    duplicate = json.loads(response.stdout)
                                    valid = (duplicate.get("hash") == created["hash"]
                                             and bool(duplicate.get("id")))
                                    if duplicate.get("created_new") is True and duplicate.get("id") != asset_id:
                                        content_action("asset-delete", {"asset_id": duplicate["id"]})
                        finally:
                            deleted, _ = content_action("asset-delete", {"asset_id": asset_id})
                            if valid: stage = "delete"
                            valid = valid and deleted.returncode == 0
                    if not valid: print("Comfy asset stage", stage, flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_comfy_content"})
                    print(case["id"], "DLL asset content", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_comfy_export":
                    created = json.loads(result.stdout) if result.returncode == 0 else {}
                    asset_id = created.get("id") if created.get("created_new") is True else None
                    valid = bool(asset_id and check_sdk_response(request, result.stdout))
                    def invoke_export(action, parameters=None, body=None):
                        item = {"backend": "comfyui", "operation": "comfy", "action": action}
                        if parameters: item["parameters"] = parameters
                        if body is not None: item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=60, env=env), item
                    if asset_id:
                        try:
                            if valid:
                                response, item = invoke_export("asset-export", body={"asset_ids": [asset_id], "naming_strategy": "preserve"})
                                valid = response.returncode == 0 and check_sdk_response(item, response.stdout)
                            if valid:
                                task_id = json.loads(response.stdout)["task_id"]
                                deadline = time.monotonic() + 60
                                while time.monotonic() < deadline:
                                    response, item = invoke_export("asset-export-status", {"task_id": task_id})
                                    if response.returncode or not check_sdk_response(item, response.stdout):
                                        valid = False
                                        break
                                    status = json.loads(response.stdout)
                                    if status.get("status") in ("completed", "failed"):
                                        valid = status.get("status") == "completed" and status.get("result", {}).get("success") is True
                                        break
                                    time.sleep(0.2)
                                else:
                                    valid = False
                            if valid:
                                export_name = status["result"]["export_name"]
                                response, item = invoke_export("asset-export-url", {"export_name": export_name})
                                valid = response.returncode == 0 and check_sdk_response(item, response.stdout)
                            if valid:
                                response, _ = invoke_export("asset-export-download", {"export_name": export_name})
                                valid = response.returncode == 0 and zipfile.is_zipfile(io.BytesIO(response.stdout))
                        finally:
                            deleted, _ = invoke_export("asset-delete", {"asset_id": asset_id})
                            valid = valid and deleted.returncode == 0
                    print(case["id"], "DLL asset export", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid})
                    continue
                if case.get("check") == "dll_comfy_lifecycle":
                    created = json.loads(result.stdout) if result.returncode == 0 else {}
                    asset_id = created.get("id") if created.get("created_new") is True else None
                    valid = bool(asset_id and check_sdk_response(request, result.stdout))
                    def invoke_asset(action, body=None):
                        item = {"backend": "comfyui", "operation": "comfy", "action": action,
                                "parameters": {"asset_id": asset_id}}
                        if body is not None:
                            item["body"] = body
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=60, env=env)
                    if asset_id:
                        try:
                            for action, body in (("asset-get", None), ("asset-tags-add", {"tags": ["hermit-live"]}),
                                                 ("asset-update", {"name": "hermit-live-renamed"}),
                                                 ("asset-tags-remove", {"tags": ["hermit-live"]})):
                                response = invoke_asset(action, body)
                                valid = valid and response.returncode == 0 and check_sdk_response(
                                    {"backend": "comfyui", "operation": "comfy", "action": action}, response.stdout)
                                if valid:
                                    value = json.loads(response.stdout)
                                    if action == "asset-get":
                                        valid = value.get("id") == asset_id
                                    elif action == "asset-tags-add":
                                        valid = "hermit-live" in value.get("total_tags", [])
                                    elif action == "asset-update":
                                        valid = value.get("id") == asset_id and value.get("name") == "hermit-live-renamed"
                                    elif action == "asset-tags-remove":
                                        valid = "hermit-live" not in value.get("total_tags", [])
                        finally:
                            deleted = invoke_asset("asset-delete")
                            valid = valid and deleted.returncode == 0
                            if deleted.returncode == 0:
                                item = {"backend": "comfyui", "operation": "comfy", "action": "asset-list"}
                                request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                                listed = subprocess.run(arguments, capture_output=True, timeout=60, env=env)
                                valid = (valid and listed.returncode == 0 and
                                         all(asset.get("id") != asset_id for asset in json.loads(listed.stdout).get("assets", [])))
                    print(case["id"], "DLL asset lifecycle", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "delete_id": case["delete_id"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid,
                                    "related_ids": case["related_ids"]})
                    continue
                if case.get("check") == "dll_llama_router_events":
                    events = queue.Queue()
                    captured = []
                    def read_sdk_events():
                        for line in iter(result_stream.stdout.readline, b""):
                            if line.startswith(b"data:"):
                                try:
                                    event = json.loads(line[5:])
                                    if (not isinstance(event, dict) or not isinstance(event.get("model"), str)
                                            or not isinstance(event.get("event"), str)
                                            or (event.get("data") is not None and not isinstance(event["data"], dict))):
                                        events.put(None)
                                        return
                                    captured.append(line.rstrip(b"\r\n") + b"\n\n")
                                    events.put(event)
                                except ValueError:
                                    events.put(None)
                                    return
                        events.put(None)
                    # The subscription must remain open while the model changes state.
                    stream_file = fixture.with_suffix(".sdk-stream.jsonl")
                    stream_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
                    stream_arguments = list(arguments)
                    stream_arguments[2] = str(stream_file)
                    stream_arguments.append("--stream")
                    result_stream = subprocess.Popen(stream_arguments, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
                    reader = threading.Thread(target=read_sdk_events, daemon=True)
                    reader.start()
                    def model_action(action):
                        item = {"backend": "llama-cpp", "operation": "model", "action": action, "model": "hermit-live"}
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=90, env=env).returncode == 0
                    # The streaming process has already read its input before the file is reused.
                    time.sleep(1)
                    states = set()
                    try:
                        valid = model_action("load")
                        deadline = time.monotonic() + 60
                        while valid and "loaded" not in states and time.monotonic() < deadline:
                            try:
                                event = events.get(timeout=max(0.01, deadline - time.monotonic()))
                            except queue.Empty:
                                break
                            if event is None: break
                            if event.get("model") == "hermit-live": states.add((event.get("data") or {}).get("status"))
                        valid = valid and "loaded" in states
                        valid = model_action("unload") and valid
                        deadline = time.monotonic() + 30
                        while valid and "unloaded" not in states and time.monotonic() < deadline:
                            try:
                                event = events.get(timeout=max(0.01, deadline - time.monotonic()))
                            except queue.Empty:
                                break
                            if event is None: break
                            if event.get("model") == "hermit-live": states.add((event.get("data") or {}).get("status"))
                        valid = valid and "unloaded" in states
                    finally:
                        result_stream.terminate()
                        result_stream.wait(timeout=10)
                        reader.join(5)
                        result_stream.stdout.close()
                        stream_file.unlink(missing_ok=True)
                    valid = valid and validate_sdk_stream(request, b"".join(captured))
                    results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                                    "valid": valid, "check": "dll_router_events"})
                    continue
                if case.get("check") == "dll_llama_router":
                    def invoke_router(item):
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                    def router_action(action):
                        return {"backend": "llama-cpp", "operation": "model", "action": action, "model": "hermit-live"}
                    def router_list():
                        response = invoke_router({"backend": "llama-cpp", "operation": "router-models", "parameters": {"reload": True}})
                        item = {"backend": "llama-cpp", "operation": "router-models"}
                        return json.loads(response.stdout).get("data", []) if response.returncode == 0 and check_sdk_response(item, response.stdout) else []
                    valid = result.returncode == 0 and any(m.get("id") == "hermit-live" for m in json.loads(result.stdout).get("data", []))
                    loaded = invoke_router(router_action("load"))
                    try:
                        valid = valid and loaded.returncode == 0 and check_sdk_response(router_action("load"), loaded.stdout)
                        if valid:
                            deadline = time.monotonic() + 90
                            valid = False
                            while time.monotonic() < deadline:
                                if any(m.get("id") == "hermit-live" and m.get("status", {}).get("value") == "loaded"
                                       for m in router_list()):
                                    valid = True
                                    break
                                time.sleep(0.5)
                    finally:
                        unloaded = invoke_router(router_action("unload"))
                        valid = valid and unloaded.returncode == 0 and check_sdk_response(router_action("unload"), unloaded.stdout)
                    if not valid:
                        print(case["id"], "router exits", result.returncode, loaded.returncode, unloaded.returncode, flush=True)
                    print(case["id"], "DLL router lifecycle", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid})
                    continue
                if case.get("check") == "dll_llama_session":
                    conversation_id = "hermit-sdk-" + uuid.uuid4().hex
                    def invoke_session(item, stream=False):
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments + (["--stream"] if stream else []),
                                              capture_output=True, timeout=120, env=env)
                    def session_request(operation, **fields):
                        return {"backend": "llama-cpp", "operation": operation, **fields}
                    params = {"conversation_id": conversation_id}
                    seed = invoke_session(session_request("completion", parameters=params,
                        body={"prompt": "Count from one to ten.", "stream": True, "n_predict": 16}), True)
                    valid = seed.returncode == 0 and seed.stdout.startswith(b"data:") and len(seed.stdout) > 17
                    if valid:
                        try:
                            lookup_request = session_request("stream-lookup", body={"conversation_ids": [conversation_id]})
                            lookup = invoke_session(lookup_request)
                            sessions = json.loads(lookup.stdout) if lookup.returncode == 0 else []
                            valid = (lookup.returncode == 0 and check_sdk_response(lookup_request, lookup.stdout)
                                     and any(s.get("conversation_id") == conversation_id and s.get("is_done") is True
                                             and s.get("total_bytes", 0) >= len(seed.stdout) for s in sessions))
                            resumed = invoke_session(session_request("stream-resume", parameters={**params, "offset": 17}), True)
                            valid = valid and resumed.returncode == 0 and resumed.stdout == seed.stdout[17:]
                        finally:
                            cancelled = invoke_session(session_request("stream-cancel", parameters=params))
                            valid = valid and cancelled.returncode == 0 and not cancelled.stdout
                    print(case["id"], "DLL llama session", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "related_ids": case["related_ids"], "case_index": case_index,
                                    "exit": seed.returncode, "valid": valid})
                    continue
                if case.get("check") == "dll_lm_lifecycle":
                    loaded = json.loads(result.stdout) if result.returncode == 0 else {}
                    instance = loaded.get("instance_id")
                    valid = bool(instance and check_sdk_response(request, result.stdout))
                    def invoke_lm(item):
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=120, env=env)
                    if instance:
                        try:
                            if valid:
                                embedded = invoke_lm({"backend": "lm-studio", "operation": "embeddings",
                                                      "model": instance, "inputs": ["Hello", "World"]})
                                data = json.loads(embedded.stdout).get("data", []) if embedded.returncode == 0 else []
                                valid = (len(data) == 2 and all(item.get("index") == i and item.get("embedding")
                                         for i, item in enumerate(data)))
                        finally:
                            item = {"backend": "lm-studio", "operation": "model", "action": "unload",
                                    "body": {"instance_id": instance}}
                            unloaded = invoke_lm(item)
                            valid = valid and unloaded.returncode == 0 and check_sdk_response(item, unloaded.stdout)
                    print(case["id"], "DLL LM Studio lifecycle", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "delete_id": case["delete_id"], "related_ids": case["related_ids"],
                                    "case_index": case_index, "exit": result.returncode, "valid": valid})
                    continue
                if case.get("check") == "dll_model_lifecycle":
                    destination = request["body"]["destination"]
                    def invoke_model(operation, action=None, **fields):
                        item = {"backend": "ollama", "operation": operation, **fields}
                        if action: item["action"] = action
                        request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                        return subprocess.run(arguments, capture_output=True, timeout=case.get("timeout", 300), env=env)
                    copied = result.returncode == 0 and (not result.stdout or check_sdk_response(request, result.stdout))
                    visible = False
                    removed = False
                    try:
                        if copied:
                            listed_copy = invoke_model("models")
                            shown = invoke_model("show-model", model=destination)
                            visible = (listed_copy.returncode == 0 and shown.returncode == 0
                                       and any(m.get("name") == destination for m in json.loads(listed_copy.stdout).get("models", []))
                                       and check_sdk_response({"backend": "ollama", "operation": "show-model"}, shown.stdout))
                    finally:
                        # The destination is a fresh random name in the isolated test server.
                        deleted = invoke_model("model", "delete", body={"model": destination})
                        listed = invoke_model("models")
                        if (deleted.returncode == 0 and listed.returncode == 0
                                and (not deleted.stdout or check_sdk_response(
                                    {"backend": "ollama", "operation": "model", "action": "delete"}, deleted.stdout))):
                            models = json.loads(listed.stdout).get("models", [])
                            removed = all(m.get("name") != destination for m in models)
                    valid = copied and visible and removed
                    if not valid:
                        print(case["id"], "copy", copied, "visible", visible, "removed", removed,
                              "delete exit", deleted.returncode, "list exit", listed.returncode, flush=True)
                    print(case["id"], "DLL model lifecycle", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "delete_id": case["delete_id"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_model_lifecycle"})
                    continue
                if case.get("check") == "dll_token_roundtrip":
                    valid = False
                    try:
                        encoded = json.loads(result.stdout) if result.returncode == 0 else {}
                        backend = request["backend"]
                        tokens = (encoded.get("ids", encoded.get("tokens")) if backend == "koboldcpp" else encoded.get("tokens"))
                        if isinstance(tokens, list) and tokens and all(type(t) is int and t >= 0 for t in tokens):
                            decode = {"backend": backend, "operation": "detokenize", "tokens": tokens}
                            request_file.write_text(json.dumps(decode) + "\n", encoding="utf-8")
                            decoded = subprocess.run(arguments, capture_output=True, timeout=case.get("timeout", 300), env=env)
                            value = json.loads(decoded.stdout) if decoded.returncode == 0 else {}
                            text = value.get({"llama-cpp": "content", "koboldcpp": "result", "vllm": "prompt",
                                              "text-generation-webui": "text"}[backend])
                            encode_schema = check_sdk_response(request, result.stdout)
                            decode_schema = check_sdk_response(decode, decoded.stdout)
                            matches = isinstance(text, str) and text.strip() == request["prompt"]
                            if backend == "vllm" and request.get("body", {}).get("return_token_strs"):
                                matches = (matches and isinstance(encoded.get("token_strs"), list)
                                           and len(encoded["token_strs"]) == len(tokens))
                            if backend == "text-generation-webui" and isinstance(text, str):
                                # TextGen may prepend a BOS token when encoding.
                                matches = text.endswith(request["prompt"])
                            if backend == "koboldcpp" and not matches and len(tokens) > 1:
                                parts = []
                                for token_part in (tokens[:1], tokens[1:]):
                                    part_request = dict(decode, tokens=token_part)
                                    request_file.write_text(json.dumps(part_request) + "\n", encoding="utf-8")
                                    part = subprocess.run(arguments, capture_output=True, timeout=case.get("timeout", 300), env=env)
                                    part_value = json.loads(part.stdout) if part.returncode == 0 else {}
                                    parts.append(part_value.get("result") if part_value.get("success") is True else None)
                                # KoboldCpp may include a leading special token in its decoded text.
                                matches = (all(isinstance(part, str) for part in parts)
                                           and parts[0] + parts[1] == text and parts[1].strip() == request["prompt"])
                            valid = (matches
                                     and (backend != "koboldcpp" or value.get("success") is True)
                                     and encode_schema and decode_schema)
                            if not valid:
                                print(case["id"], "decode status", decoded.returncode, "fields", list(value),
                                      "text matches", isinstance(text, str) and text.strip() == request["prompt"],
                                      "success", value.get("success") if backend == "koboldcpp" else None,
                                      "schema", encode_schema, decode_schema, flush=True)
                        elif not valid:
                            print(case["id"], "encode status", result.returncode, "fields", list(encoded), flush=True)
                    except (ValueError, KeyError, TypeError, AttributeError):
                        valid = False
                    print(case["id"], "DLL token roundtrip", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "decode_id": case["decode_id"], "case_index": case_index,
                                    "exit": result.returncode, "valid": valid, "check": "dll_token_roundtrip"})
                    continue
                if case.get("check") == "dll_native_embedding":
                    valid = False
                    if result.returncode == 0:
                        try:
                            value = json.loads(result.stdout)
                            records = value if isinstance(value, list) else [value]
                            def numeric_vector(v):
                                return isinstance(v, list) and bool(v) and (
                                    all(type(n) in (int, float) and math.isfinite(n) for n in v)
                                    or all(numeric_vector(n) for n in v))
                            valid = (bool(records) and all(isinstance(r, dict) and numeric_vector(r.get("embedding"))
                                                          for r in records) and check_sdk_response(request, result.stdout))
                        except (ValueError, TypeError):
                            pass
                    print(case["id"], "DLL native embedding", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_native_embedding"})
                    continue
                if case.get("check") == "dll_kobold_embeddings":
                    valid = result.returncode == 0
                    try:
                        value = json.loads(result.stdout)
                        if request["parameters"]["http_path"] == "/api/embed":
                            vectors = value["embeddings"]
                        else:
                            vectors = [record["embedding"] for record in value["data"]]
                        valid = valid and len(vectors) == 1 and bool(vectors[0]) and all(
                            type(n) in (int, float) and math.isfinite(n) for n in vectors[0])
                    except (ValueError, KeyError, TypeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_kobold_embeddings"})
                    print(case["id"], "DLL Kobold embedding", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_embeddings":
                    valid = False
                    if result.returncode == 0:
                        try:
                            value = json.loads(result.stdout)
                            native_ollama = request["backend"] == "ollama" and request.get("parameters", {}).get("http_path") != "/v1/embeddings"
                            vectors = (value.get("embeddings") if native_ollama else
                                       [item["embedding"] for item in sorted(value["data"], key=lambda item: item["index"])])
                            vectors = decode_embedding_vectors(vectors, request.get("body", {}).get("encoding_format"))
                            valid = (isinstance(vectors, list) and len(vectors) == len(request["inputs"])
                                     and all(isinstance(v, list) and v and len(v) == len(vectors[0])
                                             and all(type(n) in (int, float) and math.isfinite(n) for n in v) for v in vectors)
                                     and check_sdk_response(request, result.stdout))
                            if not native_ollama:
                                valid = valid and sorted(item["index"] for item in value["data"]) == list(range(len(vectors)))
                        except (ValueError, KeyError, TypeError, AttributeError):
                            valid = False
                    print(case["id"], "DLL embeddings", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_embeddings"})
                    continue
                if case.get("check") == "dll_cohere_stream":
                    valid = result.returncode == 0 and validate_sdk_stream(request, result.stdout)
                    if not valid:
                        status = re.search(rb"Hermit status (\d+), HTTP (\d+)", result.stderr)
                        print("Cohere stream failure", status.groups() if status else result.returncode,
                              "bytes", len(result.stdout), "ending", result.stdout.endswith(b"\n\n"),
                              "done", result.stdout.count(b"[DONE]"), flush=True)
                    if valid:
                        cancelled = subprocess.run(arguments[:-1] + ["--cancel"], capture_output=True,
                                                 timeout=case.get("timeout", 300), env=env)
                        valid = cancelled.returncode == 0
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_cohere_stream"})
                    print(case["id"], "DLL Cohere stream", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_stream":
                    valid = False
                    if result.returncode == 0:
                        valid = validate_sdk_stream(request, result.stdout)
                    if not valid:
                        status = re.search(rb"Hermit status (\d+), HTTP (\d+)", result.stderr)
                        print(case["id"], "DLL stream status", status.groups() if status else result.returncode, flush=True)
                    if valid:
                        cancel = subprocess.run(arguments[:-1] + ["--cancel"], capture_output=True,
                                                timeout=case.get("timeout", 300), env=env)
                        valid = cancel.returncode == 0 and bool(cancel.stdout)
                    print(case["id"], "DLL stream", "passed" if valid else "failed", flush=True)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid,
                                    "check": "dll_stream"})
                    continue
                if case.get("check") == "dll_vllm_image_stream_single_stage":
                    valid = result.returncode != 0 and b"Hermit status 2, HTTP 400" in result.stderr
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_image_stream_single_stage_rejection"})
                    print(case["id"], "single-stage stream rejection", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_vllm_image":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    if valid:
                        images = json.loads(result.stdout)
                        body = request.get("body", {})
                        fmt = body.get("output_format", "png")
                        def image_signature(item):
                            data = base64.b64decode(item["data_base64"], validate=True)
                            if item["content_type"] == "application/zip":
                                return body.get("response_format") == "file" and data.startswith(b"PK\x03\x04")
                            return (data.startswith(b"\x89PNG\r\n\x1a\n") if fmt == "png" else
                                    data.startswith(b"\xff\xd8\xff") if fmt in ("jpeg", "jpg") else
                                    data[:4] == b"RIFF" and data[8:12] == b"WEBP" if fmt == "webp" else False)
                        valid = bool(images) and all(image_signature(i) for i in images)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_vllm_image"})
                    if not valid:
                        print(case["id"], "DLL image status", re.findall(rb"Hermit status (\d+), HTTP (\d+)", result.stderr), flush=True)
                    print(case["id"], "DLL image", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_video_sync":
                    payload = result.stdout
                    valid = result.returncode == 0 and len(payload) >= 12 and payload[4:8] == b"ftyp"
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_video_sync"})
                    print(case["id"], "DLL video sync", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_video_lifecycle":
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    video_id = None
                    try:
                        if valid:
                            video_id = json.loads(result.stdout)["id"]
                            def video_call(operation, parameters=None):
                                item = {"backend": "vllm", "operation": operation}
                                if parameters:
                                    item["parameters"] = parameters
                                request_file.write_text(json.dumps(item) + "\n", encoding="utf-8")
                                return subprocess.run(arguments, capture_output=True, timeout=case.get("timeout", 650), env=env), item
                            listed, listing = video_call("video-list")
                            deadline = time.monotonic() + case.get("timeout", 650)
                            while True:
                                status, lookup = video_call("video-get", {"video_id": video_id})
                                if status.returncode or not check_sdk_response(lookup, status.stdout):
                                    break
                                state = json.loads(status.stdout).get("status")
                                if state not in ("queued", "pending", "in_progress", "processing", "running"):
                                    break
                                if time.monotonic() >= deadline:
                                    break
                                time.sleep(2)
                            valid = (listed.returncode == 0 and check_sdk_response(listing, listed.stdout)
                                     and status.returncode == 0 and check_sdk_response(lookup, status.stdout)
                                     and json.loads(status.stdout)["id"] == video_id
                                     and json.loads(status.stdout)["status"] in ("completed", "succeeded", "success"))
                            if valid:
                                jobs = json.loads(listed.stdout)
                                jobs = jobs.get("data", []) if isinstance(jobs, dict) else jobs
                                valid = any(job.get("id") == video_id for job in jobs)
                            if valid:
                                content, _ = video_call("video-download", {"video_id": video_id})
                                valid = content.returncode == 0 and len(content.stdout) >= 12 and content.stdout[4:8] == b"ftyp"
                    except (ValueError, KeyError, TypeError):
                        valid = False
                    finally:
                        if video_id:
                            deleted, _ = video_call("video-delete", {"video_id": video_id})
                            valid = valid and deleted.returncode == 0
                            if valid:
                                missing, _ = video_call("video-get", {"video_id": video_id})
                                valid = missing.returncode != 0 and b"HTTP 404" in missing.stderr
                    results.append({"id": case["id"], "related_ids": ["VLLM-105", "VLLM-106", "VLLM-107", "VLLM-108"],
                                    "case_index": case_index, "exit": result.returncode, "valid": valid, "check": "dll_video_lifecycle"})
                    print(case["id"], "DLL video lifecycle", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") in ("dll_video_depth", "dll_video_bodies"):
                    valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": case["check"]})
                    print(case["id"], case["check"], "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_segmentation":
                    valid = False
                    try:
                        value = json.loads(result.stdout)
                        valid = result.returncode == 0 and check_sdk_response(request, result.stdout)
                        if request["operation"] == "image-segment":
                            valid = valid and bool(value.get("data"))
                        else:
                            valid = valid and bool(value.get("objects")) and any(
                                frame.get("instances") for frame in value.get("frames", []))
                    except (ValueError, TypeError, AttributeError):
                        valid = False
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": bool(valid), "check": "dll_segmentation"})
                    print(case["id"], "DLL segmentation", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_wav":
                    try:
                        with wave.open(io.BytesIO(result.stdout), "rb") as audio:
                            valid = (result.returncode == 0 and audio.getnchannels() > 0 and audio.getframerate() > 0
                                     and audio.getnframes() > 0 and len(audio.readframes(audio.getnframes())) ==
                                     audio.getnframes() * audio.getnchannels() * audio.getsampwidth())
                    except (wave.Error, EOFError):
                        valid = False
                    if valid and request.get("backend") == "llama-cpp" and request.get("operation") == "tts":
                        node = shutil.which("node")
                        root = pathlib.Path(__file__).resolve().parent.parent
                        envelope = json.dumps({"request": request,
                            "data_base64": base64.b64encode(result.stdout).decode("ascii")}).encode("utf-8")
                        valid = bool(node) and subprocess.run(
                            [node, str(root / "library/validate.cjs"), "--bytes"], input=envelope,
                            capture_output=True, timeout=30).returncode == 0
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_wav"})
                    print(case["id"], "DLL WAV", "passed" if valid else "failed", flush=True)
                    continue
                if case.get("check") == "dll_sd_stop":
                    valid = result.returncode == 0 and result.stdout.strip() in (b"Stopping.", b'"Stopping."')
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_stop"})
                    continue
                if case.get("check") == "dll_sd_kill":
                    status = re.search(rb"Hermit status (\d+), HTTP (\d+)", result.stderr)
                    valid = result.returncode == 0 or (result.returncode == 1 and status is not None
                        and int(status.group(1)) in (1, 2, 3) and int(status.group(2)) == 0)
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode,
                                    "valid": valid, "check": "dll_sd_kill"})
                    continue
                if case.get("check") == "dll_infill":
                    valid = False
                    if result.returncode == 0:
                        value = json.loads(result.stdout)
                        records = value if isinstance(value, list) else [value]
                        valid = (bool(records) and all(isinstance(r.get("content"), str) and r.get("stop") is True
                                                       for r in records) and check_sdk_response(request, result.stdout))
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid,
                                    "check": "dll_infill"})
                    continue
                if case.get("check") == "dll_metrics":
                    valid = result.returncode == 0 and b"# TYPE llamacpp:" in result.stdout and b"llamacpp:" in result.stdout
                    results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid,
                                    "check": "dll_metrics"})
                    continue
                if case.get("check") == "dll_image":
                    payload = result.stdout
                    valid = (result.returncode == 0 and (payload.startswith(b"\xff\xd8\xff")
                             or len(payload) >= 12 and payload[:4] == b"RIFF" and payload[8:12] == b"WEBP"
                             or len(payload) >= 33 and payload.startswith(b"\x89PNG\r\n\x1a\n")
                             and payload[12:16] == b"IHDR" and all(struct.unpack(">II", payload[16:24]))))
                elif case.get("check") == "dll_png":
                    payload = result.stdout
                    valid = (result.returncode == 0 and payload.startswith(b"\x89PNG\r\n\x1a\n")
                             and len(payload) >= 33 and payload[12:16] == b"IHDR"
                             and all(struct.unpack(">II", payload[16:24])))
                elif case.get("check") in ("dll_json", "dll_ollama_catalog", "dll_lms_catalog", "dll_sd_training", "dll_sd_training_setup"):
                    valid = False
                    if result.returncode == 0:
                        value = json.loads(result.stdout)
                        operation = request["operation"]
                        backend = request["backend"]
                        if case.get("check") == "dll_lms_catalog":
                            valid = (isinstance(value, dict) and isinstance(value.get("id"), str)
                                     and all(isinstance(value.get(key), str) for key in
                                             ("type", "publisher", "arch", "compatibility_type", "quantization", "state"))
                                     and type(value.get("max_context_length")) in (int, float)
                                     and check_sdk_response(request, result.stdout))
                        elif case.get("check") == "dll_ollama_catalog":
                            if operation == "version":
                                valid = isinstance(value.get("version"), str) and bool(value["version"])
                            elif operation in ("models", "running-models"):
                                models = value.get("models")
                                valid = (isinstance(models, list) and all(isinstance(m, dict) and
                                         isinstance(m.get("name"), str) and bool(m["name"]) for m in models))
                                if operation == "models":
                                    valid = valid and any(m["name"] == values["ollama_model"] for m in models)
                            elif operation == "show-model":
                                valid = isinstance(value.get("details"), dict) and isinstance(value.get("model_info"), dict)
                            elif operation == "get-model":
                                valid = value.get("id") == values["ollama_model"]
                            elif operation == "recommendations":
                                entries = value.get("recommendations")
                                valid = (isinstance(entries, list) and bool(entries) and all(
                                    isinstance(item, dict) and isinstance(item.get("model"), str)
                                    and isinstance(item.get("description"), str) for item in entries))
                            valid = valid and check_sdk_response(request, result.stdout)
                        elif backend == "koboldcpp" and operation in (
                                "image-progress", "image-result", "image-options", "image-models", "image-loras",
                                "image-samplers", "image-schedulers", "image-upscalers", "image-latent-upscale-modes"):
                            valid = check_sdk_response(request, result.stdout)
                        elif operation in ("slots", "slot", "stream-control", "stream-lookup", "server-action", "comfy") or (
                                operation == "stable-diffusion-api" and case.get("check") not in ("dll_sd_training", "dll_sd_training_setup")
                                and request.get("action") != "png-info"):
                            valid = check_sdk_response(request, result.stdout)
                        elif operation == "token-generation":
                            choices = value.get("choices", [])
                            valid = (value.get("output_mode") == request["body"].get("output_mode", "tokens")
                                     and isinstance(choices, list) and bool(choices)
                                     and all(isinstance(c, dict) and type(c.get("index")) is int for c in choices)
                                     and check_sdk_response(request, result.stdout))
                        elif operation == "derender":
                            choices = value.get("choices", [])
                            valid = (isinstance(choices, list) and bool(choices)
                                     and all(type(c.get("index")) is int and
                                             (isinstance(c.get("text"), str) or isinstance(c.get("message", {}).get("role"), str))
                                             for c in choices))
                        elif operation == "rerank":
                            items = value if isinstance(value, list) else value.get("results", [])
                            count = len(request["body"]["documents"])
                            valid = (isinstance(items, list) and bool(items)
                                     and len({item.get("index") for item in items}) == len(items)
                                     and all(type(item.get("index")) is int and 0 <= item["index"] < count
                                             and type(item.get("score", item.get("relevance_score"))) in (int, float)
                                             for item in items) and check_sdk_response(request, result.stdout))
                        elif operation == "batch-chat":
                            choices = value.get("choices", [])
                            valid = (isinstance(choices, list) and len(choices) == len(request["body"]["messages"])
                                     and sorted(c.get("index", -1) for c in choices) == list(range(len(choices)))
                                     and all(c.get("message", {}).get("role") == "assistant" for c in choices)
                                     and check_sdk_response(request, result.stdout))
                        elif operation in ("properties", "loras", "image-options", "image-loras", "image-latent-upscale-modes",
                                         "image-upscalers", "image-samplers", "image-schedulers", "image-models",
                                         "phonemes", "sb-status", "sb-models", "sb-refresh"):
                            valid = isinstance(value, (dict, list)) and check_sdk_response(request, result.stdout)
                        elif operation == "models":
                            entries = value.get("model_names" if backend == "text-generation-webui" else
                                                "models" if backend in ("ollama", "lm-studio") else "data")
                            if entries is None:
                                entries = value.get("data", value.get("models"))
                            valid = isinstance(entries, list) and (bool(entries) or backend == "text-generation-webui") and all(
                                (isinstance(item, str) and bool(item)) or
                                (isinstance(item, dict) and isinstance(item.get("name", item.get("id", item.get("key"))), str))
                                for item in entries)
                            if not valid:
                                print(case["id"], "model shape", list(value),
                                      [(key, type(item).__name__, list(item[0]) if isinstance(item, list) and item and isinstance(item[0], dict) else [])
                                       for key, item in value.items()], flush=True)
                            if valid:
                                valid = check_sdk_response(request, result.stdout)
                        elif operation == "billing":
                            valid = type(value.get("total_usage")) in (int, float) and value["total_usage"] >= 0
                        elif operation == "lora" and request["backend"] == "llama-cpp":
                            valid = value.get("success") is True
                        elif operation == "vertex-predict":
                            valid = isinstance(value.get("predictions"), list) and bool(value["predictions"])
                        elif operation == "health":
                            valid = value.get("status") == "ok" and check_sdk_response(request, result.stdout)
                        elif operation == "moderations":
                            items = value.get("results")
                            valid = isinstance(items, list) and bool(items) and all(
                                isinstance(item, dict) and type(item.get("flagged")) is bool
                                and isinstance(item.get("categories"), dict) and isinstance(item.get("category_scores"), dict)
                                for item in items)
                        elif operation == "logits":
                            logits = value.get("logits", value)
                            valid = isinstance(logits, dict) and bool(logits) and all(
                                type(score) in (int, float) for score in logits.values())
                        elif operation in ("generate", "completion"):
                            if backend == "ollama":
                                valid = value.get("done") is True and isinstance(value.get("response"), str)
                            elif backend == "koboldcpp":
                                valid = isinstance(value.get("results"), list) and bool(value["results"]) and isinstance(value["results"][0].get("text"), str)
                            elif backend == "llama-cpp":
                                valid = (isinstance(value.get("content"), str) and bool(value["content"])) if operation == "completion" else (
                                    isinstance(value.get("choices"), list) and bool(value["choices"])
                                    and isinstance(value["choices"][0].get("text"), str))
                            else:
                                choices = value.get("choices")
                                valid = isinstance(choices, list) and bool(choices) and isinstance(choices[0].get("text"), str)
                        elif operation.startswith("count-") and operation.endswith("-tokens"):
                            count = value.get("input_tokens", (value.get("response") or {}).get("input_tokens"))
                            valid = type(count) is int and count > 0
                        elif operation == "version":
                            valid = isinstance(value.get("version"), str) and bool(value["version"])
                        elif operation == "running-models":
                            valid = isinstance(value.get("models"), list)
                        elif operation == "show-model":
                            valid = isinstance(value.get("details"), dict) and isinstance(value.get("capabilities"), list)
                        elif operation == "get-model":
                            valid = value.get("id") == request.get("model") and value.get("object") == "model"
                        elif operation == "model-info":
                            valid = isinstance(value.get("model_name"), str) and isinstance(value.get("lora_names"), list)
                        elif operation in ("apply-template", "chat-prompt"):
                            valid = isinstance(value.get("prompt"), str) and "Hello" in value["prompt"]
                        elif operation == "systemone":
                            answers = value.get("answers")
                            questions = request["body"]["questions"]
                            valid = (isinstance(answers, dict) and all(key in answers for key in questions)
                                     and (backend == "lm-studio" or all(isinstance(answers[key], dict) for key in questions)))
                            if backend == "ollama":
                                usage = value.get("usage") or {}
                                valid = (valid and value.get("model") == request["body"]["model"]
                                         and all(type(usage.get(key)) is int and usage[key] >= 0
                                                 for key in ("input_tokens", "output_tokens")))
                            if valid and backend == "vllm":
                                valid = check_sdk_response(request, result.stdout)
                        elif operation == "decision":
                            answers = value.get("answers")
                            valid = isinstance(answers, list) and len(answers) == len(request["body"]["questions"])
                        elif operation == "messages":
                            valid = (value.get("type") == "message" and value.get("role") == "assistant"
                                     and isinstance(value.get("content"), list) and bool(value["content"])
                                     and any(block.get("type") in ("text", "thinking", "tool_use")
                                             for block in value["content"] if isinstance(block, dict)))
                            choice = request.get("body", {}).get("tool_choice") or {}
                            if backend == "vllm" and choice.get("type") == "tool":
                                valid = valid and any(isinstance(block, dict) and block.get("type") == "tool_use"
                                                      and block.get("name") == choice.get("name")
                                                      and isinstance(block.get("input"), dict)
                                                      for block in value["content"])
                        elif operation == "chat":
                            if backend == "ollama":
                                valid = value.get("done") is True and isinstance(value.get("message", {}).get("content"), str)
                            elif backend == "lm-studio" and request.get("parameters", {}).get("http_path") not in (
                                    "/v1/chat/completions", "/api/v0/chat/completions"):
                                valid = isinstance(value.get("output"), list) and bool(value["output"])
                            else:
                                choices = value.get("choices")
                                valid = isinstance(choices, list) and bool(choices) and isinstance(
                                    choices[0].get("message", {}).get("content"), str)
                        elif operation in ("transcribe", "translate"):
                            valid = isinstance(value.get("text"), str) and bool(value["text"].strip())
                        elif operation == "tg-image":
                            valid = valid_textgen_image_response(request, value) and check_sdk_response(request, result.stdout)
                        elif operation == "embeddings":
                            valid = (isinstance(value.get("data"), list) and bool(value["data"])
                                     and check_sdk_response(request, result.stdout))
                        elif operation == "pooling":
                            items = value.get("data")
                            valid = (isinstance(items, list) and bool(items)
                                     and all(type(item.get("index")) is int and "data" in item for item in items))
                        elif operation == "classify" and backend == "vllm":
                            items = value.get("data")
                            source = request["body"]["input"]
                            count = len(source) if isinstance(source, list) and source and not isinstance(source[0], int) else 1
                            valid = (isinstance(items, list) and len(items) == count
                                     and {item.get("index") for item in items} == set(range(count))
                                     and all(isinstance(item.get("probs"), list)
                                             and len(item["probs"]) == item.get("num_classes", 0) > 0
                                             and (item.get("label") is None or isinstance(item["label"], str))
                                             for item in items))
                        elif operation == "voices" and backend == "vllm":
                            valid = (isinstance(value, dict) and isinstance(value.get("voices"), list)
                                     and isinstance(value.get("uploaded_voices"), list))
                        elif operation in ("score", "generative-score"):
                            items = value.get("data")
                            valid = (isinstance(items, list) and bool(items) and all(
                                item.get("object") == "score" and type(item.get("index")) is int
                                and type(item.get("score")) in (int, float) for item in items))
                        elif operation == "cohere-chat":
                            valid = isinstance(value.get("message"), dict) and bool(value.get("id"))
                        elif operation == "cohere-embed":
                            vectors = value.get("embeddings", {}).get("float")
                            valid = (bool(value.get("id")) and isinstance(value.get("meta"), dict)
                                     and value.get("texts") == request["body"]["texts"]
                                     and isinstance(vectors, list) and len(vectors) == len(value["texts"])
                                     and all(isinstance(vector, list) and bool(vector) for vector in vectors))
                        elif operation == "render":
                            valid = (isinstance(value, dict) and isinstance(value.get("token_ids"), list)
                                     and bool(value["token_ids"]))
                        elif operation == "comfy":
                            valid = isinstance(value.get("system"), dict) and isinstance(value.get("devices"), list)
                        elif operation == "stable-diffusion-api":
                            if case.get("check") in ("dll_sd_training", "dll_sd_training_setup"):
                                if request.get("action", "").startswith("create-"):
                                    info = value.get("info")
                                    valid = isinstance(info, str) and info.startswith(
                                        "create " + ("embedding" if request["action"] == "create-embedding" else "hypernetwork") + " filename: ")
                                else:
                                    info = value.get("info", "")
                                    valid = isinstance(info, str) and "complete:" in info and "error: None" in info
                                    if not valid:
                                        print(case["id"], "upstream training incomplete", flush=True)
                            elif request.get("action") == "png-info":
                                valid = (isinstance(value.get("info"), str) and isinstance(value.get("items"), dict)
                                         and isinstance(value.get("parameters"), dict))
                            else:
                                valid = isinstance(value.get("sd_model_checkpoint"), str)
                            if valid:
                                valid = check_sdk_response(request, result.stdout)
                        elif operation == "compact":
                            valid = (isinstance(value, dict) and value.get("object") == "response.compaction"
                                     and isinstance(value.get("output"), list) and bool(value["output"]))
                        elif operation == "responses":
                            status = value.get("status")
                            details = value.get("incomplete_details") or {}
                            valid = (value.get("object") == "response" and isinstance(value.get("id"), str)
                                     and (status == "completed" or (status == "incomplete" and details.get("reason") == "max_output_tokens"))
                                     and isinstance(value.get("output"), list) and bool(value["output"]))
                            if not valid:
                                print(case["id"], "response shape", [(key, type(item).__name__) for key, item in value.items()],
                                      "status", value.get("status"), "object", value.get("object"), flush=True)
                        if valid:
                            valid = check_sdk_response(request, result.stdout)
                            if not valid and operation == "voices":
                                print(case["id"], "voice registry shape", response_shape(value), flush=True)
                            if not valid and operation == "derender":
                                print(case["id"], "derender schema shape", list(value),
                                      [[(key, type(item).__name__) for key, item in choice.items()]
                                       for choice in value.get("choices", [])], flush=True)
                            if not valid and operation in ("moderations", "logits"):
                                print(case["id"], "SDK response rejected", response_shape(value), flush=True)
                            if not valid and operation == "transcribe":
                                print(case["id"], "transcription schema shape", response_shape(value), flush=True)
                else:
                    valid = False
                    if result.returncode == 0:
                        try:
                            with wave.open(io.BytesIO(result.stdout), "rb") as audio:
                                frames = audio.getnframes()
                                valid = (audio.getnchannels() > 0 and audio.getframerate() > 0 and frames > 0
                                         and len(audio.readframes(frames)) == frames * audio.getnchannels() * audio.getsampwidth())
                        except (wave.Error, EOFError):
                            pass
                if not valid:
                    print(case["id"], "DLL exit", result.returncode, "response bytes", len(result.stdout),
                          "status", re.findall(rb"Hermit status (\d+), HTTP (\d+)", result.stderr), flush=True)
                results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid,
                                **({"check": case["check"]} if case.get("check") in ("dll_png", "dll_image") else {}),
                                **({"path": request["parameters"]["http_path"]} if args.group in
                                   ("dll-live-vllm-score-aliases", "dll-live-vllm-rerank-aliases") else {})})
            finally:
                request_file.unlink(missing_ok=True)
            continue
        if case.get("response_step"):
            step = case["response_step"]
            sdk_request = None
            if step in ("create", "create_stream"):
                body = {"model": "hermit-live", "input": "Count upwards from one.", "max_output_tokens": 512,
                        "ignore_eos": True, "store": True, "background": True}
                if step == "create_stream":
                    body["max_output_tokens"] = 8
                    body["stream"] = True
                command = [str(args.hermit), "responses", "create", *common, "--request-json", json.dumps(body)]
                sdk_request = {"backend": args.backend, "operation": "responses", "body": body}
            else:
                response_id = values.get("live_response_id", "")
                if not re.fullmatch(r"[A-Za-z0-9_-]+", response_id):
                    results.append({"id": case["id"], "case_index": case_index, "exit": 1, "valid": False})
                    continue
                path = "/v1/responses/" + response_id + ("/cancel" if step == "cancel" else "")
                action = "cancel" if step == "cancel" else "get"
                body = {"response_id": response_id}
                if step == "stream":
                    body.update(stream=True, starting_after=0)
                command = [str(args.hermit), "responses", action, *common, "--request-json", json.dumps(body)]
                sdk_request = {"backend": args.backend, "operation": "response-" + action, "body": body}
            if case.get("sdk_response"):
                request_file = fixture.with_suffix(".jsonl")
                request_file.write_text(json.dumps(sdk_request) + "\n", encoding="utf-8")
                command = [str(args.hermit.resolve().parent / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                           str(args.hermit.resolve().parent / "hermit_library.dll"), str(request_file), "1",
                           "--host", "127.0.0.1", "--port", str(args.port)]
                if step in ("stream", "create_stream"):
                    command.append("--stream")
            result = subprocess.run(command, capture_output=True, timeout=120, env=env)
            if case.get("sdk_response"):
                request_file.unlink(missing_ok=True)
            if step == "stream":
                valid = result.returncode == 0 and (validate_sdk_stream(sdk_request, result.stdout)
                    if case.get("sdk_response") else validate_sdk_stream(
                        {"backend": "vllm", "operation": "response-get", "body": body}, result.stdout))
                if not valid:
                    kinds = []
                    for line in result.stdout.splitlines():
                        if line.startswith(b"data:"):
                            try:
                                kind = json.loads(line[5:]).get("type")
                                kinds.append(kind if isinstance(kind, str) and re.fullmatch(r"[a-z_.]+", kind) else "other")
                            except (ValueError, AttributeError):
                                kinds.append("invalid")
                    stderr = result.stderr.decode("utf-8", errors="replace")
                    categories = [label for label in ("usage", "configuration", "runtime", "exception", "logic", "HTTP", "SSE", "stream", "response_id", "retrieval", "option") if label.lower() in stderr.lower()]
                    print("Stream diagnostics", {"exit": result.returncode, "events": kinds[:30],
                          "bytes": len(result.stdout), "diagnostic_categories": categories}, flush=True)
                print(case["id"], step, "passed" if valid else "failed", flush=True)
                results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid,
                                "check": "dll_response_stream" if case.get("sdk_response") else "response_stream"})
                continue
            try:
                if step == "create_stream":
                    events = [json.loads(line[5:]) for line in result.stdout.splitlines() if line.startswith(b"data:")]
                    value = next(event["response"] for event in events if isinstance(event.get("response"), dict))
                    valid_stream = validate_sdk_stream(sdk_request, result.stdout)
                    if not valid_stream or result.returncode:
                        print("Creation stream diagnostics", {"exit": result.returncode,
                              "events": [event.get("type") for event in events][:30],
                              "stream_valid": valid_stream}, flush=True)
                else:
                    value = json.loads(result.stdout)
                    valid_stream = True
                valid = result.returncode == 0 and isinstance(value.get("id"), str) and bool(value["id"])
                valid = valid and valid_stream
                if step in ("create", "create_stream") and valid:
                    values["live_response_id"] = value["id"]
                    valid = value.get("status") in ("queued", "in_progress", "completed") if step == "create_stream" else value.get("status") in ("queued", "in_progress")
                elif valid:
                    valid = value["id"] == values.get("live_response_id")
                if step in ("cancel", "verify_cancel"):
                    valid = valid and value.get("status") == "cancelled"
                if valid and case.get("sdk_response"):
                    valid = valid_stream if step == "create_stream" else check_sdk_response(sdk_request, result.stdout)
            except (ValueError, AttributeError, StopIteration, KeyError):
                valid = False
            print(case["id"], step, "passed" if valid else "failed", flush=True)
            results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid,
                            **({"check": "dll_response_create" if step == "create" else "dll_response_" + step}
                               if case.get("sdk_response") else {})})
            continue
        if case.get("task_step"):
            step = case["task_step"]
            path = "/tools/tasks"
            method = "GET"
            body = None
            if step == "create":
                command = [str(args.hermit), "backend-api", "stream", *common, "--http-method", "POST",
                    "--http-path", "/tools", "--http-headers", json.dumps({"X-Conversation-Id": conversation}),
                    "--request-json", json.dumps({"tool": "exec_shell_command", "stream": True,
                        "params": {"description": "Local test", "command": "ping -n 20 127.0.0.1 >nul"}})]
                process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
                try:
                    for _ in range(32):
                        line = process.stdout.readline()
                        if line.startswith(b"data:"):
                            event = json.loads(line[5:])
                            task_id = event.get("exec_id")
                            if task_id is not None:
                                break
                    if task_id is None:
                        raise RuntimeError("No tool execution ID")
                    result = subprocess.run([str(args.hermit), "backend-api", "request", *common,
                        "--http-method", "POST", "--http-path", path, "--request-json",
                        json.dumps({"conv_id": conversation, "from_exec_id": task_id})], capture_output=True, timeout=15, env=env)
                    task = json.loads(result.stdout)
                    valid = (result.returncode == 0 and task.get("id") == task_id
                             and task.get("conv_id") == conversation and task.get("status") == "running")
                finally:
                    process.terminate()
                    process.wait(timeout=10)
                    process.stdout.close()
            else:
                if step == "events":
                    command = [str(args.hermit), "backend-api", "stream", *common, "--http-method", "GET",
                        "--http-path", path + "/events?conv_ids=" + conversation]
                    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
                    try:
                        line = process.stdout.readline()
                        snapshot = json.loads(line[5:]) if line.startswith(b"data:") else {}
                        valid = (snapshot.get("event") == "snapshot" and any(
                            task.get("id") == task_id and task.get("conv_id") == conversation
                            for task in snapshot.get("tasks", []) if isinstance(task, dict)))
                    finally:
                        process.terminate()
                        process.wait(timeout=10)
                        process.stdout.close()
                else:
                    method = "DELETE" if step == "stop" else "GET"
                    path += ("" if step == "stop" else "/output") + f"?conv_id={conversation}&id={task_id}&from=0"
                    result = subprocess.run([str(args.hermit), "backend-api", "request", *common,
                        "--http-method", method, "--http-path", path], capture_output=True, timeout=15, env=env)
                    task = json.loads(result.stdout)
                    valid = result.returncode == 0 and task.get("id") == task_id and task.get("conv_id") == conversation
                    if step == "stop":
                        valid = valid and task.get("status") == "stopped"
                    else:
                        valid = (valid and isinstance(task.get("output"), str)
                                 and type(task.get("next")) is int and task["next"] >= len(task["output"].encode())
                                 and type(task.get("skipped")) is int and task["skipped"] >= 0)
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1, "valid": valid})
            continue
        if case["command"][0] == "generate" and args.backend == "style-bert-vits2":
            common = ["--style-bert-vits2-host", "127.0.0.1", "--style-bert-vits2-port", str(args.port), "--config", ""]
        if case["command"][0] == "generate" and args.backend == "stable-diffusion-webui":
            common = ["--stable-diffusion-webui-host", "127.0.0.1", "--stable-diffusion-webui-port", str(args.port), "--config", ""]
            if not any(option in options for option in ("--stable-diffusion-webui-negative-prompt", "--stable-diffusion-webui-negative-prompt-file")):
                options += ["--stable-diffusion-webui-negative-prompt-file", values["negative_prompt_file"]]
        if "derender_source" in case:
            source = json.loads(values["generated_tokens"])
            payload = ({"generate_responses": [source], "completion_request": {"prompt": "Hello"}}
                       if case["derender_source"] == "completion" else
                       {"generate_response": source, "chat_request": {"messages": [{"role": "user", "content": "Hello"}]}})
            options = ["--http-path", case["path"], "--request-json", json.dumps(payload)]
        if case.get("abort_active"):
            request_id = "hermit-live-" + uuid.uuid4().hex
            payload = {"request_id": request_id, "token_ids": [1, 2],
                       "sampling_params": {"max_tokens": 1900, "ignore_eos": True},
                       "output_mode": "tokens", "stream": True}
            from urllib import request as http
            request = http.Request(f"http://127.0.0.1:{args.port}/inference/v1/generate",
                data=json.dumps(payload).encode(), headers={"Content-Type": "application/json"})
            valid = False
            try:
                with http.urlopen(request, timeout=120) as stream:
                    first = stream.readline()
                    if first.startswith(b"data:") and b"[DONE]" not in first:
                        abort = subprocess.run([str(args.hermit), "server", "abort-token-requests", *common,
                            *(["--http-path", case["abort_path"]] if case.get("abort_path") else []),
                            "--vllm-server-abort-request-ids", "generate-tokens-" + request_id],
                            capture_output=True, timeout=30, env=env)
                        remaining = stream.read()
                        valid = abort.returncode == 0 and b"data: [DONE]" in remaining and b'"length"' not in remaining
            except (OSError, subprocess.TimeoutExpired):
                pass
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1, "valid": valid})
            continue
        command = [str(args.hermit), *case["command"], *common, *options]
        if case.get("check") == "pause_lifecycle":
            def pause_action(action, options=()):
                return subprocess.run([str(args.hermit), "server", action, *common, *options],
                                      capture_output=True, timeout=case.get("timeout", 120), env=env)

            def paused_state(result, expected):
                try:
                    return result.returncode == 0 and json.loads(result.stdout).get("is_paused") is expected
                except (ValueError, AttributeError):
                    return False

            pause_results = dict.fromkeys(("VLLM-087", "VLLM-021", "VLLM-086"), True)
            for mode in ("abort", "wait", "keep"):
                started = threading.Event()
                stream_result = {}

                def generate_during_pause():
                    from urllib import request as http
                    payload = {"model": "hermit-live", "prompt": "Count from one upward.",
                               "max_tokens": 128 if mode == "wait" else 1900,
                               "ignore_eos": True, "stream": True}
                    request = http.Request(f"http://127.0.0.1:{args.port}/v1/completions",
                                           data=json.dumps(payload).encode(), headers={"Content-Type": "application/json"})
                    try:
                        reasons = []
                        done = False
                        with http.urlopen(request, timeout=120) as response:
                            for line in response:
                                if not line.startswith(b"data:"):
                                    continue
                                data = line[5:].strip()
                                if data == b"[DONE]":
                                    done = True
                                    break
                                event = json.loads(data)
                                for choice in event.get("choices", []):
                                    if choice.get("finish_reason"):
                                        reasons.append(choice["finish_reason"])
                                stream_result["events"] = stream_result.get("events", 0) + 1
                                started.set()
                        stream_result.update(done=done, reasons=reasons)
                    except (OSError, ValueError):
                        stream_result["failed"] = True
                    finally:
                        started.set()

                worker = threading.Thread(target=generate_during_pause, daemon=True)
                worker.start()
                if not started.wait(30) or stream_result.get("failed"):
                    pause_results["VLLM-021"] = False
                    worker.join(125)
                    continue
                initial = pause_action("is-paused")
                paused = pause_action("pause", ["--vllm-server-pause-mode", mode])
                try:
                    during = pause_action("is-paused")
                    if mode == "keep":
                        # Allow already buffered events to drain before checking the freeze.
                        time.sleep(1.0)
                        event_count = stream_result.get("events", 0)
                        time.sleep(0.5)
                        later_count = stream_result.get("events", 0)
                        mode_valid = worker.is_alive() and later_count == event_count
                        print("pause keep buffered events", event_count, later_count, "alive", worker.is_alive(), flush=True)
                    else:
                        worker.join(5)
                        mode_valid = not worker.is_alive()
                finally:
                    resumed = pause_action("resume")
                final = pause_action("is-paused")
                worker.join(125)
                stream_valid = (not worker.is_alive() and stream_result.get("done")
                                and stream_result.get("reasons") == (["abort"] if mode == "abort" else ["length"]))
                print("pause mode", mode, "stream done", bool(stream_result.get("done")),
                      "finish reasons", [r for r in stream_result.get("reasons", []) if r in ("abort", "length", "stop", "error", "repetition")],
                      "worker alive", worker.is_alive(), "failed", bool(stream_result.get("failed")), flush=True)
                pause_results["VLLM-087"] &= paused_state(initial, False) and paused_state(during, True) and paused_state(final, False)
                pause_results["VLLM-021"] &= paused.returncode == 0 and paused_state(during, True) and bool(stream_valid) and mode_valid
                pause_results["VLLM-086"] &= resumed.returncode == 0 and paused_state(final, False)

            valid = pause_results[case["id"]]
            print(case["id"], "pause resume lifecycle", "passed" if valid else "failed", flush=True)
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                            "valid": valid, "check": case["check"]})
            continue
        if case.get("check") == "pause_lifecycle_result":
            valid = pause_results[case["id"]]
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                            "valid": valid, "check": case["check"]})
            continue
        if case.get("check") == "sleep_lifecycle":
            def server_action(action, options=()):
                return subprocess.run([str(args.hermit), "server", action, *common, *options],
                                      capture_output=True, timeout=case.get("timeout", 600), env=env)

            awake = server_action("is-sleeping")
            sleeping = server_action("sleep", ["--vllm-server-sleep-level", "0"])
            try:
                asleep = server_action("is-sleeping")
                released = server_action("release-kv-cache")
            finally:
                restored = server_action("wake-up", ["--vllm-server-wake-up-tags", "kv_cache",
                                                     "--vllm-server-wake-up-tags", "scheduling"])
            final = server_action("is-sleeping")
            offloaded = server_action("sleep", ["--vllm-server-sleep-level", "1", "--vllm-server-sleep-mode", "wait"])
            try:
                offloaded_state = server_action("is-sleeping")
            finally:
                onloaded = server_action("wake-up", ["--vllm-server-wake-up-tags", "weights",
                                                       "--vllm-server-wake-up-tags", "kv_cache",
                                                       "--vllm-server-wake-up-tags", "scheduling"])
            ready_state = server_action("is-sleeping")
            def response_field(result, field, expected):
                try:
                    return result.returncode == 0 and json.loads(result.stdout).get(field) == expected
                except (ValueError, AttributeError):
                    return False

            sleep_results = {
                "VLLM-024": response_field(awake, "is_sleeping", False) and response_field(asleep, "is_sleeping", True) and response_field(final, "is_sleeping", False),
                "VLLM-025": (response_field(sleeping, "status", "sleeping") and response_field(offloaded, "status", "sleeping")
                             and response_field(offloaded_state, "is_sleeping", True)
                             and response_field(onloaded, "status", "awake") and response_field(ready_state, "is_sleeping", False)),
                "VLLM-027": response_field(released, "status", "kv_cache_released"),
                "VLLM-026": response_field(restored, "status", "awake"),
            }
            valid = sleep_results[case["id"]]
            print(case["id"], "sleep release wake lifecycle", "passed" if valid else "failed", flush=True)
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                            "valid": valid, "check": case["check"]})
            continue
        if case.get("check") == "sleep_lifecycle_result":
            valid = sleep_results[case["id"]]
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                            "valid": valid, "check": case["check"]})
            continue
        if case.get("check") in ("weight_checker_lifecycle", "weight_checker_reset"):
            def check_weights(payload):
                return subprocess.run([str(args.hermit), "server", "weight-checker", *common,
                    "--vllm-server-weight-checker-options", json.dumps(payload)],
                    capture_output=True, timeout=case.get("timeout", 600), env=env)

            checksum = check_weights({"action": "checksum"})
            baseline = json.loads(checksum.stdout).get("checksums", {}) if checksum.returncode == 0 else {}
            valid = (bool(baseline) and all(isinstance(k, str) and re.fullmatch(r"[0-9a-fA-F]{64}", v)
                                           for k, v in baseline.items()))
            if valid:
                matched = check_weights({"action": "compare", "baseline": baseline})
                changed = dict(baseline)
                key = next(iter(changed))
                changed[key] = ("0" if changed[key][0] != "0" else "1") + changed[key][1:]
                mismatched = check_weights({"action": "compare", "baseline": changed})
                valid = (matched.returncode == 0 and mismatched.returncode == 0
                         and json.loads(matched.stdout) == {"match": True, "mismatches": []}
                         and json.loads(mismatched.stdout) == {"match": False, "mismatches": [key]})
                if valid and case["check"] == "weight_checker_reset":
                    # This task owns a disposable server. Never reset a shared model.
                    reset = check_weights({"action": "reset"})
                    after = check_weights({"action": "compare", "baseline": baseline})
                    comparison = json.loads(after.stdout) if after.returncode == 0 else {}
                    valid = (reset.returncode == 0 and json.loads(reset.stdout) == {"status": "reset"}
                             and comparison.get("match") is False
                             and bool(comparison.get("mismatches")))
            print(case["id"], "weight checksum and comparison", "passed" if valid else "failed", flush=True)
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                            "valid": valid, "check": case["check"]})
            continue
        if case.get("check") == "model_stream_offset":
            conversation_id = values["session_id"]
            seed = subprocess.run([str(args.hermit), "completion", "create", *common,
                "--request-json", json.dumps({"prompt": "Count from one to ten.", "stream": True, "n_predict": 32}),
                "--llama-cpp-conversation-id", conversation_id], capture_output=True, timeout=120, env=env)
            valid = False
            if seed.returncode == 0 and seed.stdout.startswith(b"data:") and len(seed.stdout) > 17:
                resumed = subprocess.run(command, capture_output=True, timeout=120, env=env)
                lookup = subprocess.run([str(args.hermit), "stream-session", "lookup", *common,
                    "--request-json", json.dumps({"conversation_ids": [conversation_id]})],
                    capture_output=True, timeout=30, env=env)
                sessions = json.loads(lookup.stdout) if lookup.returncode == 0 else []
                cancelled = subprocess.run([str(args.hermit), "stream-session", "cancel", *common,
                    "--llama-cpp-conversation-id", conversation_id], capture_output=True, timeout=30, env=env)
                unavailable = subprocess.run([str(args.hermit), "stream-session", "resume", *common,
                    "--llama-cpp-conversation-id", conversation_id], capture_output=True, timeout=30, env=env)
                from urllib import request as http, error as http_error
                target = (f"http://127.0.0.1:{args.port}/v1/stream?"
                          + urllib.parse.urlencode({"conv_id": conversation_id, "from": 0}))
                try:
                    with http.urlopen(target, timeout=10):
                        missing_status = 200
                except http_error.HTTPError as error:
                    missing_status = error.code
                valid = (resumed.returncode == 0 and resumed.stdout == seed.stdout[17:]
                         and any(s.get("conversation_id") == conversation_id and s.get("is_done") is True
                                 and s.get("total_bytes", 0) >= len(seed.stdout) for s in sessions)
                         and cancelled.returncode == 0 and unavailable.returncode == 1
                         and not unavailable.stdout and missing_status == 404)
            print(case["id"], "offset replay", "passed" if valid else "failed", flush=True)
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                            "valid": valid, "check": "model_stream_offset"})
            continue
        if case["id"] == "VLLM-107" and args.group == "vllm-omni-video":
            deadline = time.monotonic() + case.get("timeout", 600)
            while time.monotonic() < deadline:
                status = subprocess.run([str(args.hermit), "videos", "show", *common,
                    "--video-id", values["live_video_id"]], capture_output=True, timeout=30, env=env)
                if status.returncode:
                    raise RuntimeError("Video status failed")
                state = json.loads(status.stdout).get("status")
                if state == "completed":
                    break
                if state == "failed":
                    raise RuntimeError("Video generation failed")
                time.sleep(1)
            else:
                raise TimeoutError("Video generation timed out")
        if case.get("check") == "sidecar_delete":
            model = "ggml-org/SmolVLM-256M-Instruct-GGUF:Q8_0"
            downloaded = subprocess.run([str(args.hermit), "models", "download", *common,
                "--model-action-json", json.dumps({"model": model, "sidecars": ["mmproj"]})],
                capture_output=True, timeout=120, env=env)
            deadline = time.monotonic() + case.get("timeout", 300)
            ready = False
            while downloaded.returncode == 0 and time.monotonic() < deadline:
                listed = subprocess.run([str(args.hermit), "models", "list", *common,
                    "--models-target", "/models?reload=1"], capture_output=True, timeout=30, env=env)
                if listed.returncode == 0:
                    for item in json.loads(listed.stdout).get("data", []):
                        if (item.get("id") == model and "mmproj" in item.get("sidecars", [])
                                and item.get("status", {}).get("value") == "unloaded"):
                            ready = True
                if ready:
                    break
                time.sleep(1)
            valid = False
            if ready:
                subprocess.run([str(args.hermit), "models", "unload", *common, "--model", model],
                               capture_output=True, timeout=120, env=env)
                # Unload can report an error when the model is already unloaded.
                listed = subprocess.run([str(args.hermit), "models", "list", *common,
                    "--models-target", "/models?reload=1"], capture_output=True, timeout=30, env=env)
                unloaded = listed.returncode == 0 and any(
                    item.get("id") == model and item.get("status", {}).get("value") == "unloaded"
                    for item in json.loads(listed.stdout).get("data", []))
                if unloaded:
                    deleted = subprocess.run(command, capture_output=True, timeout=120, env=env)
                    listed = subprocess.run([str(args.hermit), "models", "list", *common,
                        "--models-target", "/models?reload=1"], capture_output=True, timeout=30, env=env)
                    if deleted.returncode == 0 and listed.returncode == 0:
                        valid = any(item.get("id") == model and "mmproj" not in item.get("sidecars", [])
                                    for item in json.loads(listed.stdout).get("data", []))
                subprocess.run([str(args.hermit), "models", "delete", *common, "--model", model],
                               capture_output=True, timeout=120, env=env)
            print(case["id"], "sidecar removal", "passed" if valid else "failed", "ready", ready, flush=True)
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1,
                            "valid": valid, "check": "sidecar_delete"})
            continue
        if case.get("check") in ("model_lifecycle_events", "model_download_events", "model_download_interrupt"):
            events = queue.Queue()
            process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)

            def read_model_events():
                for line in iter(process.stdout.readline, b""):
                    if line.startswith(b"data:"):
                        try:
                            events.put(json.loads(line[5:]))
                        except ValueError:
                            events.put(None)
                events.put(None)

            reader = threading.Thread(target=read_model_events, daemon=True)
            reader.start()
            model = case["trigger_model"]
            states = []
            valid = False
            try:
                # Allow the subscription to connect before triggering state changes.
                time.sleep(0.5)
                if case["check"] in ("model_download_events", "model_download_interrupt"):
                    result = subprocess.run([str(args.hermit), "models", "download", *common,
                        "--model-action-json", json.dumps({"model": model, "sidecars": []})],
                        capture_output=True, timeout=120, env=env)
                    deadline = time.monotonic() + case.get("timeout", 240)
                    while result.returncode == 0 and time.monotonic() < deadline:
                        try:
                            event = events.get(timeout=max(0.01, deadline - time.monotonic()))
                        except queue.Empty:
                            break
                        if event is None:
                            break
                        if event.get("model") == model:
                            states.append(event.get("event"))
                            if states[-1] == "download_progress":
                                progress = event.get("data", {})
                                progress = progress.get("progress", progress) if isinstance(progress, dict) else {}
                                if not isinstance(progress, dict) or not any(
                                        isinstance(part, dict) and type(part.get("done")) is int
                                        and type(part.get("total")) is int
                                        and 0 <= part["done"] <= part["total"] for part in progress.values()):
                                    raise ValueError("Invalid download progress event")
                                if case["check"] == "model_download_interrupt":
                                    result = subprocess.run([str(args.hermit), "models", "unload", *common,
                                        "--model", model], capture_output=True, timeout=120, env=env)
                                    if result.returncode:
                                        break
                                    # The server reports an intentional pause as download_failed/stopped.
                                    while time.monotonic() < deadline:
                                        try:
                                            paused = events.get(timeout=max(0.01, deadline - time.monotonic()))
                                        except queue.Empty:
                                            break
                                        if paused is None:
                                            break
                                        if paused.get("model") == model and paused.get("event") == "download_failed":
                                            valid = paused.get("data", {}).get("stopped") is True
                                            break
                                    break
                            if states[-1] in ("download_finished", "download_failed"):
                                break
                    if case["check"] == "model_download_events":
                        valid = ("download_progress" in states and "download_finished" in states
                                 and "download_failed" not in states)
                    if valid and case["check"] == "model_download_events":
                        listed = subprocess.run([str(args.hermit), "models", "list", *common,
                            "--models-target", "/models?reload=1"], capture_output=True, timeout=30, env=env)
                        inventory = json.loads(listed.stdout) if listed.returncode == 0 else {}
                        valid = any(item.get("id") == model for item in inventory.get("data", []))
                        deleted = subprocess.run([str(args.hermit), "models", "delete", *common, "--model", model],
                                                 capture_output=True, timeout=120, env=env)
                        listed = subprocess.run([str(args.hermit), "models", "list", *common,
                            "--models-target", "/models?reload=1"], capture_output=True, timeout=30, env=env)
                        inventory = json.loads(listed.stdout) if listed.returncode == 0 else {}
                        valid = (valid and deleted.returncode == 0 and listed.returncode == 0
                                 and not any(item.get("id") == model for item in inventory.get("data", [])))
                    elif valid:
                        resumed = subprocess.run([str(args.hermit), "models", "download", *common,
                            "--model-action-json", json.dumps({"model": model, "sidecars": []})],
                            capture_output=True, timeout=120, env=env)
                        finished = False
                        while resumed.returncode == 0 and time.monotonic() < deadline:
                            try:
                                event = events.get(timeout=max(0.01, deadline - time.monotonic()))
                            except queue.Empty:
                                break
                            if event is None:
                                break
                            if event.get("model") == model and event.get("event") == "download_finished":
                                finished = True
                                break
                        deleted = subprocess.run([str(args.hermit), "models", "delete", *common, "--model", model],
                                                 capture_output=True, timeout=120, env=env)
                        valid = resumed.returncode == 0 and finished and deleted.returncode == 0
                for action, target in (() if case["check"] != "model_lifecycle_events" else
                                       (("load", "loaded"), ("unload", "unloaded"))):
                    result = subprocess.run([str(args.hermit), "models", action, *common, "--model", model],
                                            capture_output=True, timeout=120, env=env)
                    if result.returncode:
                        break
                    deadline = time.monotonic() + case.get("timeout", 30)
                    while time.monotonic() < deadline:
                        try:
                            event = events.get(timeout=max(0.01, deadline - time.monotonic()))
                        except queue.Empty:
                            break
                        if event is None:
                            break
                        if event.get("model") == model and event.get("event") in ("model_status", "status_change"):
                            status = event.get("data", {}).get("status")
                            states.append(status)
                            if status == target:
                                break
                    if target not in states:
                        break
                if case["check"] == "model_lifecycle_events":
                    valid = "loaded" in states and "unloaded" in states
                print(case["id"], "model events", sorted(set(states)), flush=True)
            finally:
                if process.poll() is None:
                    process.terminate()
                process.wait(timeout=10)
                reader.join(5)
                process.stdout.close()
            results.append({"id": case["id"], "case_index": case_index,
                            "exit": 0 if valid else 1, "valid": valid, "check": case["check"]})
            continue
        if case.get("check") == "first_model_event":
            process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
            frame = []
            def read_event():
                for _ in range(32):
                    line = process.stdout.readline()
                    if not line:
                        return
                    if line.startswith(b"data:"):
                        frame.append(line[5:].strip())
                        return
            reader = threading.Thread(target=read_event, daemon=True)
            reader.start()
            # Router clients may wait for a change when no previous event exists.
            time.sleep(0.5)
            if reader.is_alive() and case.get("trigger_model"):
                subprocess.run([str(args.hermit), "models", "load", *common, "--model", case["trigger_model"]],
                    capture_output=True, timeout=120, env=env)
            reader.join(case.get("timeout", 30))
            process.terminate()
            process.wait(timeout=10)
            reader.join(5)
            process.stdout.close()
            try:
                event = json.loads(frame[0]) if frame else {}
                valid = bool(event.get("event") and event.get("model"))
            except (ValueError, AttributeError):
                valid = False
            results.append({"id": case["id"], "case_index": case_index, "exit": 0 if valid else 1, "valid": valid})
            continue
        try:
            deadline = time.monotonic() + case.get("timeout", 120)
            while True:
                result = subprocess.run(command, capture_output=True, timeout=max(1, deadline - time.monotonic()), env=env)
                if case.get("check") == "completed_checkpoint" and result.returncode and time.monotonic() < deadline:
                    if b"503" in result.stderr:
                        time.sleep(1)
                        continue
                if not case.get("poll") or result.returncode:
                    break
                response = json.loads(result.stdout.decode("utf-8-sig"))
                if response.get("status") not in ("created", "running"):
                    break
                if time.monotonic() >= deadline:
                    raise subprocess.TimeoutExpired(command, case.get("timeout", 120))
                time.sleep(0.2)
            output = result.stdout.decode("utf-8-sig", errors="replace").strip()
            check = case.get("check", "json")
            valid = result.returncode == 0
            if not valid and case.get("diagnose_category"):
                categories = ("WebSocket", "HTTP", "stream", "unsupported", "timeout", "invalid", "closed", "failed",
                              "does not support video segmentation", "does not support", "not support", "video segmentation response",
                              "unsupported request field", "unsupported response", "unsupported media type", "unsupported operation",
                              "video output", "video.chunk_metadata", "session.done", "video.start", "binary frame", "stream ended before",
                              "mask_video", "RLE", "segmentation response", "segmentation frames", "segmentation instances",
                              "segmentation boxes", "segmentation object", "segmentation mask", "HTTP status 400", "HTTP status 500")
                print(case["id"], "categories", [name for name in categories if name.lower().encode() in result.stderr.lower()], flush=True)
                if case["id"] == "VLLM-054":
                    markers = ("requires valid model", "dimensions and frame count", "objects require non-negative",
                               "object IDs must be unique", "requires a mask video", "valid base64", "MP4 bytes",
                               "valid frame_index", "frame indices must be unique", "instances require id",
                               "ID and box", "RLE mask size", "RLE counts", "HTTP 400", "HTTP 500", "HTTP 422")
                    print("video segmentation contract markers", [m for m in markers if m.lower().encode() in result.stderr.lower()], flush=True)
            if not valid and case.get("diagnose_status"):
                codes = re.findall(rb"\b(?:HTTP(?: status)?[ :]+|status[ :]+)([45][0-9]{2})\b", result.stderr, re.I)
                print(case["id"], "HTTP status", codes[-1].decode() if codes else "unavailable", flush=True)
            if "expected_http_error" in case:
                from urllib import error, request as http
                try:
                    body = json.dumps(case.get("error_body", {})).encode() if case.get("error_method") == "POST" else None
                    content_type = "application/json"
                    if case.get("error_multipart"):
                        boundary = "hermit-live-body-check"
                        chunks = []
                        for name, value in case["error_multipart"].items():
                            if name == "video":
                                chunks.append(f'--{boundary}\r\nContent-Disposition: form-data; name="video"; filename="input.mp4"\r\nContent-Type: video/mp4\r\n\r\n'.encode()
                                              + pathlib.Path(values["depth_video"]).read_bytes() + b"\r\n")
                            else:
                                chunks.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{name}"\r\n\r\n{json.dumps(value)}\r\n'.encode())
                        body = b"".join(chunks) + f"--{boundary}--\r\n".encode()
                        content_type = f"multipart/form-data; boundary={boundary}"
                    request = http.Request(f"http://127.0.0.1:{args.port}{expand(case['error_path'])}",
                        method=case.get("error_method", "GET"),
                        data=body, headers={"Content-Type": content_type})
                    with http.urlopen(request, timeout=10):
                        valid = False
                except error.HTTPError as response:
                    valid = result.returncode == 1 and response.code == case["expected_http_error"]
                    if valid and case.get("error_detail_contains"):
                        valid = case["error_detail_contains"].encode() in response.read(65536)
                    if valid and case.get("require_observed_route"):
                        valid = route_observations == [(case["expected_http_error"], True, True)]
                    if case.get("diagnose_status"):
                        print(case["id"], "direct HTTP status", response.code, "CLI exit", result.returncode, flush=True)
            if check == "server_killed":
                # The launcher verifies process exit after the connection is interrupted.
                valid = result.returncode in (0, 1)
            if valid and "expected_http_error" in case:
                pass
            elif valid and check == "json":
                value = json.loads(output)
                valid = (validate_generation_response(case.get("command", []), value)
                         and validate_numeric_response(case.get("command", []), value))
                if not valid:
                    print(case["id"], "response shape", response_shape(value), flush=True)
                if args.group is None and args.backend == "vllm":
                    if case["id"] in ("VLLM-001", "VLLM-002", "VLLM-006"):
                        choices = value.get("choices")
                        valid = isinstance(choices, list) and bool(choices) and all(
                            isinstance(choice, dict) and isinstance(choice.get("index"), int)
                            and (isinstance(choice.get("text"), str) or isinstance(choice.get("message"), dict))
                            for choice in choices)
                    elif case["id"] == "VLLM-013":
                        valid = isinstance(value.get("data"), list) and any(
                            isinstance(model, dict) and model.get("id") == "hermit-live" for model in value["data"])
                    elif case["id"] == "VLLM-016":
                        valid = isinstance(value.get("tokens"), list) and bool(value["tokens"]) and all(
                            isinstance(token, int) for token in value["tokens"])
                    elif case["id"] == "VLLM-067":
                        valid = isinstance(value.get("prompt"), str) and bool(value["prompt"].strip())
            elif valid and check == "json_object":
                value = json.loads(output)
                valid = isinstance(value, dict) and bool(value)
            elif valid and check == "api_catalog":
                valid = isinstance(json.loads(output), (dict, list)) if not output.lstrip().startswith("<") else b"<html" in result.stdout.lower()
            elif valid and check in ("comfy_logs", "comfy_folders", "kobold_system_stats", "kobold_object_info"):
                value = json.loads(output)
                if check == "comfy_logs":
                    valid = isinstance(value.get("entries"), list) and isinstance(value.get("size"), dict)
                elif check == "comfy_folders":
                    valid = bool(value) and all(isinstance(paths, list) for paths in value.values())
                elif check == "kobold_system_stats":
                    valid = isinstance(value.get("system"), dict) and isinstance(value.get("devices"), list)
                else:
                    valid = bool(value) and all(isinstance(node, dict) for node in value.values())
            elif valid and check == "comfy_frontend_asset":
                marker = {"CU-084": "export", "CU-085": "nodes", "CU-086": "#", "CU-087": "<html"}[case["id"]]
                valid = marker in output.lower() if marker == "<html" else marker in output
                if case["id"] == "CU-085":
                    valid = isinstance(json.loads(output).get("nodes"), list)
            elif valid and check == "model_inventory":
                models = json.loads(output).get("data")
                valid = isinstance(models, list) and any(
                    isinstance(model, dict) and model.get("id") == "hermit-live" for model in models)
            elif valid and check == "tool_catalog":
                tools = json.loads(output)
                valid = isinstance(tools, list) and any(
                    isinstance(tool, dict) and tool.get("tool") == "get_info" for tool in tools)
            elif valid and check == "tool_result":
                response = json.loads(output)
                valid = (isinstance(response, dict) and isinstance(response.get("cwd"), str)
                         and bool(response["cwd"]) and isinstance(response.get("os"), str)
                         and bool(response["os"]) and not response.get("error"))
            elif valid and check == "props_update":
                valid = json.loads(output).get("success") is True
            elif valid and check == "logprobs":
                probabilities = json.loads(output).get("logprobs")
                valid = isinstance(probabilities, (dict, list)) and bool(probabilities)
            elif valid and check == "kobold_ollama_generate":
                response = json.loads(output)
                valid = (response.get("done") is True and isinstance(response.get("response"), str)
                         and bool(response["response"].strip()))
            elif valid and check == "kobold_legacy_generate":
                response = json.loads(output)
                data = response.get("data", response) if isinstance(response, dict) else {}
                sequences = data.get("seqs") if isinstance(data, dict) else None
                valid = (isinstance(sequences, list) and bool(sequences)
                         and all(isinstance(item, str) and bool(item.strip()) for item in sequences))
                if not valid:
                    print(case["id"], "legacy response shape", type(response).__name__,
                          {key: (list(value.keys()) if isinstance(value, dict) else type(value).__name__) for key, value in data.items()}
                          if isinstance(data, dict) else {}, flush=True)
            elif valid and check == "kobold_mcp_initialize":
                response = json.loads(output)
                result_data = response.get("result", {})
                valid = (response.get("jsonrpc") == "2.0" and response.get("id") == 1
                         and isinstance(result_data.get("protocolVersion"), str)
                         and isinstance(result_data.get("capabilities"), dict)
                         and isinstance(result_data.get("serverInfo", {}).get("name"), str))
            elif valid and check in ("kobold_mcp_real_list", "kobold_mcp_real_call"):
                response = json.loads(output)
                result_data = response.get("result", {})
                if check == "kobold_mcp_real_list":
                    valid = response.get("id") == 2 and any(
                        tool.get("name", "").endswith("echo") and isinstance(tool.get("inputSchema"), dict)
                        for tool in result_data.get("tools", []))
                else:
                    valid = response.get("id") == 3 and result_data.get("isError") is not True and any(
                        item.get("text") == "Echo: hermit-probe" for item in result_data.get("content", []))
                valid = valid and response.get("jsonrpc") == "2.0"
            elif valid and check in ("kobold_mcp_list", "kobold_mcp_call"):
                response = json.loads(output)
                result_data = response.get("result", {})
                valid = response.get("jsonrpc") == "2.0" and response.get("id") == (
                    2 if check == "kobold_mcp_list" else 3)
                if check == "kobold_mcp_list":
                    tools = result_data.get("tools")
                    valid = valid and isinstance(tools, list) and any(
                        isinstance(tool, dict) and tool.get("name", "").endswith("probe")
                        and isinstance(tool.get("inputSchema"), dict) for tool in tools)
                else:
                    content = result_data.get("content")
                    valid = valid and result_data.get("isError") is not True and isinstance(content, list) and any(
                        isinstance(item, dict) and item.get("type") == "text" and item.get("text") == "hermit-probe"
                        for item in content)
                if not valid:
                    print(case["id"], check, "RPC shape", list(response), "error code",
                          response.get("error", {}).get("code"), "result keys", list(result_data),
                          "tool names", [tool.get("name") for tool in result_data.get("tools", [])
                                         if isinstance(tool, dict)][:12], flush=True)
            elif valid and check == "speaker_catalog":
                speakers = json.loads(output)
                valid = isinstance(speakers, list) and bool(speakers) and all(isinstance(speaker, dict) for speaker in speakers)
            elif valid and check == "vertex_predictions":
                predictions = json.loads(output)
                valid = isinstance(predictions, dict) and isinstance(predictions.get("predictions"), list) and bool(predictions["predictions"])
            elif valid and check == "style_models":
                models = json.loads(output)
                valid = isinstance(models, dict) and bool(models) and all(
                    isinstance(model, dict) and all(key in model for key in
                        ("config_path", "model_path", "device", "spk2id", "id2spk", "style2id"))
                    for model in models.values())
            elif valid and check == "style_status":
                status = json.loads(output)
                valid = (isinstance(status.get("devices"), list) and "cpu" in status["devices"]
                         and isinstance(status.get("memory_total"), int) and status["memory_total"] > 0
                         and isinstance(status.get("gpu"), list))
            elif valid and check == "style_g2p":
                phones = json.loads(output)
                valid = isinstance(phones, list) and bool(phones) and all(
                    isinstance(pair, list) and len(pair) == 2 and isinstance(pair[0], str)
                    and isinstance(pair[1], int) for pair in phones)
            elif valid and check == "style_openapi":
                schema = json.loads(output)
                valid = bool(schema.get("openapi")) and all(
                    path in schema.get("paths", {}) for path in ("/g2p", "/models/info", "/models/refresh", "/status"))
            elif valid and check == "comfy_prompt":
                prompt = json.loads(output)
                valid = (isinstance(prompt.get("prompt_id"), str)
                         and bool(re.fullmatch(r"[0-9a-fA-F-]{36}", prompt["prompt_id"]))
                         and isinstance(prompt.get("number"), (int, float)) and prompt.get("node_errors") == {})
            elif valid and check == "file_list":
                files = json.loads(output)
                valid = isinstance(files, list) and all(isinstance(name, str) and name.endswith(" [output]") for name in files)
            elif valid and check == "gradio_user":
                valid = json.loads(output) == "hermit-probe"
            elif valid and check == "gradio_login_check":
                valid = output in ("", "null")
            elif valid and check == "gradio_token":
                token = json.loads(output)
                valid = token.get("user") == "hermit-probe" and isinstance(token.get("token"), str) and bool(token["token"])
            elif valid and check == "gradio_app_id":
                valid = isinstance(json.loads(output).get("app_id"), int)
            elif valid and check == "gradio_config":
                config = json.loads(output)
                valid = isinstance(config.get("components"), list) and isinstance(config.get("dependencies"), list)
            elif valid and check in ("proxy_get", "proxy_post"):
                response = json.loads(output)
                valid = response.get("fixture") is True and response.get("method") == (
                    "GET" if check == "proxy_get" else "POST")
                if check == "proxy_post":
                    valid = valid and response.get("body") == {"fixture": True}
            elif valid and check == "fixture_echo":
                valid = json.loads(output) == {"probe": True}
            elif valid and check == "fixture_sse":
                events = [json.loads(line[5:].strip()) for line in output.splitlines() if line.startswith("data:")]
                valid = events == [{"probe": True}]
            elif valid and check == "codex_health":
                valid = json.loads(output).get("ok") is True
            elif valid and check == "codex_status":
                response = json.loads(output)
                valid = response.get("ok") is True and all(
                    isinstance(response.get(key), int) and response[key] >= 0
                    for key in ("ollama_requests", "chatgpt_requests", "upstream_errors"))
            elif valid and check == "fixture_balance":
                response = json.loads(output)
                valid = response.get("included", {}).get("balance_usd") == 1 and response.get("purchased", {}).get("balance_usd") == 0
            elif valid and check == "fixture_usage":
                response = json.loads(output)
                valid = (response.get("range") == "24h" and response.get("scope") == "self"
                         and response.get("totals", {}).get("request_count") == 0 and response.get("buckets") == [])
            elif valid and check == "tool_stream":
                events = [json.loads(line[5:].strip()) for line in output.splitlines() if line.startswith("data:")]
                valid = (bool(events) and events[-1].get("done") is True
                         and not events[-1].get("error") and any(event.get("chunk") for event in events))
            elif valid and check == "empty":
                valid = output in ("", "null")
            elif valid and check == "handshake":
                valid = output == "WebSocket handshake completed"
            elif valid and check == "sse":
                data = [line[5:].strip() for line in output.splitlines() if line.startswith("data:")]
                if case.get("command", [])[:2] == ["chat-completions", "create"]:
                    chunks = [json.loads(item) for item in data if item != "[DONE]"]
                    valid = (bool(chunks) and data[-1] == "[DONE]" and all(
                        isinstance(chunk.get("choices"), list) for chunk in chunks)
                        and any(any(isinstance(choice.get("delta"), dict) and any(
                            isinstance(choice["delta"].get(key), str) and choice["delta"][key]
                            for key in ("content", "reasoning_content")) for choice in chunk["choices"])
                            for chunk in chunks))
                elif case.get("command", [])[:2] == ["responses", "create"]:
                    chunks = [json.loads(item) for item in data if item != "[DONE]"]
                    valid = (any(chunk.get("type") in ("response.completed", "response.incomplete") for chunk in chunks)
                             and not any(chunk.get("type") in ("error", "response.failed") for chunk in chunks))
                elif case.get("command", [])[:2] == ["messages", "create"]:
                    chunks = [json.loads(item) for item in data]
                    types = [chunk.get("type") for chunk in chunks]
                    valid = ("message_start" in types and "message_stop" in types and "error" not in types
                             and "content_block_delta" in types)
                elif case.get("command", [])[:2] == ["completions", "create"]:
                    chunks = [json.loads(item) for item in data if item != "[DONE]"]
                    valid = (bool(chunks) and data[-1] == "[DONE]" and all(
                        isinstance(chunk.get("choices"), list) for chunk in chunks)
                        and any(isinstance(choice.get("text"), str) and choice["text"]
                                for chunk in chunks for choice in chunk["choices"]))
                else:
                    valid = bool(data)
            elif valid and check == "native_stream":
                if args.backend == "lm-studio":
                    lines = [json.loads(line[5:].strip()) for line in output.splitlines() if line.startswith("data:")]
                    types = [line.get("type") for line in lines]
                    valid = ("chat.start" in types and "chat.end" in types
                             and not any(t in ("error", "chat.error") for t in types))
                else:
                    lines = [json.loads(line) for line in output.splitlines() if line.strip()]
                    valid = (bool(lines) and lines[-1].get("done") is True
                             and not any(line.get("error") for line in lines)
                             and any(isinstance(line.get("response"), str) and line["response"]
                                     or isinstance(line.get("message"), dict) and any(
                                         isinstance(line["message"].get(k), str) and line["message"][k]
                                         for k in ("content", "thinking")) for line in lines))
            elif valid and check == "responses_sse":
                events = [json.loads(line[5:].strip()) for line in output.splitlines() if line.startswith("data:")]
                valid = (bool(events) and events[0].get("type") == "response.created"
                         and events[-1].get("type") in ("response.completed", "response.incomplete")
                         and not any(e.get("type") in ("error", "response.failed") for e in events)
                         and any(e.get("type") in ("response.output_text.delta", "response.reasoning_text.delta",
                             "response.function_call_arguments.delta") for e in events))
            elif valid and check == "gradio_result":
                data = json.loads(output)
                valid = isinstance(data, list) and bool(data)
            elif valid and check == "gradio_modern_file":
                path = pathlib.Path(values["gradio_output_dir"]) / "gradio-output-0.txt"
                valid = path.exists() and path.read_bytes() == b"hermit modern fixture"
            elif valid and check == "video_list":
                value = json.loads(output)
                valid = isinstance(value.get("data"), list) and isinstance(value.get("has_more"), bool)
            elif valid and check == "video_job":
                value = json.loads(output)
                valid = isinstance(value.get("id"), str) and bool(value["id"]) and isinstance(value.get("status"), str)
                if valid:
                    values["live_video_id"] = value["id"]
            elif valid and check == "video_deleted":
                valid = not output or isinstance(json.loads(output), dict)
            elif valid and check == "deploy_summary":
                value = json.loads(output)
                valid = all(isinstance(value.get(key), int) for key in ("custom_nodes", "models"))
            elif valid and check == "compact_response":
                value = json.loads(output)
                valid = value.get("object") == "response.compaction"
                valid = valid and isinstance(value.get("output"), list) and bool(value["output"])
            elif valid and check in ("depth_files", "depth_da3"):
                base = pathlib.Path(values["depth_output"])
                metadata = json.loads(output)
                video_path, depth_path = base.with_suffix(".mp4"), base.with_suffix(".npz")
                valid = (video_path.exists() and depth_path.exists() and validate_mp4_video(video_path.read_bytes())
                         and validate_depth_archive(depth_path.read_bytes(), metadata.get("num_frames", 0)))
                if check == "depth_da3":
                    count = metadata.get("num_frames", 0)
                    valid = (valid and count > 1 and metadata.get("frame_indices") == list(range(0, count * 2, 2))
                             and isinstance(metadata.get("cameras"), dict)
                             and len(metadata["cameras"].get("intrinsics", [])) == count)
                video_path.unlink(missing_ok=True)
                depth_path.unlink(missing_ok=True)
            elif valid and check in ("depth_preview", "depth_da3_preview"):
                base = pathlib.Path(values["depth_output"])
                metadata = json.loads(output)
                video_path, depth_path = base.with_suffix(".mp4"), base.with_suffix(".npz")
                valid = (video_path.exists() and validate_mp4_video(video_path.read_bytes()) and not depth_path.exists()
                         and metadata.get("num_frames", 0) > 0 and "depth_file" not in metadata)
                if check == "depth_da3_preview":
                    count = metadata.get("num_frames", 0)
                    valid = (valid and count > 1 and metadata.get("frame_indices") == list(range(0, count * 3, 3))
                             and isinstance(metadata.get("cameras"), dict)
                             and len(metadata["cameras"].get("extrinsics", [])) == count)
                video_path.unlink(missing_ok=True)
            elif valid and check == "video_bodies":
                value = json.loads(output)
                valid = (isinstance(value.get("frames"), list) and len(value["frames"]) == 1
                         and value["frames"][0].get("frame_index") == 0
                         and len(value["frames"][0].get("bodies", [])) == 1
                         and value["frames"][0]["bodies"][0].get("id") == 1
                         and len(value["frames"][0]["bodies"][0].get("keypoints_3d", [])) == 70)
            elif valid and check == "mp4_file":
                path = pathlib.Path(values["output_video"])
                valid = path.exists() and validate_mp4_video(path.read_bytes())
            elif valid and check == "video_input_stream":
                events = [json.loads(line) for line in output.splitlines() if line.strip()]
                types = [event.get("type") for event in events]
                valid = ("response.text.done" in types and "session.done" in types and "error" not in types
                         and any(event.get("type") == "response.text.done" and isinstance(event.get("text"), str)
                                 and event["text"].strip() for event in events))
            elif valid and check == "registry_push":
                from urllib import request as http
                import ssl
                context = ssl.create_default_context(cafile=str(root / ".tools/live-backends/oci-registry/localhost.crt"))
                opener = http.build_opener(http.ProxyHandler({}), http.HTTPSHandler(context=context))
                valid = json.loads(output).get("status") == "success"
                with opener.open(f"https://127.0.0.1:{registry_port}/v2/library/hermit-live/manifests/latest", timeout=30) as response:
                    manifest = json.load(response)
                valid = valid and bool(manifest.get("layers"))
                for layer in [manifest["config"], *manifest["layers"]]:
                    request = http.Request(f"https://127.0.0.1:{registry_port}/v2/library/hermit-live/blobs/{layer['digest']}", method="HEAD")
                    with opener.open(request, timeout=30) as response:
                        valid = valid and response.status == 200 and int(response.headers["Content-Length"]) == layer["size"]
            elif valid and check == "ollama_signed_out":
                data = json.loads(output)
                valid = data.get("error") == "unauthorized" and str(data.get("signin_url", "")).startswith("https://ollama.com/connect?")
            elif valid and check == "duplex_response":
                events = [json.loads(line) for line in output.splitlines() if line.strip()]
                types = [event.get("type") for event in events]
                valid = ("session.created" in types and "response.done" in types
                         and "session.closed" in types and "error" not in types
                         and any(event.get("type") in ("response.output_audio.delta", "response.audio.delta")
                                 and isinstance(event.get("audio", event.get("delta")), str)
                                 and bool(event.get("audio", event.get("delta"))) for event in events))
            elif valid and check == "stream":
                valid = "[DONE]" in output
            elif valid and check == "comfy_doc_subscription_refused":
                frames = [json.loads(line) for line in output.splitlines() if line.strip()]
                valid = any(frame.get("type") == "doc_subscribed"
                            and frame.get("data", {}).get("workflow_id") == "hermit-live"
                            and frame.get("data", {}).get("ok") is False
                            and frame.get("data", {}).get("code") == "unauthorized"
                            for frame in frames)
            elif valid and check == "nonempty":
                valid = bool(output)
            elif valid and check == "image_segmentation_png":
                response = json.loads(output)
                instances = response.get("data", [])
                valid = (response.get("mask_format") == "png" and bool(instances) and all(
                    isinstance(item.get("mask"), str) and
                    base64.b64decode(item["mask"], validate=True).startswith(b"\x89PNG\r\n\x1a\n")
                    for item in instances))
            elif valid and check in ("image_segmentation", "video_segmentation"):
                response = json.loads(output)
                if check == "image_segmentation":
                    instances = response.get("data", [])
                    valid = bool(instances) and all(isinstance(item.get("mask"), dict)
                        and sum(item["mask"].get("counts", [])) == response["width"] * response["height"]
                        for item in instances)
                else:
                    objects = response.get("objects", [])
                    frames = response.get("frames", [])
                    instances = [item for frame in frames for item in frame.get("instances", [])]
                    valid = (bool(objects) and bool(instances) and len(frames) == response.get("num_frames")
                             and all(isinstance(obj.get("mask_video"), str) and
                                     base64.b64decode(obj["mask_video"], validate=True)[4:8] == b"ftyp" for obj in objects))
                    print("segmentation frames", len(frames), "objects", len(objects),
                          "mask videos", sum(isinstance(obj.get("mask_video"), str) for obj in objects), flush=True)
                print(case["id"], "segmentation instances", len(instances), "passed" if valid else "failed", flush=True)
            elif valid and check.startswith("pprof_"):
                payload = result.stdout
                if check == "pprof_index":
                    valid = b"Types of profiles available" in payload
                elif check == "pprof_cmdline":
                    valid = b"ollama-pprof" in payload
                elif check == "pprof_profile":
                    valid = payload.startswith(b"\x1f\x8b")
                elif check == "pprof_symbol":
                    valid = b"num_symbols" in payload
                elif check == "pprof_trace":
                    valid = payload.startswith(b"go 1.")
                else:
                    valid = False
            elif valid and check == "plugin":
                valid = json.loads(output).get("fixture") is True
            elif valid and check == "plugin_echo":
                valid = json.loads(output) == {"fixture": True, "query": "live", "header": "live",
                                              "body": {"probe": True}}
            elif valid and check == "transcript":
                valid = isinstance(json.loads(output).get("text"), str) and bool(json.loads(output)["text"].strip())
            elif valid and check == "training":
                info = json.loads(output).get("info", "")
                valid = "complete:" in info and "error: None" in info
                if not valid:
                    category = next((name for name in ("AssertionError", "TypeError", "RuntimeError", "FileNotFoundError", "KeyError") if name in info), "upstream_training_failure")
                    print(case["id"], category, flush=True)
            elif valid and check == "blob":
                valid = output in ("created", "exists")
            elif valid and check == "wav":
                valid = result.stdout.startswith(b"RIFF") and result.stdout[8:12] == b"WAVE"
            elif valid and check == "gradio_stream_file":
                path = pathlib.Path(values["gradio_output_dir"]) / "gradio-output-0.bin"
                valid = path.exists() and path.read_bytes() == b"RIFFhermit-stream-audio"
            elif valid and check == "music_plan":
                valid = isinstance(json.loads(output), dict) and bool(json.loads(output))
            elif valid and check == "run_stage":
                response = json.loads(output)
                valid = bool(response.get("output") or response.get("stage_input"))
            elif valid and check == "music_wav":
                path = pathlib.Path(values["music_fixture"])
                header = path.read_bytes()[:12] if path.exists() else b""
                valid = header.startswith(b"RIFF") and header[8:12] == b"WAVE"
            elif valid and check == "music_transcript":
                transcript = json.loads(output)
                valid = isinstance(transcript.get("text"), str) and isinstance(transcript.get("abc"), str) and bool(transcript["abc"].strip())
            elif valid and check == "token_roundtrip":
                value = json.loads(output)
                valid = any(isinstance(value.get(key), str) and
                            (value[key].strip() == "Hello" or
                             args.backend == "text-generation-webui" and value[key].endswith("Hello"))
                            for key in ("content", "text", "prompt", "result"))
                if not valid:
                    print(case["id"], "roundtrip fields", sorted(value),
                          "text lengths", {key: len(value[key]) for key in ("content", "text", "prompt", "result")
                                           if isinstance(value.get(key), str)},
                          "contains input", any("Hello" in value[key] for key in ("content", "text", "prompt", "result")
                                                if isinstance(value.get(key), str)), flush=True)
            elif valid and check == "llama_catalog":
                value = json.loads(output)
                entries = value.get("data")
                valid = (value.get("object") == "list" and isinstance(entries, list) and any(
                    isinstance(m, dict) and m.get("id") == "hermit-live" for m in entries))
            elif valid and check in ("textgen_openai_catalog", "textgen_openai_details", "textgen_model_info", "textgen_catalog"):
                value = json.loads(output)
                if check == "textgen_openai_catalog":
                    entries = value.get("data")
                    valid = value.get("object") == "list" and isinstance(entries, list) and any(
                        isinstance(m, dict) and bool(m.get("id")) for m in entries)
                elif check == "textgen_openai_details":
                    valid = value.get("object") == "model" and isinstance(value.get("id"), str) and bool(value["id"])
                elif check == "textgen_catalog":
                    entries = value.get("model_names")
                    valid = isinstance(entries, list) and any(isinstance(m, str) and m for m in entries)
                else:
                    valid = isinstance(value, dict) and bool(value) and not value.get("error")
                if not valid:
                    print(case["id"], "response keys", sorted(value) if isinstance(value, dict) else type(value).__name__, flush=True)
            elif valid and check in ("lms_native_catalog", "lms_openai_catalog", "lms_model_details"):
                value = json.loads(output)
                if check == "lms_native_catalog":
                    models = value.get("models")
                    valid = isinstance(models, list) and any(isinstance(m, dict)
                        and isinstance(m.get("key"), str) and any(
                            isinstance(instance, dict) and instance.get("id") == "hermit-live"
                            for instance in m.get("loaded_instances", [])) for m in models)
                elif check == "lms_openai_catalog":
                    models = value.get("data")
                    valid = value.get("object") == "list" and isinstance(models, list) and any(
                        isinstance(m, dict) and m.get("id") == "hermit-live" for m in models)
                else:
                    valid = isinstance(value, dict) and any(k in value for k in ("id", "key", "model", "model_info"))
                if not valid:
                    print(case["id"], "response keys", sorted(value) if isinstance(value, dict) else type(value).__name__,
                          "model keys", [sorted(m) for m in value.get("models", [])[:1] if isinstance(m, dict)]
                          if isinstance(value, dict) else [], flush=True)
            elif valid and check in ("vllm_metrics", "llama_metrics"):
                prefix = b"vllm:" if check == "vllm_metrics" else b"llamacpp:"
                valid = any(line.startswith(prefix) and b" " in line for line in result.stdout.splitlines())
            elif valid and check in ("ollama_version", "ollama_catalog", "ollama_running", "ollama_model_details", "ollama_recommendations"):
                value = json.loads(output)
                if check == "ollama_version":
                    valid = isinstance(value.get("version"), str) and bool(value["version"])
                elif check == "ollama_model_details":
                    valid = isinstance(value.get("details"), dict) and isinstance(value.get("model_info"), dict)
                elif check == "ollama_recommendations":
                    entries = value.get("recommendations")
                    valid = isinstance(entries, list) and bool(entries) and all(
                        isinstance(item, dict) and isinstance(item.get("model"), str)
                        and isinstance(item.get("description"), str) for item in entries)
                else:
                    models = value.get("models")
                    valid = isinstance(models, list) and all(isinstance(m, dict) and isinstance(m.get("name"), str)
                                                            and bool(m["name"]) for m in models)
                    if check == "ollama_catalog":
                        valid = valid and any(m["name"] == "qwen2.5vl:7b" for m in models)
            elif valid and check == "vllm_model_catalog":
                catalog = json.loads(output)
                models = catalog.get("data")
                valid = (catalog.get("object") == "list" and isinstance(models, list)
                         and any(isinstance(model, dict) and model.get("id") == "hermit-live"
                                 and model.get("object") == "model" for model in models))
            elif valid and check == "vllm_openapi":
                schema = json.loads(output)
                valid = (isinstance(schema.get("openapi"), str) and isinstance(schema.get("paths"), dict)
                         and all(path in schema["paths"] for path in ("/health", "/v1/models")))
            elif valid and check in ("vllm_swagger", "vllm_redoc"):
                page = result.stdout.lower()
                valid = b"<html" in page and (b"swagger-ui" in page if check == "vllm_swagger" else b"<redoc" in page)
            elif valid and check == "html":
                valid = b"<html" in result.stdout.lower() or b"<!doctype html" in result.stdout.lower()
            elif valid and check.startswith("audio_format_"):
                path = pathlib.Path(values["output_wav"])
                data = path.read_bytes() if path.exists() else b""
                fmt = check.removeprefix("audio_format_")
                if fmt == "wav":
                    try:
                        with wave.open(io.BytesIO(data)) as audio:
                            valid = audio.getnframes() > 0 and audio.getframerate() > 0 and bool(audio.readframes(1))
                            if valid and "audio_duration_seconds" in case:
                                duration = audio.getnframes() / audio.getframerate()
                                valid = abs(duration - case["audio_duration_seconds"]) <= 0.01
                    except (wave.Error, EOFError):
                        valid = False
                elif fmt == "mp3":
                    valid = len(data) > 4 and (data.startswith(b"ID3") or (data[0] == 255 and data[1] & 0xe0 == 0xe0))
                elif fmt == "flac":
                    valid = len(data) > 42 and data.startswith(b"fLaC")
                elif fmt == "opus":
                    valid = data.startswith(b"OggS") and b"OpusHead" in data[:128]
                else:
                    valid = len(data) > 0 and len(data) % 2 == 0
                path.unlink(missing_ok=True)
            elif valid and check == "wav_file":
                path = pathlib.Path(values["output_wav"])
                header = path.read_bytes()[:12] if path.exists() else b""
                valid = header.startswith(b"RIFF") and header[8:12] == b"WAVE"
                if not case.get("retain"):
                    path.unlink(missing_ok=True)
            elif valid and check == "png":
                valid = result.stdout.startswith(b"\x89PNG\r\n\x1a\n")
            elif valid and check == "base64_png":
                images = json.loads(output).get("data", [])
                valid = bool(images) and base64.b64decode(images[0].get("b64_json", ""), validate=True).startswith(b"\x89PNG\r\n\x1a\n")
            elif valid and check == "webp":
                valid = result.stdout[:4] == b"RIFF" and result.stdout[8:12] == b"WEBP"
            elif valid and check == "fixture_png":
                valid = result.stdout == image.read_bytes()
            elif valid and check == "fixture_bytes":
                valid = result.stdout == fixture.read_bytes()
            elif valid and check == "gradio_modern_bytes":
                expected = pathlib.Path(values["gradio_modern_fixture"]).read_bytes()
                # The CLI appends a line ending to text responses.
                valid = result.stdout in (expected, expected + b"\n", expected + b"\r\n")
            elif valid and check == "zip":
                with zipfile.ZipFile(io.BytesIO(result.stdout)) as archive:
                    valid = any(archive.read(name) == image.read_bytes() for name in archive.namelist())
            elif valid and check == "fault_status":
                response = json.loads(output)
                valid = response.get("schema_version") == 1 and response.get("total_engines", 0) > 0 and bool(response.get("engines"))
            elif valid and check == "fault_ack":
                valid = json.loads(output).get("request_id") == "hermit-live-retry"
            elif valid and check in ("openpi_session", "openpi_trained_session"):
                events = [json.loads(line) for line in output.splitlines() if line.strip()]
                shape = [50, 32] if check == "openpi_trained_session" else [4, 8]
                valid = (len(events) == 3 and events[0].get("type") == "policy_server_config"
                         and events[1].get("endpoint") == "infer" and events[2].get("endpoint") == "reset"
                         and events[1].get("result", {}).get("shape") == shape
                         and events[2].get("result", {}).get("status") == "reset successful")
            elif valid and check == "completed":
                valid = json.loads(output).get("status") == "completed"
            elif valid and check == "completed_checkpoint":
                valid = json.loads(output).get("state") == "prepared"
            elif valid and check == "caption":
                caption = json.loads(output).get("caption")
                valid = isinstance(caption, str) and bool(caption.strip()) and "<error>" not in caption
            elif valid and check == "export_completed":
                response = json.loads(output)
                valid = response.get("status") == "completed" and response.get("result", {}).get("success") is True
            elif valid and check.startswith("image_formats_"):
                base = pathlib.Path(values["image_format_base"])
                fmt = check.removeprefix("image_formats_")
                def image_signature(data, image_format):
                    return (data.startswith(b"\x89PNG\r\n\x1a\n") if image_format == "png" else
                            data.startswith(b"\xff\xd8\xff") and data.endswith(b"\xff\xd9") if image_format == "jpeg" else
                            data[:4] == b"RIFF" and data[8:12] == b"WEBP" and int.from_bytes(data[4:8], "little") + 8 == len(data))
                if fmt == "png_file":
                    fmt = "png"
                    paths = [base.with_suffix(".png")]
                else:
                    paths = ([base.with_name(base.name + f"-{i}.png") for i in (1, 2)] if fmt == "png" else
                         [base.with_suffix({"jpeg": ".jpg", "webp": ".webp", "zip": ".zip"}[fmt])])
                if fmt == "zip":
                    try:
                        with zipfile.ZipFile(paths[0]) as archive:
                            names = archive.namelist()
                            valid = len(names) == 2 and archive.testzip() is None and all(image_signature(archive.read(n), "png") for n in names)
                    except (OSError, zipfile.BadZipFile):
                        valid = False
                else:
                    valid = all(path.exists() and image_signature(path.read_bytes(), fmt) for path in paths)
                for path in paths:
                    path.unlink(missing_ok=True)
            elif valid and check == "png_file":
                path = pathlib.Path(values["output_png"])
                valid = False
                if path.exists():
                    data = path.read_bytes()
                    if data[:8] == b"\x89PNG\r\n\x1a\n":
                        offset, chunks = 8, []
                        while offset + 12 <= len(data):
                            size = struct.unpack_from(">I", data, offset)[0]
                            end = offset + 12 + size
                            if end > len(data):
                                break
                            kind = data[offset + 4:offset + 8]
                            payload = data[offset + 8:end - 4]
                            crc = struct.unpack_from(">I", data, end - 4)[0]
                            if zlib.crc32(kind + payload) != crc:
                                break
                            chunks.append(kind)
                            offset = end
                        valid = (offset == len(data) and chunks[:1] == [b"IHDR"]
                                 and b"IDAT" in chunks and chunks[-1:] == [b"IEND"]
                                 and len(data) >= 24 and all(struct.unpack_from(">II", data, 16)))
                path.unlink(missing_ok=True)
            elif valid and check == "png_batch":
                paths = [pathlib.Path(values["output_png"]).with_name(fixture.stem + f"-output-{i}.png") for i in (1, 2)]
                valid = all(path.exists() and path.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n" for path in paths)
                for path in paths:
                    path.unlink(missing_ok=True)
            elif valid == "wav_batch":
                paths = sorted(fixture.parent.glob(fixture.stem + "-batch-*.wav"))
                valid = bool(paths) and all(path.read_bytes()[:12].startswith(b"RIFF")
                    and path.read_bytes()[8:12] == b"WAVE" for path in paths) and bool(json.loads(output))
                for path in paths:
                    path.unlink(missing_ok=True)
            elif valid == "wav_stream":
                paths = sorted(fixture.parent.glob(fixture.stem + "-output*.wav"))
                valid = bool(paths) and all(path.read_bytes()[:4] == b"RIFF"
                    and path.read_bytes()[8:12] == b"WAVE" for path in paths)
            if valid and "save" in case:
                response = json.loads(output)
                for key, field in case["save"].items():
                    value = response
                    for part in field.split("."):
                        value = value.get(part) if isinstance(value, dict) else None
                    if not isinstance(value, str) or not value:
                        valid = False
                        break
                    values[key] = value
            if valid and case.get("verify_comfy_image"):
                deadline = time.monotonic() + 60
                valid = False
                while time.monotonic() < deadline:
                    history = subprocess.run([str(args.hermit), "comfyui", "history-item", *common,
                        "--comfyui-prompt-id", values["job_id"]], capture_output=True, timeout=15, env=env)
                    if history.returncode == 0:
                        record = json.loads(history.stdout).get(values["job_id"], {})
                        images = record.get("outputs", {}).get("2", {}).get("images", [])
                        if images:
                            valid = all(isinstance(image.get("filename"), str) and image["filename"].endswith(".png")
                                        and image.get("type") == "output" for image in images)
                            if valid:
                                for image_record in images:
                                    view = subprocess.run([str(args.hermit), "comfyui", "view", *common,
                                        "--comfyui-api-options", json.dumps({key: image_record[key] for key in
                                            ("filename", "subfolder", "type") if key in image_record})], capture_output=True, timeout=15, env=env)
                                    valid = valid and view.returncode == 0 and view.stdout.startswith(b"\x89PNG\r\n\x1a\n")
                                    if not valid:
                                        print(case["id"], "image retrieval exit", view.returncode,
                                              "PNG signature", view.stdout.startswith(b"\x89PNG"), flush=True)
                            break
                    time.sleep(0.5)
            if valid and case.get("save_upload_path"):
                paths = json.loads(output)
                valid = isinstance(paths, list) and bool(paths) and isinstance(paths[0], str)
                if valid:
                    values["uploaded_path"] = urllib.parse.quote(paths[0], safe="")
            if valid and case.get("wait_cached_model"):
                from urllib import request as http
                deadline = time.monotonic() + 240
                while time.monotonic() < deadline:
                    with http.urlopen(f"http://127.0.0.1:{args.port}/models", timeout=10) as response:
                        models = json.load(response).get("data", [])
                    if any(model.get("id") == case["wait_cached_model"] and
                           model.get("status", {}).get("value") not in ("downloading", "incomplete")
                           for model in models):
                        break
                    time.sleep(1)
                else:
                    valid = False
            if valid and "save_json" in case:
                saved = json.loads(output)
                values[case["save_json"]] = json.dumps(saved, ensure_ascii=False, separators=(",", ":"))
                if case["save_json"] == "roundtrip_tokens":
                    values["roundtrip_ids"] = ",".join(map(str, saved["tokens"]))
            entry = {"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid,
                     "command": case["command"]}
            if getattr(result, "timed_out", False):
                entry["timed_out"] = True
            if check == "json" and case.get("command", [])[:2] in (
                    ["messages", "create"], ["messages", "count-tokens"],
                    ["completions", "create"], ["chat-completions", "create"],
                    ["responses", "create"], ["native-chat", "create"], ["native-generate", "create"]):
                entry["generation_contract"] = "validated"
            if check == "json" and case.get("command", [])[:2] in (
                    ["tokenize", "encode"], ["tokenize", "decode"],
                    ["embeddings", "create"], ["rerank", "create"]):
                entry["numeric_contract"] = "validated"
            if "check" in case:
                entry["check"] = case["check"]
            for option in ("--http-method", "--http-path", "--comfyui-api-method", "--comfyui-api-path",
                           "--stable-diffusion-api-method", "--stable-diffusion-api-path"):
                if option in case.get("options", []):
                    entry.setdefault("route_options", {})[option] = case["options"][case["options"].index(option) + 1]
            if not valid:
                diagnostic = result.stderr.decode("utf-8", errors="replace")
                if case.get("check") == "duplex_response":
                    print(case["id"], "duplex diagnostic categories",
                          [s for s in ("session.created requires", "server_event_seq", "server reported an error",
                           "before session.created", "session.closed arrived", "ended before", "requires an unavailable",
                           "unexpected binary", "HTTP", "timed out", "runtime error", "usage error")
                           if s in diagnostic], flush=True)
                    frame_types = []
                    for line in output.splitlines():
                        try:
                            frame_types.append(json.loads(line).get("type"))
                        except (ValueError, AttributeError):
                            pass
                    print(case["id"], "duplex event types", frame_types[:30], flush=True)
                entry["category"] = ("usage" if result.returncode == 2 else
                                     "http_or_contract" if "runtime error" in diagnostic else "execution_or_response")
                status = re.search(r"\bHTTP(?: status)?[ :]+([45][0-9]{2})\b", diagnostic, re.I)
                if status:
                    entry["http_status"] = int(status[1])
                code = re.search(r"\b([45][0-9]{2})\b", diagnostic)
                if code:
                    entry["status_candidate"] = int(code[1])
                for marker in ("invalid URL", "Invalid URL", "connection refused", "must be", "unsupported", "HTTP", "JSON", "path must be", "Style-Bert-VITS2", "response", "timed out", "WebSocket", "websocket", "session", "transcription", "handshake", "audio", "ComfyUI asset seed", "ComfyUI asset prune", "ComfyUI asset scan progress", "video output", "video.chunk_metadata", "session.done", "video.start", "binary frame", "stream ended before"):
                    if marker in diagnostic:
                        entry.setdefault("diagnostic_markers", []).append(marker)
            if not case.get("seed") or not valid:
                results.append(entry)
            if valid and "cleanup" in case:
                cleanup = subprocess.run([str(args.hermit), *case["cleanup"]["command"], *common,
                    *case["cleanup"]["options"]], capture_output=True, timeout=120, env=env)
                if cleanup.returncode:
                    raise RuntimeError("live probe cleanup failed")
        except (OSError, ValueError, subprocess.TimeoutExpired) as error:
            if isinstance(error, subprocess.TimeoutExpired) and case.get("check") in ("duplex_response", "dll_vllm_duplex"):
                types = []
                for line in (error.stdout or b"").decode("utf-8", errors="replace").splitlines():
                    try:
                        types.append(json.loads(line).get("type"))
                    except (ValueError, AttributeError):
                        pass
                print(case["id"], "duplex timed out; event types", sorted(set(types)), flush=True)
            results.append({"id": case["id"], "case_index": case_index, "valid": False, "error": type(error).__name__})
    args.output.parent.mkdir(parents=True, exist_ok=True)
    fixture.unlink(missing_ok=True)
    video_events.unlink(missing_ok=True)
    if args.group in ("vllm-omni-haru", "dll-live-vllm-omni-duplex", "dll-live-vllm-omni-haru-natural"):
        config.unlink(missing_ok=True)
    image.unlink(missing_ok=True)
    audio_multipart.unlink(missing_ok=True)
    upscale_image.unlink(missing_ok=True)
    multipart.unlink(missing_ok=True)
    form.unlink(missing_ok=True)
    (dataset / "sample.png").unlink(missing_ok=True)
    try:
        dataset.rmdir()
    except OSError:
        pass
    if args.group in ("stable-diffusion-training", "dll-live-sd-training") and log_dir.is_dir():
        shutil.rmtree(log_dir)
    pcm.unlink(missing_ok=True)
    negative_prompt.unlink(missing_ok=True)
    fixture.with_name(fixture.stem + "-music-transcription.wav").unlink(missing_ok=True)
    pathlib.Path(values["output_wav"]).unlink(missing_ok=True)
    pathlib.Path(values["output_png"]).unlink(missing_ok=True)
    for path in fixture.parent.glob(fixture.stem + "-batch-*.wav"):
        path.unlink(missing_ok=True)
    for path in fixture.parent.glob(fixture.stem + "-output*.wav"):
        path.unlink(missing_ok=True)
    if proxy_fixture:
        proxy_fixture.shutdown()
        proxy_fixture.server_close()
    for result in results:
        index = result.get("case_index")
        if isinstance(index, int) and 0 <= index < len(cases):
            result["case_sha256"] = case_fingerprint(cases[index])
    args.output.write_text(json.dumps({"backend": args.backend, "evidence": "hermit_operation", "results": results}, indent=2) + "\n", encoding="utf-8")
    print(f"{args.backend}: {sum(r['valid'] for r in results)}/{len(results)} passed")
    raise SystemExit(0 if results and all(r["valid"] for r in results) else 1)


if __name__ == "__main__":
    main()
