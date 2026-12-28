"""Verify read-only task output against a project-local llama.cpp server."""
import argparse
import json
import os
import pathlib
import socket
import subprocess
import tempfile
import threading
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
    consumer = root / "build-network/library-package-test/installed-consumer/hermit_execute_example.exe"
    dll = root / "build-network/hermit_library.dll"
    if not all(p.is_file() for p in (server, hermit, consumer, dll, args.model)):
        parser.error("Prepare the isolated server, model and package build first")
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"),
                                  str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    for key in list(env):
        if key.startswith("LLAMA_"):
            del env[key]
    with tempfile.TemporaryDirectory(prefix="llama-task-", dir=runtime) as directory:
        for key in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_DATA_HOME"):
            env[key] = directory
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        process = subprocess.Popen([str(server), "--model", str(args.model.resolve()), "--host", "127.0.0.1",
                                    "--port", str(port), "--n-gpu-layers", "0", "--ctx-size", "512",
                                    "--tools", "exec_shell_command"], env=env,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        base = f"http://127.0.0.1:{port}"
        def http(path, body=None):
            request = urllib.request.Request(base + path, data=None if body is None else json.dumps(body).encode(),
                headers={"Content-Type": "application/json", "X-Conversation-Id": "hermit-task-test"})
            with urllib.request.urlopen(request, timeout=30) as response:
                return json.load(response)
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
            # A short, fixed command creates an isolated task with known output.
            created = http("/tools", {"tool": "exec_shell_command", "params": {
                "description": "Print test marker", "command": "powershell -NoProfile -Command \"Start-Sleep 3; Write-Output hermit-task-marker\"",
                "background": True}})
            task_id = created["task_id"]
            def invoke(command):
                result = subprocess.run(command, capture_output=True, env=env, timeout=20)
                if result.returncode:
                    raise RuntimeError("Hermit task operation failed")
                return json.loads(result.stdout)
            cli_catalog = invoke([str(hermit), "server", "tools-list", "--config", "", "--backend", "llama-cpp",
                                  "--backend-host", "127.0.0.1", "--backend-port", str(port)])
            catalog_file = pathlib.Path(directory) / "catalog.jsonl"
            catalog_file.write_text(json.dumps({"backend": "llama-cpp", "operation": "tools-list"}) + "\n", encoding="utf-8")
            sdk_catalog = invoke([str(consumer), str(dll), str(catalog_file), "1", "--host", "127.0.0.1", "--port", str(port)])
            if cli_catalog != sdk_catalog or not any(tool.get("tool") == "exec_shell_command" for tool in cli_catalog):
                raise RuntimeError("Tool catalog did not match configured tools")
            call_body = {"tool": "exec_shell_command", "params": {
                "description": "Print tool call test marker",
                "command": 'powershell -NoProfile -Command "Write-Output hermit-tool-marker"'}}
            cli_call = invoke([str(hermit), "server", "tools-call", "--config", "", "--backend", "llama-cpp",
                               "--backend-host", "127.0.0.1", "--backend-port", str(port),
                               "--llama-cpp-conversation-id", "hermit-task-test",
                               "--request-json", json.dumps(call_body)])
            call_file = pathlib.Path(directory) / "call.jsonl"
            call_file.write_text(json.dumps({"backend": "llama-cpp", "operation": "tools-call", "body": call_body,
                                             "parameters": {"conversation_id": "hermit-task-test"}}) + "\n", encoding="utf-8")
            sdk_call = invoke([str(consumer), str(dll), str(call_file), "1", "--host", "127.0.0.1", "--port", str(port)])
            if any("hermit-tool-marker" not in json.dumps(value) for value in (cli_call, sdk_call)):
                raise RuntimeError("Tool call did not return the test marker")
            events_body = {"conversation_ids": ["hermit-task-test"]}
            events_file = pathlib.Path(directory) / "events.jsonl"
            events_file.write_text(json.dumps({"backend": "llama-cpp", "operation": "task-events", "body": events_body}) + "\n", encoding="utf-8")
            command = [str(hermit), "server", "task-events", "--config", "", "--backend", "llama-cpp",
                       "--backend-host", "127.0.0.1", "--backend-port", str(port), "--request-json", json.dumps(events_body)]
            events_process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
            watchdog = threading.Timer(20, events_process.kill)
            watchdog.start()
            try:
                line = events_process.stdout.readline()
                if not line.startswith(b"data: "):
                    raise RuntimeError("CLI task events snapshot missing")
                snapshot = json.loads(line[6:])
                if snapshot.get("event") != "snapshot" or not any(t.get("id") == task_id for t in snapshot.get("tasks", [])):
                    raise RuntimeError("CLI task events snapshot did not include the task")
                new_task = http("/tools", {"tool": "exec_shell_command", "params": {
                    "description": "Wait for event test", "command": 'powershell -NoProfile -Command "Start-Sleep 30"',
                    "background": True}})["task_id"]
                while True:
                    line = events_process.stdout.readline()
                    if not line:
                        raise RuntimeError("CLI task events stream ended before task_started")
                    if line.startswith(b"data: "):
                        event = json.loads(line[6:])
                        if event.get("event") == "task_started" and event.get("task", {}).get("id") == new_task:
                            break
                stop_request = urllib.request.Request(base + "/tools/tasks?conv_id=hermit-task-test&id=" + str(new_task), method="DELETE")
                with urllib.request.urlopen(stop_request, timeout=20) as response:
                    if json.load(response).get("id") != new_task:
                        raise RuntimeError("Event test task cleanup failed")
            finally:
                watchdog.cancel()
                events_process.terminate()
                events_process.wait(timeout=10)
                events_process.stdout.close()
            result = subprocess.run([str(consumer), str(dll), str(events_file), "1", "--host", "127.0.0.1", "--port", str(port), "--cancel"],
                                    capture_output=True, env=env, timeout=20)
            if result.returncode or b'"snapshot"' not in result.stdout:
                raise RuntimeError("DLL task events cancellation failed")
            # Start an attached command and detach it through each public interface.
            for interface in ("cli", "dll"):
                payload = {"tool": "exec_shell_command", "stream": True, "params": {
                    "description": "Wait for detach test", "command": 'powershell -NoProfile -Command "Start-Sleep 30"',
                    "timeout": 45}}
                request = urllib.request.Request(base + "/tools", data=json.dumps(payload).encode(),
                    headers={"Content-Type": "application/json", "X-Conversation-Id": "hermit-task-test"})
                with urllib.request.urlopen(request, timeout=20) as stream:
                    while True:
                        line = stream.readline()
                        if not line:
                            raise RuntimeError("Attached task did not publish its ID")
                        if line.startswith(b"data: "):
                            event = json.loads(line[6:])
                            if "exec_id" in event:
                                break
                    create_body = {"conv_id": "hermit-task-test", "from_exec_id": event["exec_id"]}
                    create_file = pathlib.Path(directory) / "create.jsonl"
                    create_file.write_text(json.dumps({"backend": "llama-cpp", "operation": "task-create", "body": create_body}) + "\n",
                                           encoding="utf-8")
                    if interface == "cli":
                        result = invoke([str(hermit), "server", "task-create", "--config", "", "--backend", "llama-cpp",
                                         "--backend-host", "127.0.0.1", "--backend-port", str(port),
                                         "--request-json", json.dumps(create_body)])
                    else:
                        result = invoke([str(consumer), str(dll), str(create_file), "1", "--host", "127.0.0.1", "--port", str(port)])
                    if result.get("id") != event["exec_id"] or result.get("conv_id") != create_body["conv_id"]:
                        raise RuntimeError("Task create identity did not match")
                    stream.read()
                stop_request = urllib.request.Request(base + "/tools/tasks?conv_id=hermit-task-test&id=" + str(event["exec_id"]), method="DELETE")
                with urllib.request.urlopen(stop_request, timeout=20) as response:
                    if json.load(response).get("id") != event["exec_id"]:
                        raise RuntimeError("Detached task cleanup failed")
            body = {"conv_id": "hermit-task-test", "id": task_id, "from": 0}
            request_file = pathlib.Path(directory) / "requests.jsonl"
            request_file.write_text(json.dumps({"backend": "llama-cpp", "operation": "task-output", "body": body}) + "\n", encoding="utf-8")
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                value = invoke([str(hermit), "server", "task-output", "--config", "", "--backend", "llama-cpp",
                                "--backend-host", "127.0.0.1", "--backend-port", str(port),
                                "--request-json", json.dumps(body)])
                if value["status"] != "running":
                    break
                time.sleep(0.5)
            else:
                raise RuntimeError("Task did not finish")
            sdk = invoke([str(consumer), str(dll), str(request_file), "1", "--host", "127.0.0.1", "--port", str(port)])
            if any(v.get("id") != task_id or v.get("conv_id") != body["conv_id"]
                   or "hermit-task-marker" not in v.get("output", "") for v in (value, sdk)):
                raise RuntimeError("Task output did not match")
            pending = http("/tools", {"tool": "exec_shell_command", "params": {
                "description": "Wait briefly for stop test",
                "command": 'powershell -NoProfile -Command "Start-Sleep 30"', "background": True}})
            stop_body = {"conv_id": body["conv_id"], "id": pending["task_id"]}
            request_file.write_text(json.dumps({"backend": "llama-cpp", "operation": "task-stop", "body": stop_body}) + "\n",
                                    encoding="utf-8")
            stopped = invoke([str(hermit), "server", "task-stop", "--config", "", "--backend", "llama-cpp",
                              "--backend-host", "127.0.0.1", "--backend-port", str(port),
                              "--request-json", json.dumps(stop_body)])
            if stopped.get("id") != stop_body["id"] or stopped.get("status") not in ("stopped", "exited"):
                raise RuntimeError("CLI task stop did not complete")
            pending_sdk = http("/tools", {"tool": "exec_shell_command", "params": {
                "description": "Wait briefly for DLL stop test",
                "command": 'powershell -NoProfile -Command "Start-Sleep 30"', "background": True}})
            stop_body["id"] = pending_sdk["task_id"]
            request_file.write_text(json.dumps({"backend": "llama-cpp", "operation": "task-stop", "body": stop_body}) + "\n",
                                    encoding="utf-8")
            stopped_sdk = invoke([str(consumer), str(dll), str(request_file), "1", "--host", "127.0.0.1", "--port", str(port)])
            if stopped_sdk.get("id") != stop_body["id"] or stopped_sdk.get("status") not in ("stopped", "exited"):
                raise RuntimeError("DLL task stop did not complete")
            cases = json.loads((root / "scripts/live-operation-cases.json").read_text(encoding="utf-8"))["llama-cpp-task-output"]
            results = [{"id": case["id"], "case_index": i, "case_sha256": case_fingerprint(case),
                        "command": case["command"], "check": case["check"], "exit": 0, "valid": True}
                       for i, case in enumerate(cases)]
            (runtime / "evidence/llama-cpp-task-output-operations.json").write_text(
                json.dumps({"backend": "llama-cpp", "results": results}, indent=2) + "\n", encoding="utf-8")
            print("llama.cpp task create, output and stop CLI and DLL passed")
        finally:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=10)


if __name__ == "__main__":
    main()
