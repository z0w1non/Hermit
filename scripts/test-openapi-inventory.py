"""Regression tests for OpenAPI inventory comparison."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("inventory", pathlib.Path(__file__).with_name("check-openapi-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


class InventoryTests(unittest.TestCase):
    def test_methods_and_backend_are_scoped(self):
        table = "| SB-001 | style-bert-vits2 | GET/POST `/voice` | x | x | x |\n" \
                "| SD-001 | stable-diffusion-webui | GET `/options` | x | x | x |"
        document = {"paths": {"/voice": {"get": {}, "post": {}, "parameters": []},
                              "/other": {"delete": {}}}}
        self.assertEqual(inventory.missing_routes(document, table, "style-bert-vits2"), [("delete", "/other")])
        self.assertEqual(inventory.missing_routes(document, table, "other"),
                         [("delete", "/other"), ("get", "/voice"), ("post", "/voice")])
        self.assertEqual(inventory.missing_routes({"paths": {"/sdapi/v1/options": {"get": {}}}},
                                                 table, "stable-diffusion-webui"), [])


if __name__ == "__main__":
    unittest.main()
