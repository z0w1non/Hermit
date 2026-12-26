"""Compare captured OpenAPI paths with the documented backend inventory."""
import argparse
import json
import pathlib
import re

METHODS = {"get", "post", "put", "patch", "delete", "head", "options", "trace"}
ROUTE = re.compile(r"\b(GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|TRACE)\s+`([^`]+)`")
MULTI_ROUTE = re.compile(r"\b((?:GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|TRACE)(?:/(?:GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|TRACE))+)[ ]+`([^`]+)`")

# Query fields reviewed against the corresponding Hermit adapters. New upstream
# fields require a review of input mapping and response semantics.
REVIEWED_QUERY_FIELDS = {
    "stable-diffusion-webui": {("get", "/sdapi/v1/progress"): {"skip_current_image"}},
    "style-bert-vits2": {
        (method, "/voice"): set("text encoding model_name model_id speaker_name speaker_id sdp_ratio noise noisew length language auto_split split_interval assist_text assist_text_weight style style_weight reference_audio_path".split())
        for method in ("get", "post")
    } | {("post", "/g2p"): {"text"}, ("get", "/tools/get_audio"): {"path"}},
    "vllm": {
        ("get", "/health_generate"): {"timeout_s"},
        ("post", "/reset_prefix_cache"): {"reset_running_requests", "reset_external"},
        ("get", "/server_info"): {"config_format"},
        ("post", "/sleep"): {"level", "mode", "reset_connector"},
        ("post", "/release_kv_cache_memory"): {"reset_connector"},
        ("post", "/pause"): {"mode", "clear_cache"},
        ("get", "/get_world_size"): {"include_dp"},
        ("get", "/v1/responses/{response_id}"): {"starting_after", "stream"},
    },
}


def unreviewed_queries(document, backend):
    reviewed = REVIEWED_QUERY_FIELDS.get(backend, {})
    missing = set()
    for path, entry in document.get("paths", {}).items():
        for method, operation in entry.items():
            if method not in METHODS or not isinstance(operation, dict):
                continue
            for parameter in entry.get("parameters", []) + operation.get("parameters", []):
                if parameter.get("in") == "query" and parameter.get("name") not in reviewed.get((method, path), set()):
                    missing.add((method, path, parameter.get("name", "<unnamed>")))
    return sorted(missing)


def documented_routes(text, backend):
    routes = set()
    for line in text.splitlines():
        cells = re.split(r"(?<!\\)\|", line)
        labels = {backend, "vLLM-Omni"} if backend == "vllm" else {backend}
        if len(cells) < 7 or cells[2].strip() not in labels:
            continue
        # Only the method/path column establishes inventory coverage.
        matches = ROUTE.findall(cells[3]) + MULTI_ROUTE.findall(cells[3])
        for methods, path in matches:
            path = path.split("?", 1)[0]
            for method in methods.lower().split("/"):
                routes.add((method, path))
                if backend == "stable-diffusion-webui" and path.startswith("/") and not path.startswith("/sdapi/"):
                    routes.add((method, "/sdapi/v1" + path))
    return routes


def missing_routes(document, inventory, backend):
    known = documented_routes(inventory, backend)
    return sorted((method, path) for path, entry in document.get("paths", {}).items()
                  for method in entry if method in METHODS and (method, path) not in known)


