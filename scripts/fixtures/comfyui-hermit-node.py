"""Isolated ComfyUI custom-route fixture for live transport verification."""
from aiohttp import web
from server import PromptServer

NODE_CLASS_MAPPINGS = {}


@PromptServer.instance.routes.post("/hermit-fixture/echo")
async def echo(request):
    return web.Response(body=await request.read(), content_type="application/octet-stream")


@PromptServer.instance.routes.get("/hermit-fixture/ws")
async def websocket(request):
    socket = web.WebSocketResponse()
    await socket.prepare(request)
    async for message in socket:
        if message.type == web.WSMsgType.TEXT:
            await socket.send_str(message.data)
        elif message.type == web.WSMsgType.BINARY:
            await socket.send_bytes(message.data)
    return socket
