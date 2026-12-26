"""Exercise account mutations against an isolated Ollama account fixture."""
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main():
    build = ROOT / "build-network"
    port = sys.argv[1]
    results = []
    with tempfile.TemporaryDirectory(dir=ROOT / ".tools/live-backends") as directory:
        request_file = pathlib.Path(directory) / "request.jsonl"
        cases = [
            ("OLL-046", {"operation": "signout"}),
            ("OLL-041", {"operation": "disconnect", "parameters": {"account_key": "hermit-nonexistent-fixture"}}),
        ]
        for identifier, fields in cases:
            request_file.write_text(json.dumps({"backend": "ollama", **fields}) + "\n", encoding="utf-8")
            command = [str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                       str(build / "hermit_library.dll"), str(request_file), "1",
                       "--host", "127.0.0.1", "--port", port]
            response = subprocess.run(command, capture_output=True, timeout=60)
            valid = response.returncode == 0 and response.stdout.strip() in (b"", b"null")
            results.append({"id": identifier, "exit": response.returncode, "valid": valid, "check": "dll_ollama_account"})
            print(identifier, "passed" if valid else "failed", flush=True)
    output = ROOT / ".tools/live-backends/evidence/ollama-dll-account-fixture-operations.json"
    output.write_text(json.dumps({"backend": "ollama", "results": results}, indent=2), encoding="utf-8")
    return 0 if all(result["valid"] for result in results) else 1


if __name__ == "__main__":
    sys.exit(main())