def missing_sdk_fields(document, contract, common, backend="vllm"):
    """Compare reviewed request bodies with the distributed SDK field definitions."""
    schemas = document.get("components", {}).get("schemas", {})
    routes = {route["properties"]["operation"]["const"]: route for route in contract["oneOf"]}
    mappings = {
        "responses": ("ResponsesRequest", {"model": "model", "input": "prompt"}),
        "tokenize": ("TokenizeChatRequest", {"model": "model", "messages": "body.messages"}),
        "generate": ("CompletionRequest", {"model": "model", "prompt": "prompt"}),
        "chat": ("ChatCompletionRequest", {"model": "model", "messages": "body.messages"}),
        "decision": ("DecisionRequest", {"model": "body.model", "input": "body.input", "questions": "body.questions"}),
        "systemone": ("StructuredDecisionRequest", {"model": "body.model", "state": "body.state", "questions": "body.questions"}),
    } if backend == "vllm" else {
        "generate": ("CompletionRequest", {"model": "model", "prompt": "prompt"}),
        "chat": ("ChatCompletionRequest", {"model": "model", "messages": "body.messages"}),
    } if backend == "text-generation-webui" else {
        "sd-generate": ("StableDiffusionProcessingTxt2Img", {"prompt": "prompt", "negative_prompt": "body.negative_prompt"}),
        "sd-generate-img2img": ("StableDiffusionProcessingImg2Img", {"prompt": "prompt", "negative_prompt": "body.negative_prompt",
            "init_images": "parameters.image", "mask": "parameters.mask"}),
    }
    missing = []
    for operation, (schema_name, top_level) in mappings.items():
        upstream = schemas.get(schema_name, {}).get("properties")
        route_name = "sd-generate" if operation == "sd-generate-img2img" else operation
        if upstream is None or route_name not in routes:
            missing.append((operation, "<missing schema or route>"))
            continue
        route = routes[route_name]["properties"]
        fields = route.get("body", {}).get("properties", {})
        if operation == "sd-generate-img2img":
            fields = fields | route.get("parameters", {}).get("properties", {})
        for field in sorted(upstream):
            if field in top_level:
                target = top_level[field]
                if target.startswith(("body.", "parameters.")) and target.split(".", 1)[1] in fields:
                    continue
                if target not in route \
                        and target not in common.get("$defs", {}).get("request", {}).get("properties", {}):
                    missing.append((operation, field))
            elif field not in fields:
                missing.append((operation, field))
    return missing


def primitive_types(rule):
    """Return known JSON types, or None for references/unconstrained schemas."""
    if not isinstance(rule, dict) or "$ref" in rule:
        return None
    if "type" in rule:
        return {rule["type"]} if isinstance(rule["type"], str) else None
    if "const" in rule:
        value = rule["const"]
        return {"null" if value is None else "boolean" if isinstance(value, bool) else
                "string" if isinstance(value, str) else "integer" if isinstance(value, int) else "number"}
    if "enum" in rule and rule["enum"]:
        parts = [primitive_types({"const": value}) for value in rule["enum"]]
    elif "anyOf" in rule or "oneOf" in rule:
        parts = [primitive_types(part) for part in rule.get("anyOf", rule.get("oneOf"))]
    else:
        return None
    return None if not parts or any(part is None for part in parts) else set().union(*parts)


def mismatched_sdk_types(document, contract, backend):
    """Compare directly typed body fields; nullable and referenced unions need separate review."""
    mappings = {"vllm": {"responses": "ResponsesRequest", "tokenize": "TokenizeChatRequest",
                          "generate": "CompletionRequest", "chat": "ChatCompletionRequest"},
                "text-generation-webui": {"generate": "CompletionRequest", "chat": "ChatCompletionRequest"},
                "stable-diffusion-webui": {"sd-generate": "StableDiffusionProcessingTxt2Img"}}[backend]
    schemas = document.get("components", {}).get("schemas", {})
    routes = {r["properties"]["operation"]["const"]: r["properties"] for r in contract["oneOf"]}
    mismatches = []
    for operation, schema in mappings.items():
        upstream = schemas.get(schema, {}).get("properties", {})
        fields = routes.get(operation, {}).get("body", {}).get("properties", {})
        for field in sorted(upstream.keys() & fields.keys()):
            expected, actual = primitive_types(upstream[field]), primitive_types(fields[field])
            # The SDK may reject explicit null for flags whose omission preserves
            # the upstream default. Compare non-null types here.
            if expected is not None and actual is not None and expected - actual - {"null"}:
                mismatches.append((operation, field, sorted(expected - actual - {"null"})))
    return mismatches


def missing_sdk_response_fields(document, index, backend="vllm"):
    schemas = document.get("components", {}).get("schemas", {})
    routes = {route["operation"]: route for route in index["routes"] if route["backend"] == backend}
    missing = []
    response_names = {"chat": "ChatCompletionResponse", "generate": "CompletionResponse"}
    if backend == "vllm":
        response_names["decision"] = "DecisionResponse"
    for operation, name in response_names.items():
        upstream = schemas.get(name, {}).get("properties")
        if upstream is None or operation not in routes:
            missing.append((operation, "<missing schema or route>"))
            continue
        fields = routes[operation].get("response_schema", {}).get("properties", {})
        for field in sorted(upstream):
            if field not in fields:
                missing.append((operation, field))
    return missing


