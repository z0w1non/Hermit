"""Exercise ComfyUI chat routes through the installed SDK on an isolated server."""
import argparse
import json
import os
import pathlib
import subprocess
import tempfile
import time
import urllib.request
import urllib.parse
import uuid


def run_chat(port, build):
    build = pathlib.Path(build).resolve()
    executable = build / "library-package-test/installed-consumer/hermit_execute_example.exe"
    dll = build / "hermit_library.dll"
    root = pathlib.Path(__file__).resolve().parent.parent
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"),
                                  str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    with tempfile.TemporaryDirectory(prefix="comfy-chat-", dir=root / ".tools/live-backends") as temp:
        file = pathlib.Path(temp) / "request.jsonl"

        def request(method, path, body=None, status=0):
            item = {"backend": "comfyui", "operation": "request", "method": method, "path": path}
            if body is not None:
                item["body"] = body
            parsed = urllib.parse.urlsplit(path)
            route = parsed.path.removeprefix("/api")
            actions = {("GET", "/chat/files"): "chat-files", ("POST", "/chat/files"): "chat-create",
                       ("GET", "/chat/history"): "chat-history", ("GET", "/chat/waiting"): "chat-waiting",
                       ("POST", "/chat/input"): "chat-input", ("POST", "/chat/reset"): "chat-reset"}
            action = actions.get((method, route))
            if action and (not status or isinstance(body, dict) and bool(body)):
                item = {"backend": "comfyui", "operation": "comfy", "action": action,
                        "parameters": {"prefix": "api" if parsed.path.startswith("/api/") else "legacy"}}
                if body is not None:
                    item["body"] = body
                if parsed.query:
                    item["body"] = dict(urllib.parse.parse_qsl(parsed.query))
            file.write_text(json.dumps(item) + "\n", encoding="utf-8")
            result = subprocess.run([str(executable), str(dll), str(file), "1", "--host", "127.0.0.1", "--port", str(port)],
                                    capture_output=True, timeout=15, env=env)
            if status:
                if result.returncode != 1 or f"HTTP {status}".encode() not in result.stderr:
                    raise ValueError(f"Expected HTTP {status} for chat request")
                return None
            if result.returncode:
                raise ValueError("Chat request failed")
            return json.loads(result.stdout)

        name = "hermit-" + uuid.uuid4().hex
        prefix = "/api/chat"
        def enqueue(client_id):
            payload = {"client_id": client_id, "prompt": {"1": {
                "class_type": "HermitChatWait", "inputs": {"filename": name}}}}
            return request("POST", "/prompt", payload)["prompt_id"]

        if not isinstance(request("GET", prefix + "/files"), list):
            raise ValueError("Invalid chat file list")
        if request("POST", prefix + "/files", {"filename": name}) != {"filename": name}:
            raise ValueError("Invalid chat creation response")
        try:
            request("POST", prefix + "/files", {"filename": name}, 409)
            if name not in request("GET", "/chat/files"):
                raise ValueError("Legacy chat alias did not list created state")
            if request("GET", prefix + "/history?filename=" + name) != []:
                raise ValueError("New chat history was not empty")
            if request("GET", prefix + "/waiting?client_id=hermit-live") != []:
                raise ValueError("Unexpected pending input in isolated server")
            request("GET", prefix + "/waiting", status=400)
            request("POST", prefix + "/input", {"prompt_id": "p", "request_id": "r", "client_id": "c", "text": "hello"}, 404)
            request("POST", prefix + "/input", {}, 400)
            client_id = "hermit-" + uuid.uuid4().hex
            prompt_id = enqueue(client_id)
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                waiting = request("GET", prefix + "/waiting?client_id=" + client_id)
                if waiting:
                    break
                time.sleep(0.1)
            else:
                raise ValueError("Chat input did not start")
            if len(waiting) != 1 or waiting[0]["prompt_id"] != prompt_id:
                raise ValueError("Unexpected waiting chat")
            reply = {"prompt_id": prompt_id, "request_id": waiting[0]["request_id"],
                     "client_id": client_id, "text": "hello"}
            request("POST", prefix + "/input", {**reply, "client_id": "other"}, 403)
            request("POST", prefix + "/input", {**reply, "prompt_id": "other"}, 409)
            if request("POST", prefix + "/input", reply) != {"request_id": reply["request_id"]}:
                raise ValueError("Chat reply was not acknowledged")
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                history = request("GET", "/history/" + prompt_id)
                if prompt_id in history:
                    break
                time.sleep(0.1)
            else:
                raise ValueError("Chat execution did not finish")
            if history[prompt_id].get("status", {}).get("status_str") != "success":
                raise ValueError("Chat execution failed")
            if history[prompt_id].get("outputs", {}).get("1", {}).get("text") != ["hello"]:
                raise ValueError("Chat input did not reach the completed node")
            if request("GET", prefix + "/waiting?client_id=" + client_id) != []:
                raise ValueError("Completed chat is still waiting")
            second_id = enqueue(client_id)
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                waiting = request("GET", prefix + "/waiting?client_id=" + client_id)
                if waiting:
                    break
                time.sleep(0.1)
            else:
                raise ValueError("Second chat input did not start")
            if waiting[0]["prompt_id"] != second_id:
                raise ValueError("Unexpected second chat")
            second_reply = {"prompt_id": second_id, "request_id": waiting[0]["request_id"],
                            "client_id": client_id, "text": "second"}
            if request("POST", prefix + "/input", second_reply) != {"request_id": second_reply["request_id"]}:
                raise ValueError("Second chat reply was not acknowledged")
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                history = request("GET", "/history/" + second_id)
                if second_id in history:
                    break
                time.sleep(0.1)
            else:
                raise ValueError("Second chat did not finish")
            if history[second_id].get("outputs", {}).get("1", {}).get("text") != ["second"]:
                raise ValueError("Second chat output did not match")
            request("POST", prefix + "/input", second_reply, 404)
            # A blocked async chat node may not observe the targeted interrupt.
            # Always release it through the chat API before leaving the fixture.
            interrupted_id = enqueue(client_id)
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                waiting = request("GET", prefix + "/waiting?client_id=" + client_id)
                if waiting:
                    break
                time.sleep(0.1)
            else:
                raise ValueError("Interrupt probe did not reach chat waiting")
            pending = waiting[0]
            body = json.dumps({"prompt_id": interrupted_id}).encode("utf-8")
            interrupt = urllib.request.Request(f"http://127.0.0.1:{port}/interrupt", data=body,
                                               headers={"Content-Type": "application/json"}, method="POST")
            with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(interrupt, timeout=3) as response:
                if response.status != 200:
                    raise ValueError("Interrupt request was rejected")
            deadline = time.monotonic() + 2
            while time.monotonic() < deadline:
                waiting = request("GET", prefix + "/waiting?client_id=" + client_id)
                if not waiting:
                    break
                time.sleep(0.1)
            if waiting:
                reply = {"prompt_id": interrupted_id, "request_id": pending["request_id"],
                         "client_id": client_id, "text": "cleanup"}
                request("POST", prefix + "/input", reply)
                print("Targeted interrupt did not release the blocked chat node", flush=True)
            else:
                print("Targeted interrupt released the blocked chat node", flush=True)
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                if interrupted_id in request("GET", "/history/" + interrupted_id):
                    break
                time.sleep(0.1)
            else:
                raise ValueError("Interrupt probe did not finish after cleanup")
        finally:
            if request("POST", prefix + "/reset", {"filename": name}) != {"filename": name}:
                raise ValueError("Invalid chat reset response")
        if name in request("GET", prefix + "/files"):
            raise ValueError("Chat state remained after reset")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("port", type=int)
    parser.add_argument("build", type=pathlib.Path)
    args = parser.parse_args()
    run_chat(args.port, args.build)
    print("ComfyUI chat lifecycle verified")
