"""Regression checks for the live probe's response validation."""
import importlib.util
import io
import pathlib
import struct
import unittest
import zipfile

spec = importlib.util.spec_from_file_location("live_probe", pathlib.Path(__file__).with_name("probe-live-operations.py"))
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)


class GenerationContractTests(unittest.TestCase):
    def test_sdk_stream_terminators(self):
        chat = {"backend": "vllm", "operation": "chat"}
        chunk = b'data: {"choices":[{"delta":{"content":"x"}}]}\n\n'
        self.assertTrue(probe.validate_sdk_stream(chat, chunk + b"data: [DONE]\n\n"))
        self.assertFalse(probe.validate_sdk_stream(chat, chunk))
        self.assertFalse(probe.validate_sdk_stream(chat, b"data: [DONE]\n\n" + chunk))
        native = {"backend": "llama-cpp", "operation": "completion"}
        self.assertTrue(probe.validate_sdk_stream(native, b'data: {"content":"x","stop":true}\n', True))
        self.assertFalse(probe.validate_sdk_stream(native, b'data: {"content":"x","stop":false}\n', True))
        ollama = {"backend": "ollama", "operation": "generate"}
        self.assertTrue(probe.validate_sdk_stream(ollama, b'{"response":"x","done":true}\n', True))
        self.assertFalse(probe.validate_sdk_stream(ollama, b'{"response":"x","done":true}\n{"done":false}\n', True))
        lm = {"backend": "lm-studio", "operation": "chat"}
        self.assertTrue(probe.validate_sdk_stream(lm,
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
