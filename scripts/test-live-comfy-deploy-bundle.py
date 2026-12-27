"""Exercise ComfyUI's real bundle route with an isolated builder fixture.

Run with the project-local ComfyUI Python. Only the fixed builder URL is
overridden in the child process. No cloud credential or upload is used.
"""
import json
import os
import pathlib
import runpy
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = pathlib.Path(__file__).resolve().parent.parent
RUNTIME = ROOT / ".tools/live-backends"
KEY = "comfyui-" + "0" * 64


def server():
    builder = sys.argv[2]
    sys.argv = ["main.py", *sys.argv[3:]]
    sys.path.insert(0, str(RUNTIME / "comfyui"))
    import comfy.options
    comfy.options.enable_args_parsing()
    from app import comfy_api_env
    comfy_api_env._PROD_BUILDER_BASE_URL = builder
    comfy_api_env._STAGING_BUILDER_BASE_URL = builder
    runpy.run_path(str(RUNTIME / "comfyui/main.py"), run_name="__main__")


def main():
    accepted = threading.Event()

    class Builder(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_POST(self):
            try:
                payload = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                valid = (self.path == "/v1/import-bundles" and self.headers.get("X-API-Key") == KEY
                         and payload.get("source") == "comfyui" and payload.get("name") == "hermit-live"
                         and payload.get("workflow") == {"nodes": []}
                         and isinstance(payload.get("snapshot"), dict) and isinstance(payload.get("models"), list))
            except (ValueError, KeyError, TypeError):
                valid = False
            body = json.dumps({"id": "bundle-fixture", "workspaceId": "workspace-fixture",
                               "expiresAt": "2099-01-01T00:00:00Z"} if valid else {}).encode()
            self.send_response(201 if valid else 400)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            if valid:
                accepted.set()

    fixture = ThreadingHTTPServer(("127.0.0.1", 0), Builder)
    thread = threading.Thread(target=fixture.serve_forever, daemon=True)
    thread.start()
    with socket.socket() as port_socket:
        port_socket.bind(("127.0.0.1", 0))
        port = port_socket.getsockname()[1]
    run = pathlib.Path(tempfile.mkdtemp(prefix="comfy-bundle-", dir=RUNTIME))
    process = None
    try:
        env = os.environ.copy()
        for key in ("COMFY_API_KEY", "COMFY_CLOUD_API_KEY", "PYTHONPATH"):
            env.pop(key, None)
        env.update(HF_HUB_OFFLINE="1", HF_HUB_DISABLE_TELEMETRY="1", DO_NOT_TRACK="1", POSTHOG_DISABLED="1")
        args = [sys.executable, str(pathlib.Path(__file__).resolve()), "--server",
                f"http://127.0.0.1:{fixture.server_port}", "--listen", "127.0.0.1", "--port", str(port),
                "--cpu", "--disable-auto-launch", "--disable-all-custom-nodes", "--user-directory", str(run),
                "--input-directory", str(run), "--output-directory", str(run)]
        with (run / "server.log").open("wb") as log:
            process = subprocess.Popen(args, cwd=RUNTIME / "comfyui", env=env, stdout=log, stderr=log,
                                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            base = f"http://127.0.0.1:{port}"
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline and process.poll() is None:
                try:
                    with urllib.request.urlopen(base + "/system_stats", timeout=2):
                        break
                except OSError:
                    time.sleep(1)
            else:
                raise RuntimeError("ComfyUI readiness failed")
            hermit = ROOT / "build-network/hermit.exe"
            env["PATH"] = os.pathsep.join([str(ROOT / ".tools/msys64/ucrt64/bin"),
                                         str(ROOT / ".tools/msys64/usr/bin"), env.get("PATH", "")])
            summary_command = [str(hermit), "comfyui", "deploy-summary", "--comfyui-host", "127.0.0.1",
                               "--comfyui-port", str(port), "--config", ""]
            summary = subprocess.run(summary_command, capture_output=True, timeout=30, env=env)
            if summary.returncode or not all(type(json.loads(summary.stdout).get(key)) is int
                                             for key in ("custom_nodes", "models")):
                raise RuntimeError("ComfyUI deploy summary failed")
            command = [str(hermit), "comfyui", "deploy-bundle", "--comfyui-host", "127.0.0.1", "--comfyui-port", str(port),
                       "--config", "",
                       "--http-headers", json.dumps({"X-API-Key": KEY}), "--comfyui-api-options",
                       json.dumps({"name": "hermit-live", "workflow": {"nodes": []}})]
            if "--dll" in sys.argv:
                build = ROOT / "build-network"
                request_file = run / "request.jsonl"
                request_file.write_text(json.dumps({"backend": "comfyui", "operation": "comfy",
                    "action": "deploy-summary"}) + "\n", encoding="utf-8")
                consumer = [str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                    str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1", "--port", str(port)]
                summary = subprocess.run(consumer, capture_output=True, timeout=30, env=env)
                if summary.returncode or not all(type(json.loads(summary.stdout).get(key)) is int
                                                 for key in ("custom_nodes", "models")):
                    raise RuntimeError("ComfyUI DLL deploy summary failed")
                request_file.write_text(json.dumps({"backend": "comfyui", "operation": "comfy", "action": "deploy-bundle",
                    "headers": {"X-API-Key": KEY},
                    "body": {"name": "hermit-live", "workflow": {"nodes": []}}}) + "\n", encoding="utf-8")
                command = [str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                    str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1", "--port", str(port)]
            result = subprocess.run(command, capture_output=True, timeout=90, env=env)
            try:
                response = json.loads(result.stdout)
                valid = (result.returncode == 0 and accepted.is_set() and response.get("bundle_id") == "bundle-fixture"
                         and response.get("workspace_id") == "workspace-fixture" and bool(response.get("url"))
                         and bool(response.get("expires_at")))
            except (ValueError, AttributeError):
                valid = False
            if not valid:
                print("Bundle probe exit", result.returncode, "builder accepted", accepted.is_set(),
                      "diagnostic category", "usage" if b"options" in result.stderr.lower() else "other", flush=True)
            evidence = {"backend": "comfyui" if "--dll" in sys.argv else "comfyui-bundle-fixture", "results": [{"id": "CU-045", "exit": result.returncode, "valid": valid, **({"check": "dll_comfy_bundle"} if "--dll" in sys.argv else {})}]}
            (RUNTIME / "evidence" / ("comfyui-dll-bundle-operations.json" if "--dll" in sys.argv else "comfyui-bundle-fixture-operations.json")).write_text(json.dumps(evidence, indent=2), encoding="utf-8")
            if "--dll" in sys.argv and valid:
                (RUNTIME / "evidence/comfyui-dll-deploy-summary-operations.json").write_text(json.dumps({
                    "backend": "comfyui-dll-deploy", "results": [{"id": "CU-020", "valid": True,
                    "exit": 0, "check": "dll_comfy_deploy", "path": "/api/deploy/summary"}]}, indent=2), encoding="utf-8")
            if not valid:
                raise RuntimeError("ComfyUI bundle probe failed")
            print("CU-045 passed with isolated builder fixture")
    finally:
        if process is not None and process.poll() is None:
            process.kill()
            process.wait()
        fixture.shutdown()
        fixture.server_close()
        thread.join()
        shutil.rmtree(run)


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--server":
        server()
    else:
        main()
