"""Isolated upstream fixture for testing Ollama's real local cloud proxy."""
import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def respond(self):
        path = urlsplit(self.path).path
        auth = self.headers.get("Authorization", "")
        if ":" not in auth:
            self.send_error(401)
            return
        if self.command == "DELETE" and path.startswith("/api/user/keys/"):
            data = b""
            self.send_response(204)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.command == "POST" and path == "/api/signout":
            data = b"null"
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        if self.command == "POST":
            try:
                body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))))
            except ValueError:
                self.send_error(400)
                return
            if path == "/api/web_search" and isinstance(body.get("query"), str):
                result = {"results": [{"title": "Fixture", "url": "https://example.com/", "content": "Fixture"}]}
            elif path == "/api/web_fetch" and body.get("url") == "https://example.com/":
                result = {"title": "Fixture", "content": "Fixture", "links": []}
            else:
                self.send_error(400)
                return
        elif path == "/api/balance":
            result = {"included": {"balance_usd": 1, "allowance_usd": 2,
                      "period": {"from": "2026-01-01T00:00:00Z", "until": "2026-02-01T00:00:00Z"}},
                      "purchased": {"balance_usd": 0}}
        elif path == "/api/usage":
            result = {"range": "24h", "scope": "self", "granularity": "hour",
                      "from": "2026-01-01T00:00:00Z", "until": "2026-01-02T00:00:00Z",
                      "totals": {"request_count": 0}, "buckets": []}
        else:
            self.send_error(404)
            return
        data = json.dumps(result).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    do_GET = respond
    do_POST = respond
    do_DELETE = respond


if __name__ == "__main__":
    ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
