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
        for identifier, route in (("OLL-042", "/api/balance"), ("OLL-043", "/api/usage?range=24h&scope=self")):
            request = {"backend": "ollama", "operation": "request", "method": "GET", "path": route}
            request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
            result = subprocess.run([str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1", "--port", port,
                "--key-env", "HERMIT_FIXTURE_KEY"], capture_output=True, timeout=60, env=env)
            try:
                response = json.loads(result.stdout)
                valid = (response.get("purchased", {}).get("balance_usd") == 0 if identifier == "OLL-042"
                         else response.get("range") == "24h" and response.get("scope") == "self"
                         and response.get("totals", {}).get("request_count") == 0 and response.get("buckets") == [])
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
