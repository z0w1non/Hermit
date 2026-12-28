"""Regression checks for the live probe's response validation."""
import ast
import base64
import importlib.util
import io
import pathlib
import struct
import unittest
import zlib
import zipfile
from unittest import mock

spec = importlib.util.spec_from_file_location("live_probe", pathlib.Path(__file__).with_name("probe-live-operations.py"))
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)


class GenerationContractTests(unittest.TestCase):
    def test_style_editor_audio_requires_complete_non_silent_pcm(self):
        import wave

        def wav(samples):
            buffer = io.BytesIO()
            with wave.open(buffer, "wb") as audio:
                audio.setnchannels(1)
                audio.setsampwidth(2)
                audio.setframerate(24000)
                audio.writeframes(samples)
            return buffer.getvalue()

        valid = wav(b"\x01\x00\xff\x7f")
        self.assertTrue(probe.valid_style_editor_audio(valid))
        self.assertFalse(probe.valid_style_editor_audio(valid, require_gap=True))
        gap = wav(b"\x01\x00" + bytes(24000) + b"\xff\x7f")
        self.assertTrue(probe.valid_style_editor_audio(gap, require_gap=True))
        self.assertFalse(probe.valid_style_editor_audio(wav(bytes(24000) + b"\x01\x00"), require_gap=True))
        for invalid in [valid[:-1], wav(b""), wav(bytes(8)), b"RIFFxxxxWAVEdata", b""]:
            self.assertFalse(probe.valid_style_editor_audio(invalid))

    def test_textgen_image_response_checks_png_dimensions_count_and_encoding(self):
        def chunk(kind, data):
            return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

        png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 1, 1, 8, 2, 0, 0, 0))
               + chunk(b"IDAT", zlib.compress(b"\x00\x01\x02\x03")) + chunk(b"IEND", b""))
        encoded = base64.b64encode(png).decode("ascii")
        request = {"body": {"size": "1x1"}}
        response = {"created": 1, "data": [{"b64_json": encoded}]}
        self.assertTrue(probe.valid_textgen_image_response(request, response))
        self.assertFalse(probe.valid_textgen_image_response({"body": {"size": "2x1"}}, response))
        self.assertFalse(probe.valid_textgen_image_response({"body": {"size": "1x1", "n": 2}}, response))
        self.assertFalse(probe.valid_textgen_image_response(request, {"created": 1, "data": [{"b64_json": "!!!!"}]}))
        broken = base64.b64encode(png[:-1] + bytes([png[-1] ^ 1])).decode("ascii")
        self.assertFalse(probe.valid_textgen_image_response(request, {"created": 1, "data": [{"b64_json": broken}]}))
        request["body"]["response_format"] = "url"
        self.assertTrue(probe.valid_textgen_image_response(request, {
            "created": 1, "data": [{"url": "data:image/png;base64," + encoded}]}))

    def test_kobold_forwarded_native_routes(self):
        cases = {"KC-009": {"choices": [{"index": 0, "text": "ok"}]},
                 "KC-042": {"data": [{"id": "model"}]},
                 "KC-047": {"done": True, "response": "ok"},
                 "KC-048": {"done": True, "message": {"role": "assistant", "content": "ok"}}}
        for identity, response in cases.items():
            self.assertTrue(probe.validate_kobold_native_route(identity, response))
            self.assertFalse(probe.validate_kobold_native_route(identity, {}))
        self.assertFalse(probe.validate_kobold_native_route("KC-048", {"done": True, "message": {"content": "ok"}}))
        self.assertFalse(probe.validate_kobold_native_route("KC-042", {"data": []}))

    def test_embedding_vector_decoding(self):
        encoded = base64.b64encode(struct.pack("<2f", 1.0, -2.0)).decode()
        self.assertEqual(probe.decode_embedding_vectors([encoded], "base64"), [[1.0, -2.0]])
        self.assertEqual(probe.decode_embedding_vectors([[1, 2]], "float"), [[1, 2]])
        for value in ("", "!!!!", "YQ=="):
            with self.assertRaises(ValueError):
                probe.decode_embedding_vectors([value], "base64")

    def test_probe_does_not_shadow_shared_imports_in_main(self):
        source = pathlib.Path(probe.__file__).read_text(encoding="utf-8")
        main = next(node for node in ast.parse(source).body
                    if isinstance(node, ast.FunctionDef) and node.name == "main")
        local_imports = {alias.asname or alias.name.split(".")[0]
                         for node in ast.walk(main) if isinstance(node, (ast.Import, ast.ImportFrom))
                         for alias in node.names}
        self.assertFalse(local_imports & {"base64", "struct"})

    def test_path_specific_response_contract_is_checked(self):
        request = {"backend": "llama-cpp", "operation": "embeddings",
                   "parameters": {"http_path": "/embedding"}}
        with mock.patch.object(probe.shutil, "which", return_value=None):
            self.assertFalse(probe.check_sdk_response(request, b"[]"))
        with mock.patch.object(probe.shutil, "which", return_value=None):
            self.assertTrue(probe.check_sdk_response(
                {"backend": "ollama", "operation": "request"}, b"anything"))
        self.assertFalse(probe.check_sdk_response(
            {"backend": "ollama", "operation": "unknown-operation"}, b"{}"))

    def test_sdk_stream_terminators(self):
        chat = {"backend": "vllm", "operation": "chat"}
        chunk = (b'data: {"choices":[{"index":0,"delta":{"content":"x"}}]}\n\n'
                 b'data: {"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\n')
        self.assertTrue(probe.validate_sdk_stream(chat, chunk + b"data: [DONE]\n\n"))
        self.assertFalse(probe.validate_sdk_stream(chat, chunk))
        self.assertFalse(probe.validate_sdk_stream(chat, b"data: [DONE]\n\n" + chunk))
        native = {"backend": "llama-cpp", "operation": "completion"}
        self.assertTrue(probe.validate_sdk_stream(native, b'data: {"content":"x","stop":true}\n\n', True))
        self.assertFalse(probe.validate_sdk_stream(native, b'data: {"content":"x","stop":false}\n\n', True))
        ollama = {"backend": "ollama", "operation": "generate"}
        self.assertTrue(probe.validate_sdk_stream(ollama, b'{"model":"m","created_at":"now","response":"x","done":true}\n', True))
        self.assertFalse(probe.validate_sdk_stream(ollama, b'{"response":"x","done":true}\n{"done":false}\n', True))
        lm = {"backend": "lm-studio", "operation": "chat"}
        self.assertTrue(probe.validate_sdk_stream(lm,
            b'event: chat.start\ndata: {"type":"chat.start","model_instance_id":"m"}\n\n'
            b'event: chat.end\ndata: {"type":"chat.end","result":{"model_instance_id":"m",'
            b'"output":[],"stats":{"input_tokens":1,"total_output_tokens":0,"reasoning_output_tokens":0,'
            b'"tokens_per_second":1,"time_to_first_token_seconds":0}}}\n\n'))
        self.assertFalse(probe.validate_sdk_stream(lm,
            b'data: {"type":"chat.start"}\ndata: {"type":"chat.end","result":{}}\n'))
        self.assertFalse(probe.validate_sdk_stream(lm, b'data: {"type":"chat.end","result":{}}\n'))

    def test_depth_archive_requires_matching_npy_shape(self):
        def archive(shape, payload=b"1234"):
            header = repr({"descr": "<f2", "fortran_order": False, "shape": shape}).encode() + b"\n"
            array = b"\x93NUMPY\x01\x00" + len(header).to_bytes(2, "little") + header + payload
            buffer = io.BytesIO()
            with zipfile.ZipFile(buffer, "w") as output:
                output.writestr("depth.npy", array)
            return buffer.getvalue()

        self.assertTrue(probe.validate_depth_archive(archive((2, 2, 2)), 2))
        self.assertFalse(probe.validate_depth_archive(archive((2, 2, 2)), 3))
        self.assertFalse(probe.validate_depth_archive(archive((2, 0, 2)), 2))
        self.assertFalse(probe.validate_depth_archive(archive((2, 2, 2), b""), 2))
        self.assertFalse(probe.validate_depth_archive(b"invalid", 2))

    def test_mp4_requires_video_track_and_media(self):
        def box(kind, payload):
            return struct.pack(">I4s", len(payload) + 8, kind) + payload

        ftyp = box(b"ftyp", b"isom0000")
        handler = box(b"hdlr", b"\0" * 8 + b"vide")
        timing = box(b"mdhd", b"\0" * 20)
        movie = box(b"moov", box(b"trak", box(b"mdia", handler + timing)))
        media = box(b"mdat", b"sample")
        self.assertTrue(probe.validate_mp4_video(ftyp + movie + media))
        self.assertFalse(probe.validate_mp4_video(ftyp + media))
        self.assertFalse(probe.validate_mp4_video(ftyp + movie))
        self.assertFalse(probe.validate_mp4_video(ftyp + movie + media[:-1]))
        self.assertFalse(probe.validate_mp4_video((ftyp + movie + media).replace(b"vide", b"soun")))

    def test_numeric_payloads(self):
        validate = probe.validate_numeric_response
        for key in ("tokens", "ids"):
            self.assertTrue(validate(["tokenize", "encode"], {key: [1, 2]}))
            self.assertFalse(validate(["tokenize", "encode"], {key: [True]}))
        self.assertTrue(validate(["tokenize", "decode"], {"prompt": "hello"}))
        self.assertFalse(validate(["tokenize", "decode"], {"prompt": ""}))
        for value in ({"embedding": [0.1]}, {"embeddings": [[0.1]]},
                      {"data": [{"embedding": [0.1]}]}, [[0.1]], [0.1]):
            self.assertTrue(validate(["embeddings", "create"], value))
        for value in ({"data": []}, {"embedding": [float("nan")]}, {"embedding": [True]}):
            self.assertFalse(validate(["embeddings", "create"], value))
        self.assertTrue(validate(["rerank", "create"], {"results": [{"index": 0, "relevance_score": 0.5}]}))
        self.assertFalse(validate(["rerank", "create"], {"results": [{"index": 0}]}))

    def test_chat_accepts_text_or_reasoning_and_rejects_empty_choices(self):
        command = ["chat-completions", "create"]
        self.assertTrue(probe.validate_generation_response(command, {"choices": [{"index": 0, "message": {"content": "ok"}}]}))
        self.assertTrue(probe.validate_generation_response(command, {"choices": [{"index": 0, "message": {"content": "", "reasoning_content": "ok"}}]}))
        self.assertFalse(probe.validate_generation_response(command, {"choices": []}))
        self.assertFalse(probe.validate_generation_response(command, {"choices": [{"index": 0, "message": {"content": ""}}]}))

    def test_messages_and_token_count(self):
        self.assertTrue(probe.validate_generation_response(["messages", "create"],
            {"type": "message", "role": "assistant", "content": [{"type": "text", "text": "ok"}]}))
        self.assertFalse(probe.validate_generation_response(["messages", "create"], {"error": "failed"}))
        self.assertTrue(probe.validate_generation_response(["messages", "create"],
            {"type": "message", "role": "assistant", "content": [{"type": "thinking", "thinking": "reason"}]}))
        self.assertFalse(probe.validate_generation_response(["messages", "create"],
            {"type": "message", "role": "assistant", "content": [{"type": "thinking", "thinking": ""}]}))
        self.assertTrue(probe.validate_generation_response(["messages", "count-tokens"], {"input_tokens": 0}))
        self.assertFalse(probe.validate_generation_response(["messages", "count-tokens"], {"input_tokens": True}))

    def test_native_and_responses(self):
        self.assertTrue(probe.validate_generation_response(["native-chat", "create"],
            {"response_id": "r", "output": [{"type": "message", "content": "ok"}]}))
        self.assertFalse(probe.validate_generation_response(["native-chat", "create"], {"output": []}))
        self.assertTrue(probe.validate_generation_response(["native-generate", "create"], {"response": "ok"}))
        self.assertFalse(probe.validate_generation_response(["responses", "create"], {"object": "response", "status": "failed"}))
        self.assertTrue(probe.validate_generation_response(["responses", "create"],
            {"object": "response", "status": "completed", "output": [{"type": "message"}]}))


if __name__ == "__main__":
    unittest.main()
