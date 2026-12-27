"""Verify hosted Ollama rejects a synthetic credential, without using an account."""
import json
import argparse
import os
import pathlib
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--dll", action="store_true")
    args = parser.parse_args()
    root = pathlib.Path(__file__).resolve().parent.parent
    hermit = root / "build-network/hermit.exe"
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"),
                                  str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    key = "hermit-invalid-live-fixture"
    cases = [
        ("OLL-008", ["usage", "show"], "/api/usage?range=24h&scope=self", None),
        ("OLL-022", ["balance", "show"], "/api/balance", None),
        ("OLL-009", ["web", "search", "--query", "public astronomy"],
         "/api/web_search", {"query": "public astronomy", "max_results": 5}),
        ("OLL-023", ["web", "fetch", "--ollama-web-url", "https://example.com"],
         "/api/web_fetch", {"url": "https://example.com"}),
    ]
    results = []
    for identifier, command, path, body in cases:
        request = urllib.request.Request("https://ollama.com" + path,
            data=json.dumps(body).encode() if body else None,
            headers={"Authorization": "Bearer " + key, "Content-Type": "application/json",
                     "User-Agent": "Hermit-live-validation"})
        try:
            with urllib.request.urlopen(request, timeout=30) as response:
                status = response.status
        except urllib.error.HTTPError as error:
            status = error.code
        if args.dll:
            operations = {"OLL-008": {"operation": "usage", "parameters": {"usage_range": "24h"}},
                          "OLL-022": {"operation": "balance"},
                          "OLL-009": {"operation": "web-search", "parameters": {"query": "public astronomy"}},
                          "OLL-023": {"operation": "web-fetch", "parameters": {"url": "https://example.com"}}}
            env["HERMIT_LIVE_SYNTHETIC_KEY"] = key
            with tempfile.TemporaryDirectory(dir=root / ".tools/live-backends") as directory:
                request_file = pathlib.Path(directory) / "request.jsonl"
                request_file.write_text(json.dumps({"backend": "ollama", **operations[identifier]}) + "\n", encoding="utf-8")
                build = root / "build-network"
                result = subprocess.run([str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                    str(build / "hermit_library.dll"), str(request_file), "1", "--host", "https://ollama.com", "--key-env",
                    "HERMIT_LIVE_SYNTHETIC_KEY"], capture_output=True, timeout=40, env=env)
            valid = status in (401, 403) and result.returncode == 1 and (
                f"HTTP {status}".encode() in result.stderr)
        else:
            result = subprocess.run([str(hermit), *command, "--backend", "ollama", "--api-key", key,
                                     "--config", "", "--network-request-timeout", "30"],
                                    capture_output=True, timeout=40, env=env)
            valid = status in (401, 403) and result.returncode == 1
        print(identifier, "HTTP", status, "exit", result.returncode, "verified" if valid else "unverified")
        results.append({"id": identifier, "status": status, "valid": valid, "exit": result.returncode})
    name = "ollama-hosted-dll-auth" if args.dll else "ollama-hosted-auth"
    output = root / (".tools/live-backends/evidence/" + name + "-operations.json")
    output.write_text(json.dumps({"backend": name, "results": results}, indent=2), encoding="utf-8")
    return 0 if all(result["valid"] for result in results) else 1


if __name__ == "__main__":
    sys.exit(main())
