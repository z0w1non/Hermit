"""Local Gradio API fixture using the upstream Gradio server."""
import argparse
import pathlib
import os

os.environ["GRADIO_ANALYTICS_ENABLED"] = "False"
os.environ["HF_HUB_DISABLE_TELEMETRY"] = "1"
import gradio as gr

parser = argparse.ArgumentParser()
parser.add_argument("--port", type=int, required=True)
parser.add_argument("--fixture", type=pathlib.Path, required=True)
args = parser.parse_args()


def generate():
    return str(args.fixture.resolve())


def echo_file(file):
    return file


with gr.Blocks(analytics_enabled=False) as app:
    button = gr.Button("Return fixture")
    output = gr.File()
    button.click(generate, outputs=output, api_name="hermit_file")
    input_file = gr.File()
    gr.Button("Echo file").click(echo_file, inputs=input_file, outputs=output, api_name="hermit_echo")

app.launch(server_name="127.0.0.1", server_port=args.port, prevent_thread_lock=False,
           allowed_paths=[str(args.fixture.parent.resolve())], quiet=True)
