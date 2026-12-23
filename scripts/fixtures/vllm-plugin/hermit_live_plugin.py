"""Read-only endpoint plugin for the isolated vLLM live fixture."""


class LivePlugin:
    name = "hermit-live"
    required_tasks = None

    def attach_router(self, app):
        from fastapi import Request

        @app.get("/hermit-live-plugin")
        async def live_status():
            return {"fixture": True}

        @app.post("/hermit-live-plugin")
        async def live_echo(request: Request):
            return {"fixture": True, "query": request.query_params.get("probe"),
                    "header": request.headers.get("x-hermit-probe"), "body": await request.json()}

    async def init_state(self, engine_client, state, args):
        pass
