"""Regression tests for Style-Bert-VITS2 route extraction."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("style_inventory", pathlib.Path(__file__).with_name("check-style-bert-source-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


class StyleInventoryTests(unittest.TestCase):
    def test_editor_speaker_inference_mapping(self):
        source = """
def synthesis():
    model.infer(speaker_id=sid)
def multi_synthesis():
    model.infer()
"""
        self.assertEqual(inventory.editor_speaker_differences(source), [])
        changed = source.replace("model.infer()", "model.infer(speaker_id=sid)")
        self.assertIn(("/api/multi_synthesis", "speaker", "inference mapping"),
                      inventory.editor_speaker_differences(changed))

    def test_editor_response_models_detect_missing_and_changed_fields(self):
        source = "class MoraTone:\n    mora: str\n    tone: int\n"
        models = "class TTSModelInfo:\n    name: str\n    files: list[str]\n"
        words = "class UserDictWord:\n    surface: str\n"
        responses = {
            "/api/g2p": {"items": {"required": ["mora", "tone"], "properties": {
                "mora": {"type": "string"}, "tone": {"type": "integer"}}}},
            "/api/models_info": {"items": {"required": ["name", "files"], "properties": {
                "name": {"type": "string"}, "files": {"type": "array"}}}},
            "/api/user_dict": {"additionalProperties": {"required": ["surface"], "properties": {
                "surface": {"type": "string"}}}},
        }
        compare = lambda: inventory.editor_response_differences(source, models, words, responses)
        self.assertEqual(compare(), [])
        responses["/api/g2p"]["items"]["properties"]["tone"]["type"] = "string"
        responses["/api/models_info"]["items"]["required"].remove("files")
        del responses["/api/user_dict"]["additionalProperties"]["properties"]["surface"]
        self.assertIn(("/api/g2p", "tone", "type"), compare())
        self.assertIn(("/api/models_info", "files", "required"), compare())
        self.assertIn(("/api/user_dict", "surface", "field"), compare())

    def test_editor_schema_fields_and_nested_types(self):
        source = """
class TextRequest:
    text: str
class MoraTone:
    mora: str
    tone: int
class SynthesisRequest:
    text: str
    moraToneList: list[MoraTone]
class MultiSynthesisRequest:
    lines: list[SynthesisRequest]
class UserDictWordRequest:
    surface: str
"""
        synthesis = {"required": ["text", "moraToneList"], "properties": {
            "text": {"type": "string"}, "moraToneList": {"type": "array", "items": {
                "required": ["mora", "tone"], "properties": {"mora": {"type": "string"}, "tone": {"enum": [0, 1]}}}}}}
        schemas = {"/api/g2p": {"required": ["text"], "properties": {"text": {"type": "string"}}},
                   "/api/synthesis": synthesis,
                   "/api/multi_synthesis": {"required": ["lines"], "properties": {
                       "lines": {"type": "array", "items": synthesis}}},
                   "/api/user_dict_word": {"required": ["surface"], "properties": {"surface": {"type": "string"}}}}
        schemas["/api/normalize"] = schemas["/api/g2p"].copy()
        self.assertEqual(inventory.editor_schema_differences(source, schemas), [])
        schemas["/api/g2p"]["required"] = []
        schemas["/api/user_dict_word"]["properties"]["surface"]["type"] = "integer"
        self.assertIn(("/api/g2p", "text", "required"), inventory.editor_schema_differences(source, schemas))
        self.assertIn(("/api/user_dict_word", "surface", "type"), inventory.editor_schema_differences(source, schemas))
        schemas["/api/multi_synthesis"]["properties"]["lines"]["items"] = {}
        self.assertIn(("/api/multi_synthesis", "lines", "item schema"),
                      inventory.editor_schema_differences(source, schemas))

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
