"""Verify Ollama local cloud proxy forwarding through the DLL and isolated upstream."""
import json
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main():
    port = sys.argv[1]
    build = ROOT / "build-network"
    env = os.environ.copy()
    env["HERMIT_FIXTURE_KEY"] = "hermit-local-proxy-fixture"
    results = []
    with tempfile.TemporaryDirectory(dir=ROOT / ".tools/live-backends") as directory:
        request_file = pathlib.Path(directory) / "request.jsonl"
        cases = [
            ("OLL-042", {"operation": "request", "method": "GET", "path": "/api/balance"}),
            ("OLL-043", {"operation": "request", "method": "GET", "path": "/api/usage?range=24h&scope=self"}),
            ("OLL-019", {"operation": "web-search", "parameters": {"web_target": "local", "query": "public test query"}}),
            ("OLL-026", {"operation": "web-fetch", "parameters": {"web_target": "local", "url": "https://example.com/"}}),
        ]
        for identifier, fields in cases:
            request = {"backend": "ollama", **fields}
            request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
            arguments = [str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1", "--port", port,
                ]
            if identifier in ("OLL-042", "OLL-043"):
                arguments += ["--key-env", "HERMIT_FIXTURE_KEY"]
            result = subprocess.run(arguments, capture_output=True, timeout=60, env=env)
            try:
                response = json.loads(result.stdout)
                if identifier == "OLL-042":
                    valid = response.get("purchased", {}).get("balance_usd") == 0
                elif identifier == "OLL-043":
                    valid = (response.get("range") == "24h" and response.get("scope") == "self"
                             and response.get("totals", {}).get("request_count") == 0 and response.get("buckets") == [])
                elif identifier == "OLL-019":
                    valid = isinstance(response.get("results"), list) and bool(response["results"])
                else:
                    valid = isinstance(response.get("title"), str) and isinstance(response.get("links"), list)
                valid = valid and result.returncode == 0
            except (ValueError, AttributeError):
                valid = False
            results.append({"id": identifier, "exit": result.returncode, "valid": valid, "check": "dll_ollama_proxy"})
            print(identifier, "passed" if valid else "failed", flush=True)
    output = ROOT / ".tools/live-backends/evidence/ollama-dll-proxy-operations.json"
    output.write_text(json.dumps({"backend": "ollama", "results": results}, indent=2), encoding="utf-8")
    return 0 if all(result["valid"] for result in results) else 1


if __name__ == "__main__":
    sys.exit(main())
