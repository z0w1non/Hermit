"""Run the installed vLLM FT HTTP router with an isolated engine fixture.

This verifies the real router and Hermit transport, not GPU recovery.
"""
import sys

import uvicorn
from fastapi import FastAPI
from vllm.entrypoints.serve.fault_tolerance.api_router import register_fault_tolerance_api_router
from vllm.v1.fault_tolerance.utils import FaultToleranceResult


class FixtureEngine:
    async def get_status(self):
        return {"schema_version": 1, "total_engines": 2,
                "engines": [{"id": 0, "status": "healthy"}, {"id": 1, "status": "healthy"}]}

    async def handle_fault(self, request):
        return FaultToleranceResult(request_id=request.request_id, success=True)


app = FastAPI()
app.state.engine_client = FixtureEngine()
register_fault_tolerance_api_router(app)
if __name__ == "__main__":
    uvicorn.run(app, host="127.0.0.1", port=int(sys.argv[1]), access_log=False)
