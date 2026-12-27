"""Regression tests for TextGen route extraction."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("textgen_inventory", pathlib.Path(__file__).with_name("check-textgen-source-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


class TextGenInventoryTests(unittest.TestCase):
    def test_scoped_routes(self):
        source = '''
@app.post("/v1/chat/completions", dependencies=auth)
def chat(): pass
@app.get("/v1/models/{model}")
def model(): pass
other.get("/ignored")
'''
        self.assertEqual(inventory.declared_routes(source),
                         {("post", "/v1/chat/completions"), ("get", "/v1/models/{model}")})

    def test_inventory_aliases(self):
        text = "| TG-001 | text-generation-webui | GET/POST `/v1/test` | x | x | x |"
        self.assertEqual(inventory.inventory.documented_routes(text, "text-generation-webui"),
                         {("get", "/v1/test"), ("post", "/v1/test")})


if __name__ == "__main__":
    unittest.main()
