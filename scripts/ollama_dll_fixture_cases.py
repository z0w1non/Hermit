"""Requests and response checks exercised by the isolated Ollama DLL fixtures."""

PROXY_CASES = [
    ("OLL-042", {"operation": "balance", "parameters": {"http_path": "/api/balance"}}, "dll_ollama_local_cloud"),
    ("OLL-043", {"operation": "usage", "parameters": {"http_path": "/api/usage", "usage_range": "24h"}}, "dll_ollama_local_cloud"),
    ("OLL-019", {"operation": "web-search", "parameters": {"web_target": "local", "query": "public test query"}}, "dll_ollama_proxy"),
    ("OLL-026", {"operation": "web-fetch", "parameters": {"web_target": "local", "url": "https://example.com/"}}, "dll_ollama_proxy"),
]
ACCOUNT_CASES = [
    ("OLL-046", {"operation": "signout"}, "dll_ollama_account"),
    ("OLL-041", {"operation": "disconnect", "parameters": {"account_key": "hermit-nonexistent-fixture"}}, "dll_ollama_account"),
]
LOCAL_CLOUD_CASES = [
    ("OLL-043", {"operation": "usage", "parameters": {"usage_range": "24h", "usage_scope": "self", "http_path": "/api/usage"}}, "dll_ollama_local_cloud"),
    ("OLL-042", {"operation": "balance", "parameters": {"http_path": "/api/balance"}}, "dll_ollama_local_cloud"),
]
LOCAL_WEB_CASES = [
    ("OLL-009", {"operation": "web-search", "parameters": {"query": "public astronomy", "web_target": "local"}}, "dll_ollama_local_web"),
    ("OLL-023", {"operation": "web-fetch", "parameters": {"url": "https://example.com/", "web_target": "local"}}, "dll_ollama_local_web"),
]


def fixture_definition(identifier, request, check):
    return {"id": identifier, "dll_request": {"backend": "ollama", **request}, "check": check}
