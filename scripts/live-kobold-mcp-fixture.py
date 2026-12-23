"""Read-only stdio MCP server for the isolated KoboldCpp live probe."""
import json
import sys

for line in sys.stdin:
    request = json.loads(line)
    if "id" not in request:
        continue
    method = request.get("method")
    if method == "initialize":
        result = {"protocolVersion": request.get("params", {}).get("protocolVersion", "2024-11-05"),
                  "capabilities": {"tools": {}}, "serverInfo": {"name": "hermit-probe", "version": "1"}}
    elif method == "tools/list":
        result = {"tools": [{"name": "probe", "description": "Return a fixed probe result",
                             "inputSchema": {"type": "object", "properties": {}}}]}
    elif method == "tools/call" and request.get("params", {}).get("name", "").endswith("probe"):
        result = {"content": [{"type": "text", "text": "hermit-probe"}]}
    else:
        print(json.dumps({"jsonrpc": "2.0", "id": request["id"],
                          "error": {"code": -32601, "message": "Method not found"}}), flush=True)
        continue
    print(json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}), flush=True)