def missing_vllm_nested_response_fields(document, index):
    """Check fields in the actual response choices and chat message schemas."""
    schemas = document.get("components", {}).get("schemas", {})
    routes = {r["operation"]: r for r in index["routes"] if r["backend"] == "vllm"}
    missing = []
    for operation, name in (("chat", "ChatCompletionResponseChoice"), ("generate", "CompletionResponseChoice")):
        choice = routes.get(operation, {}).get("response_schema", {}).get("properties", {}).get("choices", {}).get("items", {})
        for field in sorted(schemas.get(name, {}).get("properties", {})):
            if field not in choice.get("properties", {}):
                missing.append((operation, "choices." + field))
        if operation == "chat":
            message = choice.get("properties", {}).get("message", {}).get("properties", {})
            for field in sorted(schemas.get("ChatMessage", {}).get("properties", {})):
                if field not in message:
                    missing.append((operation, "choices.message." + field))
    decision = routes.get("decision", {}).get("response_schema", {}).get("properties", {})
    answers = decision.get("answers", {}).get("items", {}).get("anyOf", [])
    for name in ("PredicateAnswer", "ChoiceAnswer", "ScoreAnswer"):
        tag = {"PredicateAnswer": "predicate", "ChoiceAnswer": "choice", "ScoreAnswer": "score"}[name]
        answer = next((a for a in answers if a.get("properties", {}).get("type", {}).get("const") == tag), {})
        for field in sorted(schemas.get(name, {}).get("properties", {})):
            if field not in answer.get("properties", {}):
                missing.append(("decision", name + "." + field))
    usage = decision.get("usage", {}).get("properties", {})
    for name, fields, prefix in (
        ("OpenAIDecisionUsage", usage, "usage"),
        ("InputTokensDetails", usage.get("input_tokens_details", {}).get("properties", {}), "usage.input_tokens_details"),
        ("OutputTokensDetails", usage.get("output_tokens_details", {}).get("properties", {}), "usage.output_tokens_details")):
        for field in sorted(schemas.get(name, {}).get("properties", {})):
            if field not in fields:
                missing.append(("decision", prefix + "." + field))
    return missing


def missing_vllm_decision_request_fields(document, contract):
    """Check the fields of each decision question and its nested input objects."""
    schemas = document.get("components", {}).get("schemas", {})
    route = next((r["properties"] for r in contract.get("oneOf", [])
                  if r.get("properties", {}).get("operation", {}).get("const") == "decision"), {})
    body = route.get("body", {}).get("properties", {})
    question = body.get("questions", {}).get("items", {})
    input_array = next((r for r in body.get("input", {}).get("anyOf", []) if r.get("type") == "array"), {})
    message = input_array.get("items", {})
    content_array = next((r for r in message.get("properties", {}).get("content", {}).get("anyOf", [])
                          if r.get("type") == "array"), {})
    part = content_array.get("items", {})
    checks = []
    for name, discriminator in (("PredicateQuestion", "predicate"), ("ChoiceQuestion", "choice"), ("ScoreQuestion", "score")):
        branch = next((a.get("then", {}).get("properties", {}) for a in question.get("allOf", [])
                       if a.get("if", {}).get("properties", {}).get("type", {}).get("const") == discriminator), {})
        checks.append((name, {"properties": question.get("properties", {}) | branch}, "questions"))
    checks += [("DecisionInputMessage", message, "input"), ("DecisionInputText", part, "input.content")]
    for name, container, prefix in (("ChoiceOption", "choices", "questions.choices"),
                                     ("ScoreLevel", "levels", "questions.levels")):
        branch = next((a.get("then", {}).get("properties", {}).get(container, {})
                       for a in question.get("allOf", [])
                       if container in a.get("then", {}).get("properties", {})), {})
        checks.append((name, branch.get("items", {}), prefix))
    missing = []
    for name, rule, prefix in checks:
        upstream = schemas.get(name, {}).get("properties")
        if upstream is None:
            missing.append(("decision", name + ".<missing schema>"))
            continue
        for field in sorted(upstream):
            if field not in rule.get("properties", {}):
                missing.append(("decision", prefix + "." + field))
    return missing


