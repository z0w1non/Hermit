"""Regression tests for Style-Bert-VITS2 route extraction."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("style_inventory", pathlib.Path(__file__).with_name("check-style-bert-source-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


class StyleInventoryTests(unittest.TestCase):
    def test_methods_prefix_and_receiver(self):
        source = '''
@app.api_route("/voice", methods=["GET", "POST"])
def voice(): pass
@router.put("/word/{uuid}")
def word(): pass
other.get("/ignored")
'''
        self.assertEqual(inventory.declared_routes(source, "app"), {("get", "/voice"), ("post", "/voice")})
        self.assertEqual(inventory.declared_routes(source, "router", "/api"), {("put", "/api/word/{uuid}")})

    def test_inventory_backend_and_escaped_cells(self):
        text = r"| SB-001 | style-bert-vits2 | GET/POST `/voice` | a\|b | x | x |" + "\n" \
               "| SB-002 | Style-Bert-VITS2 Editor | PUT `/api/word/{uuid}` | x | x | x |\n" \
               "| SB-003 | other | POST `/ignored` | x | x | x |"
        self.assertEqual(inventory.documented_routes(text),
                         {("get", "/voice"), ("post", "/voice"), ("put", "/api/word/{uuid}")})

    def test_router_prefix_is_read_from_source(self):
        self.assertEqual(inventory.router_prefix('app.include_router(router, prefix="/api")', "router"), "/api")
        with self.assertRaises(ValueError):
            inventory.router_prefix("app.include_router(router, prefix=config.prefix)", "router")
        with self.assertRaises(ValueError):
            inventory.router_prefix("app.include_router(other)", "router")
        self.assertEqual(inventory.declared_routes('@app.api_route("/default")\ndef f(): pass', "app"),
                         {("get", "/default")})


if __name__ == "__main__":
    unittest.main()
