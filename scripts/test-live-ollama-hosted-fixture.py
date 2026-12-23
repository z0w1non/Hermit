"""Test hosted Ollama operations against a loopback HTTPS fixture."""
import json
import os
import pathlib
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit
import ssl

ROOT = pathlib.Path(__file__).resolve().parent.parent
KEY = "hermit-synthetic-fixture"


def main():
    observed = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def respond(self):
            target = urlsplit(self.path)
            body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            valid = self.headers.get("Authorization") == "Bearer " + KEY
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
                elif target.path == "/api/web_search" and self.command == "POST":
                    valid &= isinstance(payload, dict) and payload.get("query") == "public astronomy"
                    data = {"results": [{"title": "Fixture", "url": "https://example.com/", "content": "Fixture"}]}
                elif target.path == "/api/web_fetch" and self.command == "POST":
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

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(sys.argv[1], sys.argv[2])

    class Server(ThreadingHTTPServer):
        def get_request(self):
            sock, address = super().get_request()
            sock.settimeout(3)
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
    results = []
    try:
        for identifier, command, path in cases:
            before = len(observed)
            result = subprocess.run([str(ROOT / "build-network/hermit.exe"), *command, "--backend", "ollama", "--api-key", KEY,
                "--backend-host", "https://localhost", "--backend-port", str(server.server_port), "--config", ""],
                capture_output=True, timeout=30, env=env)
            try:
                valid = result.returncode == 0 and isinstance(json.loads(result.stdout), dict) and observed[before:] == [path]
            except ValueError:
                valid = False
            results.append({"id": identifier, "exit": result.returncode, "valid": valid})
            print(identifier, "passed" if valid else "failed", flush=True)
        (ROOT / ".tools/live-backends/evidence/ollama-hosted-fixture-operations.json").write_text(
            json.dumps({"backend": "ollama-hosted-fixture", "results": results}, indent=2), encoding="utf-8")
        return 0 if all(r["valid"] for r in results) else 1
    finally:
        server.shutdown()
        server.server_close()
        thread.join()


if __name__ == "__main__":
    sys.exit(main())