def missing_vllm_systemone_request_fields(document, contract):
    """Check nested System One fields and directly comparable JSON types."""
    schemas = document.get("components", {}).get("schemas", {})
    route = next((r.get("properties", {}) for r in contract.get("oneOf", [])
                  if r.get("properties", {}).get("operation", {}).get("const") == "systemone"), {})
    body = route.get("body", {}).get("properties", {})
    question = body.get("questions", {}).get("additionalProperties", {})
    checks = (("StructuredDecisionRequest", body, "body"), ("QuestionSpec", question.get("properties", {}), "questions"))
    problems = []
    for name, fields, prefix in checks:
        upstream = schemas.get(name, {}).get("properties")
        if upstream is None:
            problems.append(("systemone", prefix + ".<missing schema>"))
            continue
        for field, rule in sorted(upstream.items()):
            if field not in fields:
                problems.append(("systemone", prefix + "." + field))
                continue
            expected, actual = primitive_types(rule), primitive_types(fields[field])
            if expected is not None and actual is not None and expected - actual - {"null"}:
                problems.append(("systemone", prefix + "." + field + " <type>"))
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("captures", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
    parser.add_argument("--vllm-sdk-contract", type=pathlib.Path)
    parser.add_argument("--textgen-sdk-contract", type=pathlib.Path)
    parser.add_argument("--sd-sdk-contract", type=pathlib.Path)
    args = parser.parse_args()
    inventory = args.inventory.read_text(encoding="utf-8-sig")
    files = [args.captures] if args.captures.is_file() else sorted(args.captures.glob("*.json"))
    if not files:
        parser.error("No OpenAPI captures found")
    failed = False
    for path in files:
        document = json.loads(path.read_text(encoding="utf-8-sig"))
        if not isinstance(document.get("paths"), dict) or not document["paths"]:
            parser.error("Missing OpenAPI paths: " + path.name)
        missing = missing_routes(document, inventory, path.stem)
        print(f"{path.stem}: {len(missing)} undocumented routes")
        for method, route in missing:
            print(method.upper(), route)
        failed |= bool(missing)
        queries = unreviewed_queries(document, path.stem)
        for method, route, name in queries:
            print("Unreviewed query:", method.upper(), route, name)
        failed |= bool(queries)
        contract_path = {"vllm": args.vllm_sdk_contract, "text-generation-webui": args.textgen_sdk_contract,
                         "stable-diffusion-webui": args.sd_sdk_contract}.get(path.stem)
        if contract_path:
            contract = json.loads(contract_path.read_text(encoding="utf-8-sig"))
            mismatches = mismatched_sdk_types(document, contract, path.stem)
            for operation, field, types in mismatches:
                print("Missing SDK type:", operation, field, ", ".join(types))
            failed |= bool(mismatches)
        if path.stem == "vllm" and args.vllm_sdk_contract:
            contract = json.loads(args.vllm_sdk_contract.read_text(encoding="utf-8-sig"))
            common = json.loads(args.vllm_sdk_contract.with_name("common.json").read_text(encoding="utf-8-sig"))
            fields = missing_sdk_fields(document, contract, common)
            index = json.loads(args.vllm_sdk_contract.with_name("index.json").read_text(encoding="utf-8-sig"))
            fields += missing_sdk_response_fields(document, index)
            fields += missing_vllm_nested_response_fields(document, index)
            fields += missing_vllm_decision_request_fields(document, contract)
            fields += missing_vllm_systemone_request_fields(document, contract)
            for operation, field in fields:
                print("Missing SDK field:", operation, field)
            failed |= bool(fields)
        if path.stem == "text-generation-webui" and args.textgen_sdk_contract:
            contract = json.loads(args.textgen_sdk_contract.read_text(encoding="utf-8-sig"))
            common = json.loads(args.textgen_sdk_contract.with_name("common.json").read_text(encoding="utf-8-sig"))
            fields = missing_sdk_fields(document, contract, common, path.stem)
            index = json.loads(args.textgen_sdk_contract.with_name("index.json").read_text(encoding="utf-8-sig"))
            fields += missing_sdk_response_fields(document, index, path.stem)
            for operation, field in fields:
                print("Missing SDK field:", operation, field)
            failed |= bool(fields)
        if path.stem == "stable-diffusion-webui" and args.sd_sdk_contract:
            contract = json.loads(args.sd_sdk_contract.read_text(encoding="utf-8-sig"))
            common = json.loads(args.sd_sdk_contract.with_name("common.json").read_text(encoding="utf-8-sig"))
            fields = missing_sdk_fields(document, contract, common, path.stem)
            for operation, field in fields:
                print("Missing SDK field:", operation, field)
            failed |= bool(fields)
    return failed


if __name__ == "__main__":
    raise SystemExit(main())
