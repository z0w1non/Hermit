"""Regression tests for ComfyUI source inventory extraction."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("comfy_inventory", pathlib.Path(__file__).with_name("check-comfy-source-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)
registry_spec = importlib.util.spec_from_file_location("comfy_registry", pathlib.Path(__file__).with_name("test-live-comfy-route-registry.py"))
registry = importlib.util.module_from_spec(registry_spec)
registry_spec.loader.exec_module(registry)


class ComfyInventoryTests(unittest.TestCase):
    def test_only_route_registrations_are_collected(self):
        source = '''
@routes.get("/a")
async def a(request): pass
@self.routes.patch("/b/{id}")
async def b(request): pass
value = data.get("/not-a-route")
'''
        self.assertEqual(inventory.declared_routes(source, "/internal"),
                         {("get", "/internal/a"), ("patch", "/internal/b/{id}")})

    def test_callable_registrations(self):
        self.assertEqual(inventory.declared_routes('routes.post("/chat/input")(handler)'), {("post", "/chat/input")})

    def test_runtime_aliases_and_unknown_routes(self):
        known = {("get", "/models/{name:.*}"), ("post", "/chat/input")}
        routes = {("GET", "/api/models/{name}"), ("HEAD", "/api/models/{name}"),
                  ("POST", "/api/chat/input"), ("GET", "/unlisted")}
        self.assertEqual(registry.unmatched_routes(routes, known), [("get", "/unlisted")])

    def test_inventory_scopes_backend_and_method(self):
        text = "| CU-001 | comfyui frontend | GET/HEAD `/a` | x | x | x |\n" \
               "| CU-002 | other | POST `/a` | x | x | x |"
        self.assertEqual(inventory.documented_comfy_routes(text), {("get", "/a"), ("head", "/a")})


if __name__ == "__main__":
    unittest.main()
