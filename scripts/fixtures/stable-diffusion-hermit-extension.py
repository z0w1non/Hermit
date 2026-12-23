"""Isolated A1111 extension route for live transport verification."""
from modules import script_callbacks
from fastapi import Request, Response
import gradio as gr


def register_routes(_demo, app):
    @app.post("/hermit-fixture/echo")
    async def echo(request: Request):
        return Response(await request.body(), media_type="application/json")


script_callbacks.on_app_started(register_routes)


def streaming_tab():
    def audio_chunks():
        yield b"RIFF" + b"hermit-stream-"
        yield b"audio"

    with gr.Blocks() as tab:
        output = gr.Audio(source="microphone", streaming=True)
        gr.Button("Stream").click(audio_chunks, inputs=[], outputs=output, api_name="hermit_stream")
    return [(tab, "Hermit fixture", "hermit-fixture")]


script_callbacks.on_ui_tabs(streaming_tab)
