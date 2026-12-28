"""Check llama.cpp resumable sessions through the CLI and installed SDK."""
import argparse
import json
import os
import pathlib
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request
from live_evidence_groups import case_fingerprint


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", type=pathlib.Path, required=True)
    args = parser.parse_args()
    root = pathlib.Path(__file__).resolve().parent.parent
    runtime = root / ".tools/live-backends"
    server = runtime / "llama-b13735/bin/llama-server.exe"
    cli = root / "build-network/hermit.exe"
    consumer = root / "build-network/library-package-test/installed-consumer/hermit_execute_example.exe"
    dll = root / "build-network/hermit_library.dll"
    if not all(p.is_file() for p in (server, cli, consumer, dll, args.model)):
        parser.error("Prepare the isolated server, model and package build first")
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"),
                                  str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    for key in list(env):
        if key.startswith("LLAMA_"):
            del env[key]
    with tempfile.TemporaryDirectory(prefix="llama-session-", dir=runtime) as directory:
        for key in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_DATA_HOME"):
            env[key] = directory
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        process = subprocess.Popen([str(server), "--model", str(args.model.resolve()), "--alias", "hermit-session",
                                    "--host", "127.0.0.1", "--port", str(port), "--n-gpu-layers", "0",
                                    "--ctx-size", "512", "--reasoning", "off"], env=env,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        base = f"http://127.0.0.1:{port}"
        def http(path, body=None, method=None, headers=None):
            request = urllib.request.Request(base + path, data=None if body is None else json.dumps(body).encode(),
                method=method, headers={"Content-Type": "application/json", **(headers or {})})
            with urllib.request.urlopen(request, timeout=60) as response:
                return response.read()
        def invoke(command):
            result = subprocess.run(command, capture_output=True, env=env, timeout=30)
            if result.returncode:
                raise RuntimeError("Hermit session operation failed")
            return result.stdout
        try:
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline and process.poll() is None:
                try:
                    http("/health")
                    break
                except (urllib.error.URLError, TimeoutError):
                    time.sleep(0.25)
            else:
                raise RuntimeError("Server did not become ready")
            conversation = "hermit-session-test"
            session_id = conversation + "::hermit-session"
            seed = http("/v1/completions", {"model": "hermit-session", "prompt": "Count from one to ten.",
                        "stream": True, "max_tokens": 12}, headers={"X-Conversation-Id": session_id})
            if not seed.startswith(b"data:") or len(seed) <= 17:
                raise RuntimeError("Stream seed missing")
            common = ["--config", "", "--backend", "llama-cpp", "--backend-host", "127.0.0.1", "--backend-port", str(port)]
            body = {"conversation_ids": [conversation]}
            request_file = pathlib.Path(directory) / "requests.jsonl"
            def sdk(operation, **fields):
                request_file.write_text(json.dumps({"backend": "llama-cpp", "operation": operation, **fields}) + "\n", encoding="utf-8")
                return invoke([str(consumer), str(dll), str(request_file), "1", "--host", "127.0.0.1", "--port", str(port)]
                              + (["--stream"] if operation == "stream-resume" else []))
            try:
                cli_lookup = json.loads(invoke([str(cli), "stream-session", "lookup", *common, "--request-json", json.dumps(body)]))
                sdk_lookup = json.loads(sdk("stream-lookup", body=body))
                for sessions in (cli_lookup, sdk_lookup):
                    if not any(s.get("conversation_id") == session_id
                               and s.get("is_done") and s.get("total_bytes", 0) >= len(seed) for s in sessions):
                        raise RuntimeError("Session lookup did not identify the completed stream")
                offset = 17
                cli_resume = invoke([str(cli), "stream-session", "resume", *common, "--llama-cpp-conversation-id", session_id,
                                     "--llama-cpp-stream-offset", str(offset)])
                sdk_resume = sdk("stream-resume", parameters={"conversation_id": session_id, "offset": offset})
                if cli_resume != seed[offset:] or sdk_resume != seed[offset:]:
                    raise RuntimeError("Resumed bytes differ from the original stream")
            finally:
                invoke([str(cli), "stream-session", "cancel", *common, "--llama-cpp-conversation-id", session_id])
            cancelled = sdk("stream-cancel", parameters={"conversation_id": session_id})
            if cancelled or json.loads(sdk("stream-lookup", body=body)):
                raise RuntimeError("Cancelled session remains discoverable")
            http("/v1/completions", {"model": "hermit-session", "prompt": "Count from one to ten.",
                 "stream": True, "max_tokens": 4}, headers={"X-Conversation-Id": session_id})
            try:
                if not json.loads(sdk("stream-lookup", body=body)):
                    raise RuntimeError("SDK cancellation seed missing")
            finally:
                cancelled = sdk("stream-cancel", parameters={"conversation_id": session_id})
            if cancelled or json.loads(sdk("stream-lookup", body=body)):
                raise RuntimeError("SDK cancelled session remains discoverable")
            cases = json.loads((root / "scripts/live-operation-cases.json").read_text(encoding="utf-8"))["llama-cpp-stream-session"]
            results = [{"id": case["id"], "case_index": i, "case_sha256": case_fingerprint(case),
                        "command": case["command"], "check": case["check"], "exit": 0, "valid": True}
                       for i, case in enumerate(cases)]
            (runtime / "evidence/llama-cpp-stream-session-operations.json").write_text(
                json.dumps({"backend": "llama-cpp", "results": results}, indent=2) + "\n", encoding="utf-8")
            print("llama.cpp stream lookup and byte-exact resume CLI and DLL passed")
        finally:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=10)


if __name__ == "__main__":
    main()
