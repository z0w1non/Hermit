"""Regression tests for Ollama route extraction and inventory matching."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("ollama_inventory", pathlib.Path(__file__).with_name("check-ollama-source-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


class OllamaInventoryTests(unittest.TestCase):
    def test_routes_are_scoped_and_normalized(self):
        source = '''func (s *Server) GenerateRoutes() {
            r.GET("/api/models/:name", handler)
            r.Any(proxy.CodexDesktopPathPrefix+"/*path", handler)
            return r, nil
        }
        r.POST("/unrelated", handler)'''
        self.assertEqual(inventory.declared_routes(source),
                         {("GET", "/api/models/{name}"), ("ANY", "/api/codex/{path}")})
        with self.assertRaises(ValueError):
            inventory.declared_routes("unrelated")

    def test_method_alias_and_backend_scope(self):
        text = "| OLL-044 | ollama | GET `/api/version` (HEAD method) | x | x | x |\n" \
               "| OLL-015 | ollama | ANY /api/codex/*path | x | x | x |\n" \
               "| OLL-020 | ollama native embeddings | POST `/api/embed` | x | x | x |\n" \
               "| KC-001 | koboldcpp | GET `/other` | x | x | x |"
        self.assertEqual(inventory.documented_routes(text),
                         {("GET", "/api/version"), ("HEAD", "/api/version"), ("POST", "/api/embed"),
                          ("ANY", "/api/codex/{path}")})


if __name__ == "__main__":
    unittest.main()
