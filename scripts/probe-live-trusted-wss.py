"""Check a trusted WSS connection through the installed Windows DLL consumer.

The supplied public endpoint must send an initial text frame after upgrade
and echo the following text frame.
No certificate stores are modified. Only a fixed, non-secret JSON is sent.
"""
import argparse
import json
import os
import pathlib
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", required=True, help="HTTPS origin without a path")
    parser.add_argument("--build", default="build-network")
    args = parser.parse_args()
    if not args.host.startswith("https://") or any(c in args.host[8:] for c in "/?#@"):
        parser.error("host must be an HTTPS origin")
    root = pathlib.Path(__file__).resolve().parent.parent
    build = (root / args.build).resolve()
    if not build.is_relative_to(root):
        parser.error("build must be inside the project")
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(root / ".tools/msys64/ucrt64/bin"),
                                  str(root / ".tools/msys64/usr/bin"), env.get("PATH", "")])
    with tempfile.TemporaryDirectory(dir=root / ".tools/live-backends") as directory:
        request = pathlib.Path(directory) / "request.jsonl"
        request.write_text(json.dumps({"backend": "vllm", "operation": "websocket",
            "path": "/", "messages": [{"text": '{"probe":"hermit-wss-probe"}'}], "receive_count": 2,
            "request_timeout": 20}) + "\n", encoding="utf-8")
        result = subprocess.run([str(build / "library-package-test/installed-consumer/hermit_execute_example.exe"),
            str(build / "hermit_library.dll"), str(request), "1", "--host", args.host,
            "--port", "443", "--stream", "--json-lines"], capture_output=True, timeout=40, env=env)
    try:
        frames = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
        valid = (result.returncode == 0 and len(frames) == 2 and isinstance(frames[0].get("text"), str)
                 and bool(frames[0]["text"]) and frames[1].get("text") == '{"probe":"hermit-wss-probe"}')
    except (ValueError, AttributeError, TypeError):
        valid = False
    print("Trusted WSS upgrade and text echo:", "passed" if valid else "failed")
    return 0 if valid else 1


if __name__ == "__main__":
    raise SystemExit(main())
