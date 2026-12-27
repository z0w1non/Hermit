"""Definitions for isolated Comfy Agent authorization probes."""
import json


def agent_dll_cases(workflow_id="{workflow_id}", origin="{origin}"):
    subscription = {"type": "doc_subscribe", "data": {
        "v": 1, "workflow_id": workflow_id, "state_vector_b64": "AA==",
        "known_lineage_seq": 0, "supports_reseed": True, "schema_version": 1}}
    return [
        {"id": "CU-049", "check": "http_auth_rejection", "expected_exit": 1,
         "dll_request": {"backend": "comfyui", "operation": "request", "method": "POST",
                         "path": "/api/agent/owner", "headers": {"Origin": origin},
                         "body": {"previous_credential": "invalid-hermit-test-credential"}}},
        {"id": "CU-050", "check": "websocket_unauthorized", "expected_exit": 0,
         "dll_request": {"backend": "comfyui", "operation": "websocket",
                         "path": "/api/agent/events", "headers": {"Origin": origin},
                         "messages": [{"text": json.dumps(subscription)}], "receive_count": 1}},
    ]
