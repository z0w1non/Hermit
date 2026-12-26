"""Regression tests for OpenAPI inventory comparison."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("inventory", pathlib.Path(__file__).with_name("check-openapi-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


class InventoryTests(unittest.TestCase):
    def test_systemone_nested_fields_and_types_require_review(self):
        document = {"components": {"schemas": {
            "StructuredDecisionRequest": {"properties": {"state": {}, "priority": {"type": "integer"}}},
            "QuestionSpec": {"properties": {"type": {"type": "string"}, "future": {"type": "boolean"}}}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "systemone"}, "body": {"properties": {
            "state": {}, "priority": {"type": "string"}, "questions": {"additionalProperties": {
                "properties": {"type": {"type": "string"}}}}}}}}]}
        self.assertEqual(inventory.missing_vllm_systemone_request_fields(document, contract),
                         [("systemone", "body.priority <type>"), ("systemone", "questions.future")])

    def test_decision_nested_fields_require_review(self):
        names = ("PredicateQuestion", "ChoiceQuestion", "ScoreQuestion", "DecisionInputMessage",
                 "DecisionInputText", "ChoiceOption", "ScoreLevel")
        document = {"components": {"schemas": {name: {"properties": {}} for name in names}}}
        document["components"]["schemas"]["ScoreLevel"]["properties"]["future"] = {}
        self.assertEqual(inventory.missing_vllm_decision_request_fields(document, {}),
                         [("decision", "questions.levels.future")])

    def test_nested_response_fields_require_review(self):
        document = {"components": {"schemas": {"ChatCompletionResponseChoice": {"properties": {"index": {}, "message": {}}},
            "ChatMessage": {"properties": {"role": {}, "future": {}}}, "CompletionResponseChoice": {"properties": {"text": {}}}}}}
        index = {"routes": [{"backend": "vllm", "operation": "chat", "response_schema": {"properties": {
            "choices": {"items": {"properties": {"index": {}, "message": {"properties": {"role": {}}}}}}}}},
            {"backend": "vllm", "operation": "generate", "response_schema": {"properties": {
                "choices": {"items": {"properties": {"text": {}}}}}}}]}
        self.assertEqual(inventory.missing_vllm_nested_response_fields(document, index), [("chat", "choices.message.future")])

    def test_sdk_type_comparison_detects_non_null_mismatch(self):
        document = {"components": {"schemas": {"ResponsesRequest": {"properties": {
            "stream": {"anyOf": [{"type": "boolean"}, {"type": "null"}]}, "temperature": {"type": "number"}}}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "responses"}, "body": {"properties": {
            "stream": {"type": "boolean"}, "temperature": {"type": "string"}}}}}]}
        self.assertEqual(inventory.mismatched_sdk_types(document, contract, "vllm"), [("responses", "temperature", ["number"])])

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

    def test_query_and_escaped_table_separator(self):
        table = "| VLLM-021 | vllm | POST `/pause?mode=abort\\|wait` | x | x | x |"
        document = {"paths": {"/pause": {"post": {}}, "/other": {"get": {}}}}
        self.assertEqual(inventory.missing_routes(document, table, "vllm"), [("get", "/other")])

    def test_new_query_fields_require_review(self):
        document = {"paths": {"/pause": {"post": {"parameters": [
            {"in": "query", "name": "mode"}, {"in": "query", "name": "future_option"},
            {"in": "header", "name": "Authorization"}]}}}}
        self.assertEqual(inventory.unreviewed_queries(document, "vllm"), [("post", "/pause", "future_option")])

    def test_new_sdk_body_fields_require_review(self):
        document = {"components": {"schemas": {
            "ResponsesRequest": {"properties": {"model": {}, "input": {}, "future": {}}},
            "CompletionRequest": {"properties": {"model": {}, "prompt": {}}},
            "ChatCompletionRequest": {"properties": {"model": {}, "messages": {}}},
            "DecisionRequest": {"properties": {"model": {}, "input": {}, "questions": {}}},
            "StructuredDecisionRequest": {"properties": {"model": {}, "state": {}, "questions": {}}},
            "TokenizeChatRequest": {"properties": {"model": {}, "messages": {}, "return_token_strs": {}}}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": op}, "body": {"properties": fields}}}
                              for op, fields in [("responses", {}), ("tokenize", {"messages": {}, "return_token_strs": {}}),
                                                 ("generate", {}), ("chat", {"messages": {}}),
                                                 ("decision", {"model": {}, "input": {}, "questions": {}}),
                                                 ("systemone", {"model": {}, "state": {}, "questions": {}})]]}
        common = {"$defs": {"request": {"properties": {"model": {}, "prompt": {}}}}}
        self.assertEqual(inventory.missing_sdk_fields(document, contract, common), [("responses", "future")])

    def test_new_sdk_response_fields_require_review(self):
        document = {"components": {"schemas": {
            "ChatCompletionResponse": {"properties": {"model": {}, "future": {}}},
            "CompletionResponse": {"properties": {"model": {}}},
            "DecisionResponse": {"properties": {"model": {}}}}}}
        index = {"routes": [{"backend": "vllm", "operation": op, "response_schema": {"properties": {"model": {}}}}
                            for op in ("chat", "generate", "decision")]}
        self.assertEqual(inventory.missing_sdk_response_fields(document, index), [("chat", "future")])


if __name__ == "__main__":
    unittest.main()
