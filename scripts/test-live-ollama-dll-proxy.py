"""Verify Ollama local cloud proxy forwarding through the DLL and isolated upstream."""
import json
import os
import pathlib
import subprocess
import sys
import tempfile
from live_evidence_groups import case_fingerprint
from ollama_dll_fixture_cases import PROXY_CASES, fixture_definition

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main():
    port = sys.argv[1]
    build = ROOT / "build-network"
    env = os.environ.copy()
    env["HERMIT_FIXTURE_KEY"] = "hermit-local-proxy-fixture"
    results = []
    with tempfile.TemporaryDirectory(dir=ROOT / ".tools/live-backends") as directory:
        request_file = pathlib.Path(directory) / "request.jsonl"
        for index, (identifier, fields, check) in enumerate(PROXY_CASES):
            definition = fixture_definition(identifier, fields, check)
            request = definition["dll_request"]
            request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
            arguments = [str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                str(build / "hermit_library.dll"), str(request_file), "1", "--host", "127.0.0.1", "--port", port,
                ]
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
            results.append({"id": identifier, "case_index": index, "case_sha256": case_fingerprint(definition),
                            "exit": result.returncode, "valid": valid, "check": check})
            print(identifier, "passed" if valid else "failed", flush=True)
    output = ROOT / ".tools/live-backends/evidence/ollama-dll-proxy-operations.json"
    output.write_text(json.dumps({"backend": "ollama", "results": results}, indent=2), encoding="utf-8")
    return 0 if all(result["valid"] for result in results) else 1


if __name__ == "__main__":
    sys.exit(main())
