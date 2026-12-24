"""Run explicitly specified Hermit live cases against an isolated loopback server.

Case files contain ID, CLI arguments and expected response checks. No response
bodies or argument values are retained in the evidence file.
"""
import argparse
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
import threading
import time
import uuid
import urllib.parse
import wave
import zipfile
import struct
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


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
    if args.group == "koboldcpp-authenticated-generation":
        values["kcpp_password"] = os.environ["HERMIT_LIVE_KCPP_PASSWORD"]
    if args.group == "koboldcpp-features":
        values["kcpp_admin_password"] = os.environ["HERMIT_LIVE_KCPP_ADMINPASSWORD"]
    values["session_id"] = "hermit-live-" + uuid.uuid4().hex
    if args.group == "ollama-registry-push":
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
    if args.group == "vllm-omni-haru":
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
    if args.group == "stable-diffusion-training":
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
    if not cases:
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
    if args.group == "llama-cpp-proxy":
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
    if args.group == "comfyui-assets":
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
    if args.group == "comfyui-agent":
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
    if args.group in ("stable-diffusion-auth", "stable-diffusion-webui-ui"):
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
    task_id = None
    conversation = "hermit-live-" + uuid.uuid4().hex
    for case_index, case in enumerate(cases):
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
            request = dict(case["dll_request"])
            request_file.write_text(json.dumps(request, ensure_ascii=False) + "\n", encoding="utf-8")
            try:
                result = subprocess.run([str(build / "library-package-test/consumer/hermit_execute_example.exe"),
                    str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1",
                    "--port", str(args.port)], capture_output=True, timeout=case.get("timeout", 300), env=env)
                if case.get("check") == "dll_json":
                    valid = False
                    if result.returncode == 0:
                        value = json.loads(result.stdout)
                        operation = request["operation"]
                        backend = request["backend"]
                        if operation == "models":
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
                        elif operation == "chat":
                            if backend == "ollama":
                                valid = value.get("done") is True and isinstance(value.get("message", {}).get("content"), str)
                            elif backend == "lm-studio":
                                valid = isinstance(value.get("output"), list) and bool(value["output"])
                            else:
                                choices = value.get("choices")
                                valid = isinstance(choices, list) and bool(choices) and isinstance(
                                    choices[0].get("message", {}).get("content"), str)
                        elif operation == "comfy":
                            valid = isinstance(value.get("system"), dict) and isinstance(value.get("devices"), list)
                        elif operation == "stable-diffusion-api":
                            valid = isinstance(value.get("sd_model_checkpoint"), str)
                        elif operation == "responses":
                            status = value.get("status")
                            details = value.get("incomplete_details") or {}
                            valid = (value.get("object") == "response" and isinstance(value.get("id"), str)
                                     and (status == "completed" or (status == "incomplete" and details.get("reason") == "max_output_tokens"))
                                     and isinstance(value.get("output"), list) and bool(value["output"]))
                            if not valid:
                                print(case["id"], "response shape", [(key, type(item).__name__) for key, item in value.items()],
                                      "status", value.get("status"), "object", value.get("object"), flush=True)
                else:
                    valid = result.returncode == 0 and result.stdout.startswith(b"RIFF") and result.stdout[8:12] == b"WAVE"
                if not valid:
                    print(case["id"], "DLL exit", result.returncode, "response bytes", len(result.stdout),
                          "HTTP status", re.findall(rb"http_status[=: ]+([0-9]{3})", result.stderr), flush=True)
                results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid})
            finally:
                request_file.unlink(missing_ok=True)
            continue
        if case.get("response_step"):
            step = case["response_step"]
            if step == "create":
                body = {"model": "hermit-live", "input": "Count upwards from one.", "max_output_tokens": 512,
                        "ignore_eos": True, "store": True, "background": True}
                command = [str(args.hermit), "responses", "create", *common, "--request-json", json.dumps(body)]
            else:
                response_id = values.get("live_response_id", "")
                if not re.fullmatch(r"[A-Za-z0-9_-]+", response_id):
                    results.append({"id": case["id"], "case_index": case_index, "exit": 1, "valid": False})
                    continue
                path = "/v1/responses/" + response_id + ("/cancel" if step == "cancel" else "")
                command = [str(args.hermit), "backend-api", "request", *common, "--http-method",
                           "POST" if step == "cancel" else "GET", "--http-path", path]
            result = subprocess.run(command, capture_output=True, timeout=120, env=env)
            try:
                value = json.loads(result.stdout)
                valid = result.returncode == 0 and isinstance(value.get("id"), str) and bool(value["id"])
                if step == "create" and valid:
                    values["live_response_id"] = value["id"]
                    valid = value.get("status") in ("queued", "in_progress")
                elif valid:
                    valid = value["id"] == values.get("live_response_id")
                if step in ("cancel", "verify_cancel"):
                    valid = valid and value.get("status") == "cancelled"
            except (ValueError, AttributeError):
                valid = False
            print(case["id"], step, "passed" if valid else "failed", flush=True)
            results.append({"id": case["id"], "case_index": case_index, "exit": result.returncode, "valid": valid})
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
            if isinstance(error, subprocess.TimeoutExpired) and case.get("check") == "duplex_response":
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
    if args.group == "vllm-omni-haru":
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
    if args.group == "stable-diffusion-training" and log_dir.is_dir():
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
    args.output.write_text(json.dumps({"backend": args.backend, "evidence": "hermit_operation", "results": results}, indent=2) + "\n", encoding="utf-8")
    print(f"{args.backend}: {sum(r['valid'] for r in results)}/{len(results)} passed")
    raise SystemExit(0 if all(r["valid"] for r in results) else 1)


if __name__ == "__main__":
    main()
