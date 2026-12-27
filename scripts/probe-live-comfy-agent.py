"""Exercise a locally saved workflow through the isolated Comfy agent."""
import json
import os
import pathlib
import subprocess
import sys
import urllib.error
import urllib.request
import uuid
from comfy_agent_probe_cases import agent_dll_cases
from live_evidence_groups import case_fingerprint


def main():
    port = int(sys.argv[1])
    hermit = pathlib.Path(sys.argv[2]).resolve()
    base = f"http://127.0.0.1:{port}"

    def request(path, body=None):
        req = urllib.request.Request(base + path, data=json.dumps(body).encode() if body is not None else None,
            headers={"Content-Type": "application/json", "Origin": base})
        with urllib.request.urlopen(req, timeout=15) as response:
            return response.read()

    request("/userdata/workflows%2Fhermit-live.json?overwrite=false",
            {"id": "hermit-live", "nodes": [], "links": [], "version": 0.4})
    listing = json.loads(request("/api/workflows"))
    entries = listing.get("data", [])
    print("workflow count", len(entries), "field names",
          sorted(entries[0]) if entries and isinstance(entries[0], dict) else [], flush=True)
    if not entries:
        raise RuntimeError("Saved workflow missing from agent index")
    entry = entries[0]
    workflow_id = entry.get("id") or entry.get("workflow_id")
    if not isinstance(workflow_id, str) or not workflow_id:
        raise RuntimeError("Workflow ID missing")
    thread = str(uuid.uuid4())
    message_rejected = False
    try:
        response = request(f"/api/agent/threads/{thread}/messages", {
            "content": "Describe this workflow.", "workflow_id": workflow_id,
            "client_message_id": str(uuid.uuid4()), "client_id": str(uuid.uuid4()),
            "ask_kinds": [], "client_version": "hermit-live"})
        print("message accepted", sorted(json.loads(response)), flush=True)
    except urllib.error.HTTPError as error:
        print("message rejected", error.code, flush=True)
        message_rejected = error.code == 403
    env = os.environ.copy()
    root = hermit.parent.parent
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"),
                                  str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    requests = [case["dll_request"] for case in agent_dll_cases(workflow_id, base)]
    body = json.loads(requests[1]["messages"][0]["text"])
    requests[1]["messages"][0]["text"] = json.dumps(body)
    command = [str(hermit), "comfyui", "websocket", "--comfyui-host", "127.0.0.1", "--comfyui-port", str(port),
        "--config", "", "--comfyui-api-path", "/api/agent/events", "--http-headers",
        json.dumps({"Origin": base}), "--comfyui-api-websocket-send", json.dumps(body),
        "--comfyui-api-websocket-receive-count", "1"]
    result = subprocess.run(command, capture_output=True, timeout=30, env=env)
    frames = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
    print("websocket exit", result.returncode, "frames",
          [(frame.get("type"), sorted(frame.get("data", {})), frame.get("data", {}).get("ok"),
            frame.get("data", {}).get("code"), frame.get("data", {}).get("workflow_id") == workflow_id)
           for frame in frames], flush=True)
    subscribed = any(frame.get("type") == "doc_subscribed"
        and frame.get("data", {}).get("workflow_id") == workflow_id
        and frame.get("data", {}).get("ok") is True for frame in frames)
    refused = any(frame.get("type") == "doc_subscribed"
        and frame.get("data", {}).get("workflow_id") == workflow_id
        and frame.get("data", {}).get("ok") is False
        and frame.get("data", {}).get("code") == "unauthorized" for frame in frames)
    if result.returncode or not (subscribed or (message_rejected and refused)):
        raise RuntimeError("Unexpected workflow subscription response")
    print("subscription", "accepted" if subscribed else "unauthorized", flush=True)
    consumer = hermit.parent / "library-package-test/installed-consumer/hermit_execute_example.exe"
    dll = hermit.parent / "hermit_library.dll"
    request_file = root / ".tools/live-backends" / ("comfy-agent-" + uuid.uuid4().hex + ".jsonl")
    def execute_sdk(payload, stream=False):
        request_file.write_text(json.dumps(payload) + "\n", encoding="utf-8")
        args = [str(consumer), str(dll), str(request_file), "1", "--host", "127.0.0.1", "--port", str(port)]
        if stream:
            args.extend(["--stream", "--json-lines"])
        return subprocess.run(args, capture_output=True, timeout=30, env=env)
    try:
        owner = execute_sdk(requests[0])
        owner_refused = owner.returncode == 1 and b"HTTP 403" in owner.stderr
        subscription = execute_sdk(requests[1], stream=True)
        sdk_frames = [json.loads(line).get("text", "") for line in subscription.stdout.splitlines() if line.strip()]
        sdk_frames = [json.loads(frame) for frame in sdk_frames]
        subscription_refused = subscription.returncode == 0 and any(
            frame.get("type") == "doc_subscribed" and frame.get("data", {}).get("workflow_id") == workflow_id
            and frame.get("data", {}).get("ok") is False
            and frame.get("data", {}).get("code") == "unauthorized" for frame in sdk_frames)
    finally:
        request_file.unlink(missing_ok=True)
    if not owner_refused or not subscription_refused:
        raise RuntimeError("Unexpected SDK agent authorization response")
    print("SDK ownership and subscription rejection verified", flush=True)
    output = root / ".tools/live-backends/evidence/comfyui-local-subscribe-operations.json"
    output.write_text(json.dumps({"backend": "comfyui-local-subscribe", "results": [
        {"id": "CU-050", "valid": refused and result.returncode == 0, "exit": result.returncode}
    ]}, indent=2), encoding="utf-8")
    definitions = agent_dll_cases()
    results = [{"id": definition["id"], "valid": valid, "exit": code, "check": definition["check"],
                "case_index": index, "case_sha256": case_fingerprint(definition)}
               for index, (definition, valid, code) in enumerate(zip(definitions,
                   (owner_refused, subscription_refused), (owner.returncode, subscription.returncode)))]
    (output.parent / "comfyui-agent-dll-auth-operations.json").write_text(json.dumps({
        "backend": "comfyui-agent-dll-auth", "results": results}, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
