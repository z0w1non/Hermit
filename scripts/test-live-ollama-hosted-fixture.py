"""Test hosted Ollama operations against a loopback HTTPS fixture."""
import argparse
import json
import os
import pathlib
import subprocess
import sys
import threading
import tempfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit
import ssl
from live_evidence_groups import case_fingerprint
from ollama_dll_fixture_cases import LOCAL_CLOUD_CASES, LOCAL_WEB_CASES, fixture_definition

ROOT = pathlib.Path(__file__).resolve().parent.parent
KEY = "hermit-synthetic-fixture"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("certificate", nargs="?")
    parser.add_argument("private_key", nargs="?")
    parser.add_argument("--dll", action="store_true")
    parser.add_argument("--local-web", action="store_true")
    parser.add_argument("--local-cloud", action="store_true")
    args = parser.parse_args()
    if args.local_web and not args.dll:
        parser.error("--local-web requires --dll")
    if args.local_cloud and (not args.dll or args.local_web):
        parser.error("--local-cloud requires --dll and excludes --local-web")
    if not (args.local_web or args.local_cloud) and not (args.certificate and args.private_key):
        parser.error("A trusted certificate and private key are required")
    observed = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def respond(self):
            target = urlsplit(self.path)
            body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            valid = (not self.headers.get("Authorization") if args.local_web or args.local_cloud
                     else self.headers.get("Authorization") == "Bearer " + KEY)
            try:
                payload = json.loads(body) if body else None
                if target.path == "/api/usage" and self.command == "GET":
                    query = parse_qs(target.query)
                    valid &= query.get("range") == ["24h"] and query.get("scope") == ["self"]
                    data = {"range": "24h", "scope": "self", "granularity": "hour", "from": "2026-01-01T00:00:00Z",
                            "until": "2026-01-02T00:00:00Z", "totals": {"request_count": 0}, "buckets": []}
                elif target.path == "/api/balance" and self.command == "GET":
                    data = {"included": {"balance_usd": 1, "allowance_usd": 2,
                             "period": {"from": "2026-01-01T00:00:00Z", "until": "2026-02-01T00:00:00Z"}},
                            "purchased": {"balance_usd": 0}}
                elif target.path == ("/api/experimental/web_search" if args.local_web else "/api/web_search") and self.command == "POST":
                    valid &= (isinstance(payload, dict) and payload.get("query") == "public astronomy"
                              and isinstance(payload.get("max_results"), int) and 1 <= payload["max_results"] <= 10)
                    data = {"results": [{"title": "Fixture", "url": "https://example.com/", "content": "Fixture"}]}
                elif target.path == ("/api/experimental/web_fetch" if args.local_web else "/api/web_fetch") and self.command == "POST":
                    valid &= isinstance(payload, dict) and payload.get("url") == "https://example.com/"
                    data = {"title": "Fixture", "content": "Fixture", "links": []}
                else:
                    valid, data = False, {}
            except (ValueError, TypeError):
                valid, data = False, {}
            if valid:
                observed.append(target.path)
            response = json.dumps(data).encode()
            self.send_response(200 if valid else 400)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(response)))
            self.end_headers()
            self.wfile.write(response)

        do_GET = respond
        do_POST = respond

    context = None
    if not (args.local_web or args.local_cloud):
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(args.certificate, args.private_key)

    class Server(ThreadingHTTPServer):
        def get_request(self):
            sock, address = super().get_request()
            sock.settimeout(3)
            if context is None:
                return sock, address
            try:
                return context.wrap_socket(sock, server_side=True), address
            except OSError:
                sock.close()
                raise

    server = Server(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(ROOT / ".tools/msys64/ucrt64/bin"), str(ROOT / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    cases = [("OLL-008", ["usage", "show", "--ollama-usage-range", "24h", "--ollama-usage-scope", "self"], "/api/usage"),
             ("OLL-022", ["balance", "show"], "/api/balance"),
             ("OLL-009", ["web", "search", "--query", "public astronomy"], "/api/web_search"),
             ("OLL-023", ["web", "fetch", "--ollama-web-url", "https://example.com/"], "/api/web_fetch")]
    if args.local_web:
        cases = [(identifier, command, path.replace("/api/web_", "/api/experimental/web_"))
                 for identifier, command, path in cases if identifier in ("OLL-009", "OLL-023")]
    if args.local_cloud:
        cases = [("OLL-043" if identifier == "OLL-008" else "OLL-042", command, path)
                 for identifier, command, path in cases if identifier in ("OLL-008", "OLL-022")]
    results = []
    try:
        for index, (identifier, command, path) in enumerate(cases):
            before = len(observed)
            if args.dll:
                build = ROOT / "build-network"
                requests = {
                    "OLL-008": {"operation": "usage", "parameters": {"usage_range": "24h", "usage_scope": "self"}},
                    "OLL-022": {"operation": "balance"},
                    "OLL-043": {"operation": "usage", "parameters": {"usage_range": "24h", "usage_scope": "self"}},
                    "OLL-042": {"operation": "balance"},
                    "OLL-009": {"operation": "web-search", "parameters": {"query": "public astronomy"}},
                    "OLL-023": {"operation": "web-fetch", "parameters": {"url": "https://example.com/"}}
                }
                request = {"backend": "ollama", **requests[identifier]}
                definition = None
                if args.local_web or args.local_cloud:
                    definition = fixture_definition(*(LOCAL_WEB_CASES if args.local_web else LOCAL_CLOUD_CASES)[index])
                    request = definition["dll_request"]
                with tempfile.TemporaryDirectory(dir=ROOT / ".tools/live-backends") as directory:
                    request_file = pathlib.Path(directory) / "request.jsonl"
                    request_file.write_text(json.dumps(request) + "\n", encoding="utf-8")
                    command_line = [str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
                        str(build / "hermit_library.dll"), str(request_file), "1", "--host",
                        "http://localhost" if args.local_web or args.local_cloud else "https://localhost", "--port", str(server.server_port)]
                    if not (args.local_web or args.local_cloud):
                        env["HERMIT_FIXTURE_KEY"] = KEY
                        command_line += ["--key-env", "HERMIT_FIXTURE_KEY"]
                    result = subprocess.run(command_line, capture_output=True, timeout=30, env=env)
            else:
                result = subprocess.run([str(ROOT / "build-network/hermit.exe"), *command, "--backend", "ollama", "--api-key", KEY,
                    "--backend-host", "https://localhost", "--backend-port", str(server.server_port), "--config", ""],
                    capture_output=True, timeout=30, env=env)
            try:
                response = json.loads(result.stdout)
                expected = {"OLL-008": lambda r: r.get("range") == "24h" and r.get("scope") == "self"
                            and r.get("totals", {}).get("request_count") == 0,
                            "OLL-022": lambda r: r.get("purchased", {}).get("balance_usd") == 0,
                            "OLL-009": lambda r: r.get("results", [{}])[0].get("title") == "Fixture",
                            "OLL-023": lambda r: r.get("title") == "Fixture" and r.get("links") == []}
                expected.update({"OLL-043": expected["OLL-008"], "OLL-042": expected["OLL-022"]})
                valid = (result.returncode == 0 and isinstance(response, dict) and expected[identifier](response)
                         and observed[before:] == [path])
            except (ValueError, AttributeError, IndexError, TypeError):
                valid = False
            results.append({"id": identifier, "exit": result.returncode, "valid": valid,
                            **({"case_index": index, "case_sha256": case_fingerprint(definition)} if args.dll and definition else {}),
                            **({"check": "dll_ollama_local_cloud" if args.local_cloud else "dll_ollama_local_web" if args.local_web else "dll_ollama_hosted"} if args.dll else {})})
            print(identifier, "passed" if valid else "failed", flush=True)
        name = ("ollama-local-cloud-dll-fixture" if args.local_cloud else "ollama-local-web-dll-fixture" if args.local_web else
                "ollama-hosted-dll-fixture" if args.dll else "ollama-hosted-fixture")
        (ROOT / (".tools/live-backends/evidence/" + name + "-operations.json")).write_text(
            json.dumps({"backend": name, "results": results}, indent=2), encoding="utf-8")
        return 0 if all(r["valid"] for r in results) else 1
    finally:
        server.shutdown()
        server.server_close()
        thread.join()


if __name__ == "__main__":
    sys.exit(main())
