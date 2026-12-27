"""Isolated node that waits for chat input without loading a model."""
from app import chat
from comfy_execution.utils import get_executing_context


class HermitChatWait:
    @classmethod
    def INPUT_TYPES(cls):
        return {"required": {"filename": ("STRING", {"default": "hermit"})}}

    RETURN_TYPES = ()
    FUNCTION = "wait"
    OUTPUT_NODE = True
    CATEGORY = "test"

    @classmethod
    def IS_CHANGED(cls, **kwargs):
        return float("nan")

    async def wait(self, filename):
        context = get_executing_context()
        text = await chat.wait_for_input(context.prompt_id, context.node_id, context.node_id, context.node_id, filename)
        return {"ui": {"text": [text]}, "result": ()}


NODE_CLASS_MAPPINGS = {"HermitChatWait": HermitChatWait}
