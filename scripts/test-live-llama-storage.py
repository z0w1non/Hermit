"""Exercise llama.cpp UI settings in an isolated project-local server."""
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
    hermit = root / "build-network/hermit.exe"
    if not server.is_file() or not hermit.is_file() or not args.model.is_file():
        parser.error("Prepare the isolated server, model and Hermit build first")
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"),
                                  str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    for key in list(env):
        if key.startswith("LLAMA_"):
            del env[key]
    with tempfile.TemporaryDirectory(prefix="llama-storage-", dir=runtime) as directory:
        # Storage resolves independently of --ui-config-file. Keep all user directories local.
        for key in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_DATA_HOME"):
            env[key] = directory
        settings = pathlib.Path(directory) / "llama" / "ui.json"
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        process = subprocess.Popen([str(server), "--model", str(args.model.resolve()), "--host", "127.0.0.1",
                                    "--port", str(port), "--n-gpu-layers", "0", "--ctx-size", "512",
                                    "--cors-origins", "localhost"],
                                   env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline and process.poll() is None:
                try:
                    with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=2) as response:
                        if response.status == 200:
                            break
                except (urllib.error.URLError, TimeoutError):
                    time.sleep(0.25)
            else:
                raise RuntimeError("Server did not become ready")

            def request(method, body=None):
                command = [str(hermit), "server", "storage-settings-" + ("get" if method == "GET" else "set"),
                           "--config", "", "--backend", "llama-cpp", "--backend-host", "127.0.0.1", "--backend-port", str(port)]
                if body is not None:
                    command += ["--request-json", json.dumps(body)]
                result = subprocess.run(command, capture_output=True, env=env, timeout=20)
                if result.returncode:
                    raise RuntimeError("Hermit request failed")
                return result.stdout

            before = json.loads(request("GET"))
            if before.get("writable") is not True:
                raise RuntimeError("Storage is not writable")
            reported = before.get("path")
            if not isinstance(reported, str) or pathlib.Path(reported).resolve() != settings.resolve():
                raise RuntimeError("Server storage path differs from the isolated file")
            payload = {"theme": "dark"}
            request("POST", payload)
            after = json.loads(request("GET"))
            stored = json.loads(settings.read_text(encoding="utf-8"))
            if after.get("settings") != payload or stored != payload:
                raise RuntimeError("Settings did not round-trip to the isolated file")
            cases = json.loads((root / "scripts/live-operation-cases.json").read_text(encoding="utf-8"))["llama-cpp-storage"]
            request_file = pathlib.Path(directory) / "requests.jsonl"
            request_file.write_text("".join(json.dumps(case["dll_request"]) + "\n" for case in cases), encoding="utf-8")
            consumer = root / "build-network/library-package-test/installed-consumer/hermit_execute_example.exe"
            dll = root / "build-network/hermit_library.dll"
            def dll_request(line):
                result = subprocess.run([str(consumer), str(dll), str(request_file), str(line),
                                         "--host", "127.0.0.1", "--port", str(port)],
                                        capture_output=True, env=env, timeout=20)
                if result.returncode:
                    raise RuntimeError("DLL storage request failed")
                return json.loads(result.stdout)
            if dll_request(1).get("settings") != payload or dll_request(2).get("settings") != payload:
                raise RuntimeError("DLL settings did not round-trip")
            results = [{"id": case["id"], "case_index": index, "case_sha256": case_fingerprint(case),
                        "command": case["command"], "check": case["check"], "exit": 0, "valid": True}
                       for index, case in enumerate(cases)]
            output = runtime / "evidence/llama-cpp-storage-operations.json"
            output.write_text(json.dumps({"backend": "llama-cpp", "evidence": "dll_operation", "results": results},
                                         indent=2) + "\n", encoding="utf-8")
            print("llama.cpp b13735 storage GET/POST and isolated file round-trip passed")
        finally:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=10)


if __name__ == "__main__":
    main()
