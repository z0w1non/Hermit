"""Exercise a locally saved workflow through the isolated Comfy agent."""
import json
import os
import pathlib
import subprocess
import sys
import urllib.error
import urllib.request
import uuid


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
    body = {"type": "doc_subscribe", "data": {"v": 1, "workflow_id": workflow_id,
        "state_vector_b64": "AA==", "known_lineage_seq": 0, "supports_reseed": True, "schema_version": 1}}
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
    output = root / ".tools/live-backends/evidence/comfyui-local-subscribe-operations.json"
    output.write_text(json.dumps({"backend": "comfyui-local-subscribe", "results": [
        {"id": "CU-050", "valid": refused and result.returncode == 0, "exit": result.returncode}
    ]}, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
