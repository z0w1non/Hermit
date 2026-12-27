"""Capture upstream vLLM-Omni SSE serialization with synthetic stage outputs."""
import argparse
import asyncio
from pathlib import Path
from types import SimpleNamespace


async def main():
    from PIL import Image
    from vllm_omni.entrypoints.openai.serving_chat import OmniOpenAIServingChat

    class StreamEncoder:
        _flatten_diffusion_images = staticmethod(OmniOpenAIServingChat._flatten_diffusion_images)

    async def stages():
        yield SimpleNamespace(final_output_type="text", stage_id=0, metrics=None,
                              outputs=[SimpleNamespace(text="caption", index=0)])
        yield SimpleNamespace(final_output_type="image", stage_id=1, metrics=None,
                              images=[Image.new("RGB", (1, 1), (0, 0, 255))])

    async def failed_stages():
        yield SimpleNamespace(final_output_type="text", stage_id=0, metrics=None,
                              outputs=[SimpleNamespace(text="caption", index=0)])
        raise RuntimeError("Synthetic stage failure")

    async def encode(outputs):
        return "".join([frame async for frame in OmniOpenAIServingChat._stream_diffusion_image_chunks(
            StreamEncoder(), outputs, model="fixture", output_format="png", output_compression=100,
            size="1x1", return_stage_metrics=False)])

    args = argparse.ArgumentParser()
    args.add_argument("output", type=Path)
    output = args.parse_args().output
    output.write_text(await encode(stages()), encoding="utf-8")
    output.with_suffix(".error.sse").write_text(await encode(failed_stages()), encoding="utf-8")


if __name__ == "__main__":
    asyncio.run(main())
