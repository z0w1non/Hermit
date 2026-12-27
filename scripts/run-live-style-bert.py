"""Run the upstream FastAPI server on loopback for local verification."""
import runpy
import os
import subprocess
import sys
from pathlib import Path
import uvicorn

original_run = uvicorn.run


def run_on_loopback(*args, **kwargs):
    kwargs["host"] = "127.0.0.1"
    if os.environ.get("HERMIT_LIVE_STYLE_SYNTHESIS_CHECK") == "1":
        from fastapi import Request
        app = args[0]
        observed = {"matched": False}

        @app.middleware("http")
        async def observe_synthesis(request: Request, call_next):
            if request.url.path == "/voice" and request.method == "POST":
                query = request.query_params
                observed["matched"] = bool(query.get("assist_text")) and query.get("assist_text_weight") == "0.5"
            return await call_next(request)

        @app.get("/hermit-fixture/synthesis-check")
        async def synthesis_check():
            return observed
    if os.environ.get("HERMIT_LIVE_STYLE_EXTENSION") == "1":
        from fastapi import Request, WebSocket
        from fastapi.responses import StreamingResponse
        app = args[0]

        @app.post("/hermit-fixture/echo")
        async def echo(request: Request):
            return await request.json()

        @app.get("/hermit-fixture/stream")
        async def stream():
            return StreamingResponse(iter([b'data: {"probe":true}\n\n']), media_type="text/event-stream")

        @app.websocket("/hermit-fixture/ws")
        async def websocket(socket: WebSocket):
            await socket.accept()
            await socket.send_json(await socket.receive_json())
            await socket.close()
    return original_run(*args, **kwargs)


uvicorn.run = run_on_loopback
upstream = Path(sys.argv[1]).resolve()
original_popen = subprocess.Popen


def launch_worker(arguments, *args, **kwargs):
    if isinstance(arguments, list) and len(arguments) > 2 and arguments[1] == "-m" and "pyopenjtalk_worker" in arguments[2]:
        arguments = list(arguments)
        arguments[2] = "style_bert_vits2.nlp.japanese.pyopenjtalk_worker"
        kwargs["cwd"] = str(upstream)
    return original_popen(arguments, *args, **kwargs)


subprocess.Popen = launch_worker
editor_port = sys.argv[2] if len(sys.argv) > 2 else None
server = upstream / ("server_editor.py" if editor_port else "server_fastapi.py")
sys.argv = [str(server), "--device", "cpu", "--port", editor_port, "--skip_static_files"] if editor_port else [str(server), "--cpu"]
if editor_port:
    Path("static").mkdir(exist_ok=True)
sys.path.insert(0, str(upstream))
from style_bert_vits2.nlp.japanese.normalizer import normalize_text
from style_bert_vits2.nlp.japanese.g2p_utils import g2kata_tone

# The pinned upstream server references these names in its /g2p handler.
runpy.run_path(str(server), run_name="__main__",
               init_globals={"normalize_text": normalize_text, "g2kata_tone": g2kata_tone})
