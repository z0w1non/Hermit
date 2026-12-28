"""Regression tests for OpenAPI inventory comparison."""
import importlib.util
import pathlib
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("inventory", pathlib.Path(__file__).with_name("check-openapi-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


class InventoryTests(unittest.TestCase):
    def test_mapped_input_types_are_checked_after_binding(self):
        document = {"components": {"schemas": {
            "StableDiffusionProcessingTxt2Img": {"properties": {"prompt": {"type": "string"}}},
            "StableDiffusionProcessingImg2Img": {"properties": {"init_images": {"type": "array"},
                "mask": {"type": "string"}}}}}}
        route = {"properties": {"operation": {"const": "sd-generate"},
            "body": {"properties": {}}, "parameters": {"properties": {
                "image": {"type": "string"}, "mask": {"type": "string"}}}}}
        contract = {"oneOf": [route]}
        common = {"$defs": {"request": {"properties": {"prompt": {"type": "string"}}}}}
        check = lambda: inventory.missing_sdk_fields(document, contract, common, "stable-diffusion-webui")
        self.assertEqual(check(), [])
        common["$defs"]["request"]["properties"]["prompt"] = {"type": "boolean"}
        self.assertEqual(check(), [("sd-generate", "prompt <type>")])
        route["properties"]["parameters"]["properties"]["image"] = {"type": "boolean"}
        self.assertIn(("sd-generate-img2img", "init_images <media binding>"), check())

    def test_sdk_type_audit_rejects_missing_upstream_or_local_routes(self):
        missing = inventory.mismatched_sdk_types({"components": {"schemas": {}}}, {"oneOf": []}, "vllm", require_all=True)
        self.assertIn(("chat", "<missing schema or route>", ["missing"]), missing)
        document = {"components": {"schemas": {"ChatCompletionRequest": {"properties": {"temperature": {"type": "number"}}}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "chat"}, "body": {"type": "object"}}}]}
        self.assertIn(("chat", "<missing schema or route>", ["missing"]),
                      inventory.mismatched_sdk_types(document, contract, "vllm", require_all=True))

    def test_dictionary_values_follow_upstream_schema(self):
        document = {"components": {"schemas": {"Value": {"type": "object", "required": ["count"],
            "properties": {"count": {"type": "integer"}}}}}}
        upstream = {"type": "object", "additionalProperties": {"$ref": "#/components/schemas/Value"}}
        sdk = {"type": "object", "additionalProperties": {"type": "object", "required": [],
            "properties": {"count": {"type": "string"}}}}
        compare = lambda: inventory.nested_field_mismatches(upstream, sdk, document, "scores")
        self.assertEqual(compare(), [("scores{}.count", "required"), ("scores{}.count", "type")])
        sdk["additionalProperties"] = False
        self.assertEqual(compare(), [("scores{}", "additionalProperties")])
        sdk["additionalProperties"] = True
        self.assertEqual(compare(), [])

    def test_dictionary_response_values_preserve_null(self):
        upstream = {"type": "object", "additionalProperties": {"anyOf": [
            {"type": "string"}, {"type": "null"}]}}
        sdk = {"type": "object", "additionalProperties": {"type": "string"}}
        self.assertEqual(inventory.missing_response_nulls(upstream, sdk, {}, "labels"), [("labels{}", "null")])
        sdk["additionalProperties"] = {"type": ["string", "null"]}
        self.assertEqual(inventory.missing_response_nulls(upstream, sdk, {}, "labels"), [])

    def test_required_fields_include_new_upstream_fields_and_reviewed_aliases(self):
        document = {"components": {"schemas": {
            "ResponsesRequest": {"required": ["input", "model"]},
            "ChatCompletionRequest": {"required": ["messages", "new_field"]},
            "TokenizeChatRequest": {"required": ["messages"]},
            "AnthropicMessagesRequest": {"required": ["model"]},
            "AnthropicCountTokensRequest": {"required": []}}}}
        def route(operation, body):
            return {"properties": {"operation": {"const": operation}, "body": body}}
        fields = {"properties": {"input": {}, "model": {}, "messages": {}}}
        contract = {"oneOf": [route(op, fields) for op in
                             ["responses", "chat", "tokenize", "messages", "count-message-tokens"]]}
        fields["required"] = []
        common = {"$defs": {"request": {"properties": {"model": {}, "prompt": {}}}}}
        self.assertEqual(inventory.missing_sdk_required_fields(document, contract, "vllm", common),
                         [("chat", "new_field <required>"), ("messages", "model <required>")])
        document["components"]["schemas"]["ResponsesRequest"]["required"].append("new_field")
        self.assertIn(("responses", "new_field <required>"),
                      inventory.missing_sdk_required_fields(document, contract, "vllm", common))

    def test_style_voice_query_contract_checks_types_and_new_fields(self):
        params = [{"in": "query", "name": "text", "schema": {"type": "string", "minLength": 1}},
                  {"in": "query", "name": "noise", "schema": {"type": "number"}},
                  {"in": "query", "name": "language", "schema": {"$ref": "#/components/schemas/Languages"}}]
        document = {"paths": {"/voice": {"get": {"parameters": params}, "post": {"parameters": params}}},
                    "components": {"schemas": {"Languages": {"type": "string", "enum": ["JP", "EN"]}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "synthesize"},
                    "prompt": {"type": "string"}, "parameters": {"properties": {
                        "language": {"enum": ["", "JP", "EN"]}}}}}]}
        common = {"$defs": {"parameters": {"properties": {"noise": {"type": "number"}}}}}
        params[0]["required"] = True
        with patch.object(inventory, "STYLE_VOICE_PARAMETERS", {"noise", "language"}):
            self.assertEqual(inventory.style_voice_query_fields(document, contract, common), [])
            common["$defs"]["parameters"]["properties"]["noise"]["type"] = "string"
            params.append({"in": "query", "name": "future", "schema": {"type": "string"}})
            self.assertEqual(inventory.style_voice_query_fields(document, contract, common),
                             [("get.noise", "type"), ("get.future", "unreviewed"),
                              ("post.noise", "type"), ("post.future", "unreviewed")])
            params.pop(1)
            self.assertIn(("get.noise", "removed upstream"), inventory.style_voice_query_fields(document, contract, common))
    def test_vllm_messages_cache_salt_uses_reviewed_bound(self):
        document = {"components": {"schemas": {"AnthropicMessagesRequest": {"properties": {
            "cache_salt": {"type": "string", "maxLength": 1024}}}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "messages"}, "body": {"properties": {
            "cache_salt": {"type": "string", "maxLength": 128}}}}}]}
        self.assertIn(("vllm", "messages", "cache_salt", "maxLength"), inventory.REVIEWED_REQUEST_BOUNDS)
        self.assertEqual(inventory.mismatched_sdk_types(document, contract, "vllm"), [])
        contract["oneOf"][0]["properties"]["body"]["properties"]["cache_salt"]["type"] = "integer"
        self.assertIn(("messages", "cache_salt", ["string"]),
                      inventory.mismatched_sdk_types(document, contract, "vllm"))

    def test_textgen_management_load_fields(self):
        document = {"components": {"schemas": {
            "LoadModelRequest": {"type": "object", "required": ["model_name"], "properties": {
                "model_name": {"type": "string"}, "args": {"type": "object"}}},
            "LoadLorasRequest": {"type": "object", "required": ["lora_names"], "properties": {
                "lora_names": {"type": "array", "items": {"type": "string"}}}}}}}
        def route(operation, fields):
            return {"properties": {"operation": {"const": operation}}, "allOf": [{
                "if": {"properties": {"action": {"const": "load"}}}, "then": {"properties": {
                    "body": {"required": list(fields), "properties": fields}}}}]}
        model = route("model", {"model_name": {"type": "string"}, "args": {"type": "object"}})
        lora = route("lora", {"lora_names": {"type": "array", "items": {"type": "string"}}})
        contract = {"oneOf": [model, lora]}
        self.assertEqual(inventory.missing_textgen_management_fields(document, contract), [])
        del model["allOf"][0]["then"]["properties"]["body"]["properties"]["args"]
        lora["allOf"][0]["then"]["properties"]["body"]["properties"]["lora_names"]["items"] = {"type": "integer"}
        self.assertTrue(inventory.missing_textgen_management_fields(document, contract))

    def test_textgen_embedding_item_uses_list_envelope(self):
        schema = {"type": "object", "required": ["index", "embedding"], "properties": {
            "index": {"type": "integer"}, "embedding": {"type": "array", "items": {"type": "number"}}}}
        item = {"type": "object", "required": ["index", "embedding"], "properties": {
            "index": {"type": "integer"}, "embedding": {"anyOf": [
                {"type": "array", "items": {"type": "number"}}, {"type": "string"}]}}}
        document = {"components": {"schemas": {"EmbeddingsResponse": schema}}}
        index = {"routes": [{"backend": "text-generation-webui", "operation": "embeddings",
                             "response_schema": {"properties": {"data": {"items": item}}}}]}
        self.assertEqual(inventory.missing_textgen_embedding_item_fields(document, index), [])
        item["properties"]["embedding"] = {"type": "array", "items": {"type": "string"}}
        self.assertIn(("embeddings", "data[].embedding[] <type>"),
                      inventory.missing_textgen_embedding_item_fields(document, index))
        item["required"].remove("index")
        self.assertIn(("embeddings", "data[].index <required>"),
                      inventory.missing_textgen_embedding_item_fields(document, index))

    def test_textgen_logits_wrapped_response_is_checked(self):
        document = {"components": {"schemas": {"LogitsResponse": {"required": ["logits"], "properties": {
            "logits": {"type": "object", "additionalProperties": {"type": "number"}}}}}}}
        index = {"routes": [{"backend": "text-generation-webui", "operation": "logits", "response_schema": {
            "anyOf": [{"type": "object", "additionalProperties": {"type": "number"}}, {"type": "object",
                "properties": {"logits": {"type": "object", "additionalProperties": {"type": "number"}}},
                "required": []}]}}]}
        self.assertEqual(inventory.missing_sdk_response_fields(document, index, "text-generation-webui"),
                         [("chat", "<missing schema or route>"), ("generate", "<missing schema or route>"),
                          ("chat-prompt", "<missing schema or route>"), ("detokenize", "<missing schema or route>"),
                          ("tokenize", "<missing schema or route>"), ("model-info", "<missing schema or route>"),
                          ("models", "<missing schema or route>"), ("loras", "<missing schema or route>"),
                          ("logits", "logits <required>"),
                          ("tg-image", "<missing schema or route>")])

    def test_vllm_choice_nested_response_fields(self):
        document = {"components": {"schemas": {
            "ChatCompletionResponseChoice": {"properties": {"message": {"type": "object", "properties": {
                "details": {"type": "array", "items": {"type": "object", "properties": {"count": {"type": "integer"}}}}}}}},
            "ChatMessage": {"properties": {}}, "CompletionResponseChoice": {"properties": {}}}}}
        message = {"type": "object", "properties": {"details": {"type": "array", "items": {
            "type": "object", "properties": {"count": {"type": "string"}}}}}}
        index = {"routes": [{"backend": "vllm", "operation": "chat", "response_schema": {"properties": {
            "choices": {"items": {"properties": {"message": message}}}}}}]}
        self.assertIn(("chat", "choices.message.details[].count <type>"),
                      inventory.missing_vllm_nested_response_fields(document, index))

    def test_union_required_fields_are_shared_across_variants(self):
        upstream = {"anyOf": [
            {"type": "object", "required": ["role", "content"], "properties": {"role": {}, "content": {}}},
            {"type": "object", "required": ["role", "tool_call_id"], "properties": {"role": {}, "tool_call_id": {}}}]}
        sdk = {"type": "object", "required": ["role"], "properties": {"role": {}, "content": {}, "tool_call_id": {}}}
        self.assertEqual(inventory.nested_field_mismatches(upstream, sdk, {}), [])
        sdk["required"] = []
        self.assertEqual(inventory.nested_field_mismatches(upstream, sdk, {}), [("role", "required")])

    def test_nullable_sdk_object_checks_nested_fields(self):
        upstream = {"type": "object", "properties": {"count": {"type": "integer"}}}
        sdk = {"anyOf": [{"type": "null"}, {"type": "object", "properties": {"count": {"type": "string"}}}]}
        self.assertEqual(inventory.nested_field_mismatches(upstream, sdk, {}), [("count", "type")])

    def test_nested_fields_resolve_references_and_respect_closed_objects(self):
        document = {"components": {"schemas": {"Message": {"type": "object", "properties": {
            "role": {"type": "string"}, "count": {"type": "integer"}}}}}}
        upstream = {"type": "array", "items": {"$ref": "#/components/schemas/Message"}}
        sdk = {"type": "array", "items": {"type": "object", "properties": {"role": {"type": "integer"}},
                                         "additionalProperties": False}}
        self.assertEqual(inventory.nested_field_mismatches(upstream, sdk, document, "messages"),
                         [("messages[].count", "missing"), ("messages[].role", "type")])
        sdk["items"].pop("additionalProperties")
        self.assertEqual(inventory.nested_field_mismatches(upstream, sdk, document, "messages"),
                         [("messages[].role", "type")])
        self.assertEqual(inventory.nested_field_mismatches({"$ref": "#/missing"}, sdk, document),
                         [("", "unresolved reference")])

    def test_json_type_subset_and_constants(self):
        self.assertEqual(inventory.missing_non_null_types({"integer", "null"}, {"number"}), set())
        self.assertEqual(inventory.missing_non_null_types({"number"}, {"integer"}), {"number"})
        self.assertEqual(inventory.primitive_types({"const": []}), {"array"})
        self.assertEqual(inventory.primitive_types({"enum": [{}, True]}), {"object", "boolean"})
        self.assertEqual(inventory.primitive_types({"type": ["string", "null"]}), {"string", "null"})

    def test_enum_coverage_preserves_json_types(self):
        self.assertEqual(inventory.missing_enum_values({"enum": [True, 1, "x", None]}, {"enum": [1, "x"]}), [True])
        self.assertEqual(inventory.missing_enum_values({"enum": ["a"]}, {}), [])
        self.assertEqual(inventory.missing_enum_values({"enum": ["a", "b"]}, {"const": "a"}), ["b"])

    def test_numeric_bounds_compare_inclusive_and_exclusive_endpoints(self):
        compare = inventory.narrower_bounds
        self.assertEqual(compare({"minimum": 1}, {"exclusiveMinimum": 1}), ["exclusiveMinimum"])
        self.assertEqual(compare({"maximum": 5}, {"exclusiveMaximum": 5}), ["exclusiveMaximum"])
        self.assertEqual(compare({"exclusiveMinimum": 1}, {"minimum": 1}), [])
        self.assertEqual(compare({"exclusiveMaximum": 5}, {"maximum": 5}), [])
        self.assertEqual(compare({"minimum": 1, "exclusiveMinimum": 2}, {"minimum": 2}), [])
        self.assertEqual(compare({"maximum": 5, "exclusiveMaximum": 4}, {"maximum": 3}), ["maximum"])

    def test_explicit_bounds_and_nullable_branches(self):
        upstream = {"anyOf": [{"type": "string", "minLength": 1, "maxLength": 100}, {"type": "null"}]}
        sdk = {"anyOf": [{"type": "string", "minLength": 2, "maxLength": 50}, {"type": "null"}]}
        self.assertEqual(inventory.narrower_bounds(upstream, sdk), ["minLength", "maxLength"])
        self.assertEqual(inventory.nested_field_mismatches(upstream, sdk, {}, "text"),
                         [("text", "minLength"), ("text", "maxLength")])
        self.assertEqual(inventory.narrower_bounds({"minimum": 0}, {"minimum": 0}), [])

    def test_union_numeric_type_coverage(self):
        upstream = {"anyOf": [{"type": "integer"}, {"type": "null"}]}
        sdk = {"anyOf": [{"type": "number"}, {"type": "null"}]}
        self.assertEqual(inventory.nested_field_mismatches(upstream, sdk, {}, "value"), [])
        self.assertEqual(inventory.nested_field_mismatches(sdk, upstream, {}, "value"), [("value", "type")])

    def test_local_reference_types_and_cycles(self):
        document = {"components": {"schemas": {"A/B": {"type": "object"},
            "Cycle": {"$ref": "#/components/schemas/Cycle"}}}}
        self.assertEqual(inventory.primitive_types({"anyOf": [{"$ref": "#/components/schemas/A~1B"},
                                                               {"type": "null"}]}, document), {"object", "null"})
        self.assertIsNone(inventory.primitive_types({"$ref": "#/components/schemas/Cycle"}, document))
        self.assertIsNone(inventory.primitive_types({"$ref": "#/missing"}, document))

    def test_sd_catalog_items_require_fields_and_types(self):
        catalogs = ("samplers", "schedulers", "upscalers", "latent-upscale-modes", "sd-models",
                    "sd-vae", "hypernetworks", "face-restorers", "realesrgan-models",
                    "prompt-styles", "script-info", "extensions")
        response = {"content": {"application/json": {"schema": {
            "type": "array", "items": {"$ref": "#/components/schemas/Item"}}}}}
        document = {"components": {"schemas": {"Item": {"properties": {
            "name": {"type": "string"}, "count": {"type": "integer"}}}}},
            "paths": {"/sdapi/v1/" + name: {"get": {"responses": {"200": response}}} for name in catalogs}}
        index = {"routes": [{"backend": "stable-diffusion-webui", "operation": "stable-diffusion-api",
            "action_response_schemas": {name: {"items": {"properties": {
                "name": {"type": "string"}, "count": {"type": "integer"}}}} for name in (
                    "samplers", "schedulers", "upscalers", "latent-upscale-modes",
                    "stable-diffusion-webui-models", "stable-diffusion-webui-vae", "hypernetworks",
                    "face-restorers", "realesrgan-models", "prompt-styles", "script-info", "extensions")}}]}
        self.assertEqual(inventory.missing_sd_catalog_fields(document, index), [])
        fields = index["routes"][0]["action_response_schemas"]["samplers"]["items"]["properties"]
        del fields["name"]
        fields["count"] = {"type": "string"}
        self.assertEqual(inventory.missing_sd_catalog_fields(document, index),
                         [("samplers", "items.count <type>"), ("samplers", "items.name")])
        del document["paths"]["/sdapi/v1/samplers"]
        self.assertEqual(inventory.missing_sd_catalog_fields(document, index), [("samplers", "<missing catalog schema>")])

    def test_catalog_nested_fields_and_required_are_checked(self):
        document = {"components": {"schemas": {"Item": {"required": ["name"], "properties": {
            "name": {"type": "string"}, "details": {"type": "array", "items": {"type": "object",
            "properties": {"count": {"type": "integer"}}}}}}}}, "paths": {}}
        response = {"content": {"application/json": {"schema": {"type": "array", "items": {
            "$ref": "#/components/schemas/Item"}}}}}
        for endpoint in ("samplers", "schedulers", "upscalers", "latent-upscale-modes", "sd-models", "sd-vae",
                         "hypernetworks", "face-restorers", "realesrgan-models", "prompt-styles", "script-info", "extensions"):
            document["paths"]["/sdapi/v1/" + endpoint] = {"get": {"responses": {"200": response}}}
        actions = ("samplers", "schedulers", "upscalers", "latent-upscale-modes", "stable-diffusion-webui-models",
                   "stable-diffusion-webui-vae", "hypernetworks", "face-restorers", "realesrgan-models",
                   "prompt-styles", "script-info", "extensions")
        item = {"type": "object", "properties": {"name": {"type": "string"}, "details": {"type": "array",
                "items": {"type": "object", "properties": {"count": {"type": "string"}}}}}}
        index = {"routes": [{"backend": "stable-diffusion-webui", "operation": "stable-diffusion-api",
                             "action_response_schemas": {action: {"items": item} for action in actions}}]}
        self.assertIn(("samplers", "items.name <required>"), inventory.missing_sd_catalog_fields(document, index))
        self.assertIn(("samplers", "items.details[].count <type>"), inventory.missing_sd_catalog_fields(document, index))

    def test_systemone_nested_fields_and_types_require_review(self):
        document = {"components": {"schemas": {
            "StructuredDecisionRequest": {"properties": {"state": {}, "priority": {"type": "integer"}}},
            "QuestionSpec": {"properties": {"type": {"type": "string"}, "future": {"type": "boolean"}}}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "systemone"}, "body": {"properties": {
            "state": {}, "priority": {"type": "string"}, "questions": {"additionalProperties": {
                "properties": {"type": {"type": "string"}}}}}}}}]}
        self.assertEqual(inventory.missing_vllm_systemone_request_fields(document, contract),
                         [("systemone", "body.priority <type>"), ("systemone", "questions.future")])

    def test_systemone_required_fields_require_review(self):
        document = {"components": {"schemas": {
            "StructuredDecisionRequest": {"properties": {"questions": {}}, "required": ["questions"]},
            "QuestionSpec": {"properties": {"type": {}}, "required": ["type"]}}}}
        question = {"additionalProperties": {"properties": {"type": {}}}}
        body = {"properties": {"questions": question}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "systemone"}, "body": body}}]}
        self.assertEqual(inventory.missing_vllm_systemone_request_fields(document, contract),
                         [("systemone", "body.questions <required>"), ("systemone", "questions.type <required>")])

    def test_decision_nested_fields_require_review(self):
        names = ("PredicateQuestion", "ChoiceQuestion", "ScoreQuestion", "DecisionInputMessage",
                 "DecisionInputText", "ChoiceOption", "ScoreLevel")
        document = {"components": {"schemas": {name: {"properties": {}} for name in names}}}
        document["components"]["schemas"]["ScoreLevel"]["properties"]["future"] = {}
        self.assertEqual(inventory.missing_vllm_decision_request_fields(document, {}),
                         [("decision", "questions.levels.future")])

    def test_decision_nested_types_require_review(self):
        names = ("PredicateQuestion", "ChoiceQuestion", "ScoreQuestion", "DecisionInputMessage",
                 "DecisionInputText", "ChoiceOption", "ScoreLevel")
        document = {"components": {"schemas": {name: {"properties": {}} for name in names}}}
        document["components"]["schemas"]["DecisionInputMessage"]["properties"] = {
            "role": {"type": "string"}, "future": {"type": "boolean"}}
        contract = {"oneOf": [{"properties": {"operation": {"const": "decision"}, "body": {"properties": {
            "input": {"anyOf": [{"type": "array", "items": {"properties": {"role": {"type": "integer"}}}}]}}}}}]}
        self.assertEqual(inventory.missing_vllm_decision_request_fields(document, contract),
                         [("decision", "input.future"), ("decision", "input.role <type>")])

    def test_decision_required_fields_follow_discriminator_branches(self):
        names = ("PredicateQuestion", "ChoiceQuestion", "ScoreQuestion", "DecisionInputMessage",
                 "DecisionInputText", "ChoiceOption", "ScoreLevel")
        document = {"components": {"schemas": {name: {"properties": {}} for name in names}}}
        document["components"]["schemas"]["ChoiceQuestion"] = {
            "properties": {"type": {}, "choices": {}}, "required": ["type", "choices"]}
        question = {"properties": {"type": {}, "choices": {}}, "required": ["type"], "allOf": [
            {"if": {"properties": {"type": {"const": "choice"}}}, "then": {"required": ["choices"]}}]}
        contract = {"oneOf": [{"properties": {"operation": {"const": "decision"}, "body": {
            "properties": {"questions": {"items": question}}}}}]}
        self.assertEqual(inventory.missing_vllm_decision_request_fields(document, contract), [])
        question["allOf"][0]["then"]["required"] = []
        self.assertEqual(inventory.missing_vllm_decision_request_fields(document, contract),
                         [("decision", "questions.choices <required>")])

    def test_nested_response_fields_require_review(self):
        document = {"components": {"schemas": {"ChatCompletionResponseChoice": {"properties": {"index": {}, "message": {}}},
            "ChatMessage": {"properties": {"role": {}, "future": {}}}, "CompletionResponseChoice": {"properties": {"text": {}}}}}}
        index = {"routes": [{"backend": "vllm", "operation": "chat", "response_schema": {"properties": {
            "choices": {"items": {"properties": {"index": {}, "message": {"properties": {"role": {}}}}}}}}},
            {"backend": "vllm", "operation": "generate", "response_schema": {"properties": {
                "choices": {"items": {"properties": {"text": {}}}}}}}]}
        self.assertEqual(inventory.missing_vllm_nested_response_fields(document, index), [("chat", "choices.message.future")])

    def test_nested_response_required_and_types_require_review(self):
        document = {"components": {"schemas": {
            "CompletionResponseChoice": {"properties": {"index": {"type": "integer"}, "text": {"type": "string"}},
                                         "required": ["index", "text"]}}}}
        index = {"routes": [{"backend": "vllm", "operation": "generate", "response_schema": {"properties": {
            "choices": {"items": {"properties": {"index": {"type": "string"}, "text": {"type": "string"}},
                                  "required": ["text"]}}}}}]}
        self.assertEqual(inventory.missing_vllm_nested_response_fields(document, index),
                         [("generate", "choices.index <required>"), ("generate", "choices.index <type>")])

    def test_token_generation_parse_context_requires_review(self):
        document = {"components": {"schemas": {"ParseContext": {
            "type": "object", "properties": {"include_reasoning": {"type": "boolean"}, "future": {"type": "integer"}}}}}}
        context = {"anyOf": [{"type": "object", "properties": {"include_reasoning": {"type": "string"}}},
                             {"type": "null"}]}
        contract = {"oneOf": [{"properties": {"operation": {"const": "token-generation"},
            "body": {"properties": {"parse_context": context}}}}]}
        self.assertEqual(inventory.missing_vllm_parse_context_fields(document, contract),
                         [("token-generation", "parse_context.include_reasoning <type>")])
        context["anyOf"][0]["additionalProperties"] = False
        self.assertIn(("token-generation", "parse_context.future <missing>"),
                      inventory.missing_vllm_parse_context_fields(document, contract))

    def test_token_generation_choice_fields_require_review(self):
        document = {"components": {"schemas": {"GenerateTokensChoice": {
            "properties": {"index": {"type": "integer"}, "future": {"type": "string"}}, "required": ["index"]}}}}
        index = {"routes": [{"backend": "vllm", "operation": "token-generation", "response_schema": {
            "properties": {"choices": {"items": {"properties": {"index": {"type": "integer"}}}}}}}]}
        self.assertEqual(inventory.missing_vllm_nested_response_fields(document, index),
                         [("token-generation", "choices.index <required>"), ("token-generation", "choices.future")])

    def test_response_required_and_types_require_review(self):
        document = {"components": {"schemas": {"CompletionResponse": {
            "properties": {"model": {"type": "string"}, "choices": {"type": "array"}},
            "required": ["model", "choices"]}}}}
        index = {"routes": [{"backend": "vllm", "operation": "generate", "response_schema": {
            "properties": {"model": {"type": "integer"}, "choices": {"type": "array"}},
            "required": ["choices"]}}]}
        self.assertEqual(inventory.missing_sdk_response_fields(document, index),
                         [("chat", "<missing schema or route>"), ("generate", "model <required>"),
                          ("generate", "model <type>"), ("decision", "<missing schema or route>"),
                          ("count-message-tokens", "<missing schema or route>"),
                          ("token-generation", "<missing schema or route>")])

    def test_decision_answer_and_usage_required_types(self):
        document = {"components": {"schemas": {
            "PredicateAnswer": {"properties": {"value": {"type": "boolean"}}, "required": ["value"]},
            "OpenAIDecisionUsage": {"properties": {"total_tokens": {"type": "integer"}}, "required": ["total_tokens"]}}}}
        index = {"routes": [{"backend": "vllm", "operation": "decision", "response_schema": {"properties": {
            "answers": {"items": {"anyOf": [{"properties": {"type": {"const": "predicate"},
                "value": {"type": "string"}}}]}}, "usage": {"properties": {"total_tokens": {"type": "integer"}}}}}}]}
        self.assertEqual(inventory.missing_vllm_nested_response_fields(document, index), [
            ("decision", "PredicateAnswer.value <required>"), ("decision", "PredicateAnswer.value <type>"),
            ("decision", "usage.total_tokens <required>")])

    def test_response_nulls_follow_references_and_array_items(self):
        document = {"components": {"schemas": {"Item": {"type": "object", "properties": {
            "name": {"anyOf": [{"type": "string"}, {"type": "null"}]}}}}}}
        upstream = {"type": "array", "items": {"$ref": "#/components/schemas/Item"}}
        sdk = {"type": "array", "items": {"type": "object", "properties": {"name": {"type": "string"}}}}
        self.assertEqual(inventory.missing_response_nulls(upstream, sdk, document, "items"), [("items[].name", "null")])
        sdk["items"]["properties"]["name"] = {"type": ["string", "null"]}
        self.assertEqual(inventory.missing_response_nulls(upstream, sdk, document, "items"), [])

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

    def test_parameter_references_and_operation_overrides(self):
        document = {"components": {"parameters": {
            "a/b": {"in": "query", "name": "future"},
            "alias": {"$ref": "#/components/parameters/a~1b"}}},
            "paths": {"/pause": {"parameters": [{"$ref": "#/components/parameters/alias"}],
                                "post": {"parameters": [{"in": "query", "name": "mode"}]}}}}
        self.assertEqual(inventory.unreviewed_queries(document, "vllm"), [("post", "/pause", "future")])
        document["components"]["parameters"]["a/b"] = {"$ref": "#/components/parameters/alias"}
        with self.assertRaises(ValueError):
            inventory.unreviewed_queries(document, "vllm")
        with self.assertRaises(ValueError):
            inventory.resolve_parameter(document, {"$ref": "#/components/parameters/missing"})

    def test_new_sdk_body_fields_require_review(self):
        document = {"components": {"schemas": {
            "AnthropicMessagesRequest": {"properties": {"model": {}, "messages": {}}},
            "AnthropicCountTokensRequest": {"properties": {"model": {}, "messages": {}}},
            "ResponsesRequest": {"properties": {"model": {}, "input": {}, "future": {}}},
            "CompletionRequest": {"properties": {"model": {}, "prompt": {}}},
            "ChatCompletionRequest": {"properties": {"model": {}, "messages": {}}},
            "DecisionRequest": {"properties": {"model": {}, "input": {}, "questions": {}}},
            "StructuredDecisionRequest": {"properties": {"model": {}, "state": {}, "questions": {}}},
            "TokenizeChatRequest": {"properties": {"model": {}, "messages": {}, "return_token_strs": {}}},
            "GenerateRequest": {"properties": {}}}}}
        contract = {"oneOf": [{"properties": {"operation": {"const": op}, "body": {"properties": fields}}}
                              for op, fields in [("responses", {}), ("tokenize", {"messages": {}, "return_token_strs": {}}),
                                                 ("generate", {}), ("chat", {"messages": {}}),
                                                 ("messages", {"model": {}, "messages": {}}),
                                                 ("count-message-tokens", {"model": {}, "messages": {}}),
                                                 ("decision", {"model": {}, "input": {}, "questions": {}}),
                                                 ("systemone", {"model": {}, "state": {}, "questions": {}}),
                                                 ("token-generation", {})]]}
        common = {"$defs": {"request": {"properties": {"model": {}, "prompt": {}}}}}
        self.assertEqual(inventory.missing_sdk_fields(document, contract, common), [("responses", "future")])

    def test_new_sdk_response_fields_require_review(self):
        document = {"components": {"schemas": {
            "ChatCompletionResponse": {"properties": {"model": {}, "future": {}}},
            "CompletionResponse": {"properties": {"model": {}}},
            "DecisionResponse": {"properties": {"model": {}}},
            "AnthropicCountTokensResponse": {"properties": {"model": {}}},
            "GenerateTokensResponse": {"properties": {"model": {}}}}}}
        index = {"routes": [{"backend": "vllm", "operation": op, "response_schema": {"properties": {"model": {}}}}
                            for op in ("chat", "generate", "decision", "count-message-tokens", "token-generation")]}
        self.assertEqual(inventory.missing_sdk_response_fields(document, index), [("chat", "future")])

    def test_sd_action_response_fields_follow_upstream(self):
        paths = {
            (method, path): name for method, path, name in (
                ("get", "/sdapi/v1/progress", "progress"),
                ("post", "/sdapi/v1/png-info", "png-info"),
                ("post", "/sdapi/v1/extra-single-image", "extra-single-image"),
                ("post", "/sdapi/v1/extra-batch-images", "extra-batch-images"),
                ("get", "/sdapi/v1/embeddings", "embeddings"),
                ("get", "/sdapi/v1/memory", "memory"),
                ("post", "/sdapi/v1/create/embedding", "create-embedding"),
                ("post", "/sdapi/v1/create/hypernetwork", "create-hypernetwork"),
                ("post", "/sdapi/v1/train/embedding", "train-embedding"),
                ("post", "/sdapi/v1/train/hypernetwork", "train-hypernetwork"))}
        document = {"paths": {}, "components": {"schemas": {}}}
        actions = {}
        for (method, path), name in paths.items():
            document["paths"][path] = {method: {"responses": {"200": {"content": {
                "application/json": {"schema": {"$ref": "#/components/schemas/" + name}}}}}}}
            document["components"]["schemas"][name] = {"properties": {"value": {"type": "string"}}}
            actions[name] = {"properties": {"value": {"type": "string"}}}
        index = {"routes": [{"backend": "stable-diffusion-webui", "operation": "stable-diffusion-api",
                              "action_response_schemas": actions}]}
        self.assertEqual(inventory.missing_sd_response_fields(document, index), [])
        document["components"]["schemas"]["progress"]["properties"]["future"] = {"type": "integer"}
        actions["png-info"]["properties"]["value"]["type"] = "number"
        self.assertEqual(inventory.missing_sd_response_fields(document, index),
                         [("progress", "future"), ("png-info", "value <type>")])

    def test_sd_img2img_media_and_fields(self):
        document = {"components": {"schemas": {"StableDiffusionProcessingImg2Img": {
            "properties": {"init_images": {"type": "array"}, "mask": {"type": "string"},
                           "steps": {"type": "integer"}, "future": {"type": "boolean"}}}}}}
        route = {"properties": {"operation": {"const": "sd-generate"},
                 "parameters": {"properties": {"image": {"type": "string"}}},
                 "body": {"properties": {"steps": {"type": "string"}}}}}
        self.assertEqual(inventory.missing_sd_img2img_fields(document, {"oneOf": [route]}),
                         [("sd-generate", "future"), ("sd-generate", "mask <media binding>"),
                          ("sd-generate", "steps <type>")])


if __name__ == "__main__":
    unittest.main()
