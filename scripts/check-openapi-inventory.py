"""Compare captured OpenAPI paths with the documented backend inventory."""
import argparse
import json
import pathlib
import re

METHODS = {"get", "post", "put", "patch", "delete", "head", "options", "trace"}
# Hermit's shared vLLM cache-salt contract deliberately limits the salt to
# 128 characters and excludes path separators, @ and NUL. See SPECIFICATION.
REVIEWED_REQUEST_BOUNDS = {("vllm", operation, "cache_salt", "maxLength")
                          for operation in ("generate", "chat", "responses", "decision", "systemone", "messages", "token-generation")}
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

STYLE_VOICE_PARAMETERS = set("model_name model_id speaker_name speaker_id encoding sdp_ratio noise noisew length language auto_split split_interval assist_text assist_text_weight style style_weight reference_audio_path".split())


def resolve_parameter(document, parameter):
    """Resolve local OpenAPI parameter references, rejecting missing or cyclic references."""
    seen = set()
    while isinstance(parameter, dict) and "$ref" in parameter:
        reference = parameter["$ref"]
        if not isinstance(reference, str) or not reference.startswith("#/") or reference in seen:
            raise ValueError("Invalid or cyclic parameter reference")
        seen.add(reference)
        target = document
        try:
            for part in reference[2:].split("/"):
                target = target[part.replace("~1", "/").replace("~0", "~")]
        except (KeyError, TypeError):
            raise ValueError("Unresolved parameter reference: " + reference) from None
        parameter = target
    if not isinstance(parameter, dict) or not parameter.get("in") or not parameter.get("name"):
        raise ValueError("Invalid OpenAPI parameter")
    return parameter


def unreviewed_queries(document, backend):
    reviewed = REVIEWED_QUERY_FIELDS.get(backend, {})
    missing = set()
    for path, entry in document.get("paths", {}).items():
        for method, operation in entry.items():
            if method not in METHODS or not isinstance(operation, dict):
                continue
            parameters = {}
            for raw in entry.get("parameters", []) + operation.get("parameters", []):
                parameter = resolve_parameter(document, raw)
                parameters[(parameter["in"], parameter["name"])] = parameter
            for parameter in parameters.values():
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
        "messages": ("AnthropicMessagesRequest", {}),
        "count-message-tokens": ("AnthropicCountTokensRequest", {}),
        "decision": ("DecisionRequest", {"model": "body.model", "input": "body.input", "questions": "body.questions"}),
        "systemone": ("StructuredDecisionRequest", {"model": "body.model", "state": "body.state", "questions": "body.questions"}),
        "token-generation": ("GenerateRequest", {}),
    } if backend == "vllm" else {
        "generate": ("CompletionRequest", {"model": "model", "prompt": "prompt"}),
        "chat": ("ChatCompletionRequest", {"model": "model", "messages": "body.messages"}),
        "tg-image": ("ImageGenerationRequest", {}),
        "logits": ("LogitsRequest", {}),
        "chat-prompt": ("ChatCompletionRequest", {}),
        "embeddings": ("EmbeddingsRequest", {"input": "inputs", "model": "model"}),
        "messages": ("AnthropicRequest", {}),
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
        common_fields = common.get("$defs", {}).get("request", {}).get("properties", {})
        if operation == "sd-generate-img2img":
            fields = fields | route.get("parameters", {}).get("properties", {})
        for field in sorted(upstream):
            if field in top_level:
                target = top_level[field]
                if target.startswith(("body.", "parameters.")):
                    section, name = target.split(".", 1)
                    local = route.get(section, {}).get("properties", {}).get(name)
                else:
                    local = route.get(target, common_fields.get(target))
                if local is None:
                    missing.append((operation, field))
                else:
                    # A CLI input may be transformed into a different wire shape.
                    # Check the wire-shaped body field where available. For a
                    # file binding, the adapter supplies the upstream array.
                    wire = fields.get(field, local)
                    media_binding = target.startswith("parameters.")
                    if media_binding and backend == "stable-diffusion-webui" and field == "init_images":
                        wire = ({"type": "array", "items": {"type": "string"}}
                                if primitive_types(local) == {"string"} else {})
                        if not wire:
                            missing.append((operation, field + " <media binding>"))
                    elif target == "inputs" and "prompt" in common_fields:
                        wire = {"anyOf": [local, common_fields["prompt"]]}
                    expected = primitive_types(upstream[field], document)
                    actual = primitive_types(wire)
                    if missing_non_null_types(expected, actual):
                        missing.append((operation, field + " <type>"))
            elif field not in fields:
                missing.append((operation, field))
            elif operation == "token-generation":
                for path, problem in nested_field_mismatches(upstream[field], fields[field], document, field):
                    if (backend, operation, path, problem) in REVIEWED_REQUEST_BOUNDS:
                        continue
                    missing.append((operation, path + " <" + problem + ">"))
    return missing


def primitive_types(rule, document=None, seen=frozenset()):
    """Return known JSON types, resolving local references when a document is available."""
    if not isinstance(rule, dict):
        return None
    if "$ref" in rule:
        reference = rule["$ref"]
        if not document or not reference.startswith("#/") or reference in seen:
            return None
        target = document
        try:
            for part in reference[2:].split("/"):
                target = target[part.replace("~1", "/").replace("~0", "~")]
        except (KeyError, TypeError):
            return None
        return primitive_types(target, document, seen | {reference})
    if "type" in rule:
        value = rule["type"]
        if isinstance(value, str):
            return {value}
        if isinstance(value, list) and all(isinstance(item, str) for item in value):
            return set(value)
        return None
    if "const" in rule:
        value = rule["const"]
        return {"null" if value is None else "boolean" if isinstance(value, bool) else
                "string" if isinstance(value, str) else "integer" if isinstance(value, int) else
                "number" if isinstance(value, float) else "array" if isinstance(value, list) else "object"}
    if "enum" in rule and rule["enum"]:
        parts = [primitive_types({"const": value}, document, seen) for value in rule["enum"]]
    elif "anyOf" in rule or "oneOf" in rule:
        parts = [primitive_types(part, document, seen) for part in rule.get("anyOf", rule.get("oneOf"))]
    else:
        return None
    return None if not parts or any(part is None for part in parts) else set().union(*parts)


def missing_non_null_types(expected, actual):
    """Compare known types using JSON Schema's integer subset of number."""
    if expected is None or actual is None:
        return set()
    accepted = actual | ({"integer"} if "number" in actual else set())
    return expected - accepted - {"null"}


def missing_response_nulls(upstream, sdk, document, prefix="", seen=frozenset()):
    """Find response locations where upstream can return null but the SDK rejects it."""
    if not isinstance(upstream, dict) or not isinstance(sdk, dict):
        return []
    expected, actual = primitive_types(upstream, document), primitive_types(sdk)
    problems = [(prefix, "null")] if expected and "null" in expected and actual is not None and "null" not in actual else []
    if "$ref" in upstream:
        ref = upstream["$ref"]
        if ref in seen or not ref.startswith("#/"):
            return problems
        target = document
        try:
            for part in ref[2:].split("/"):
                target = target[part.replace("~1", "/").replace("~0", "~")]
        except (KeyError, TypeError):
            return problems
        return problems + missing_response_nulls(target, sdk, document, prefix, seen | {ref})
    upstream_branches = upstream.get("anyOf", upstream.get("oneOf"))
    sdk_branches = sdk.get("anyOf", sdk.get("oneOf", [sdk]))
    if upstream_branches:
        for branch in upstream_branches:
            kinds = primitive_types(branch, document) or set()
            if kinds <= {"null"}:
                continue
            matches = [candidate for candidate in sdk_branches if kinds & (primitive_types(candidate) or set())]
            if len(matches) == 1:
                problems.extend(missing_response_nulls(branch, matches[0], document, prefix, seen))
        return list(dict.fromkeys(problems))
    if "properties" in upstream:
        for name, rule in upstream["properties"].items():
            if name in sdk.get("properties", {}):
                problems.extend(missing_response_nulls(rule, sdk["properties"][name], document,
                    prefix + "." + name if prefix else name, seen))
    if "items" in upstream and "items" in sdk:
        problems.extend(missing_response_nulls(upstream["items"], sdk["items"], document, prefix + "[]", seen))
    if isinstance(upstream.get("additionalProperties"), dict) and isinstance(sdk.get("additionalProperties"), dict):
        problems.extend(missing_response_nulls(upstream["additionalProperties"], sdk["additionalProperties"],
                                               document, prefix + "{}", seen))
    return list(dict.fromkeys(problems))


def missing_enum_values(upstream, sdk):
    """Find upstream enum values excluded by an explicit SDK enum."""
    if not isinstance(upstream, dict) or not isinstance(sdk, dict):
        return []
    upstream_values = upstream.get("enum", [upstream["const"]] if "const" in upstream else None)
    sdk_values = sdk.get("enum", [sdk["const"]] if "const" in sdk else None)
    if upstream_values is None or sdk_values is None:
        return []
    # JSON booleans and numbers are distinct, even though Python equates True and 1.
    encode = lambda value: json.dumps(value, sort_keys=True, separators=(",", ":"))
    accepted = {encode(value) for value in sdk_values}
    return [value for value in upstream_values if value is not None and encode(value) not in accepted]


def narrower_bounds(upstream, sdk):
    """Report SDK bounds stricter than explicitly declared upstream bounds."""
    if not isinstance(upstream, dict) or not isinstance(sdk, dict):
        return []
    result = []
    # Compare like-typed branches of nullable schemas.
    if "anyOf" in upstream and "anyOf" in sdk:
        for branch in upstream["anyOf"]:
            kinds = primitive_types(branch) or set()
            candidates = [item for item in sdk["anyOf"] if kinds & (primitive_types(item) or set())]
            if len(candidates) == 1:
                result.extend(narrower_bounds(branch, candidates[0]))
    # Numeric bounds may use either inclusive or exclusive keywords. Compare
    # their effective endpoints, including equal values with different openness.
    for inclusive, exclusive, lower in (("minimum", "exclusiveMinimum", True),
                                         ("maximum", "exclusiveMaximum", False)):
        def endpoint(rule):
            values = [(rule[key], key == exclusive, key) for key in (inclusive, exclusive)
                      if type(rule.get(key)) in (int, float)]
            if not values:
                return None
            return (max(values, key=lambda item: (item[0], item[1])) if lower else
                    min(values, key=lambda item: (item[0], not item[1])))

        before, after = endpoint(upstream), endpoint(sdk)
        if before and after and ((after[0] > before[0] if lower else after[0] < before[0])
                                or after[0] == before[0] and after[1] and not before[1]):
            result.append(after[2])
    for key in ("minLength", "minItems", "minProperties"):
        if key in sdk and key in upstream and sdk[key] > upstream[key]:
            result.append(key)
    for key in ("maxLength", "maxItems", "maxProperties"):
        if key in sdk and key in upstream and sdk[key] < upstream[key]:
            result.append(key)
    return result


def nested_field_mismatches(upstream, sdk, document, prefix="", seen=frozenset()):
    """Compare named nested fields and array items in directly comparable schemas."""
    if not isinstance(upstream, dict) or not isinstance(sdk, dict):
        return []
    if "$ref" in upstream:
        reference = upstream["$ref"]
        if reference in seen:
            return []
        if not reference.startswith("#/"):
            return [(prefix, "unsupported reference")]
        target = document
        try:
            for part in reference[2:].split("/"):
                target = target[part.replace("~1", "/").replace("~0", "~")]
        except (KeyError, TypeError):
            return [(prefix, "unresolved reference")]
        return nested_field_mismatches(target, sdk, document, prefix, seen | {reference})
    if ("anyOf" in sdk or "oneOf" in sdk) and "anyOf" not in upstream and "oneOf" not in upstream:
        kinds = primitive_types(upstream, document) or set()
        candidates = [branch for branch in sdk.get("anyOf", sdk.get("oneOf", []))
                      if kinds & (primitive_types(branch) or set())]
        if len(candidates) == 1:
            return nested_field_mismatches(upstream, candidates[0], document, prefix, seen)
    # Match nullable branches by their JSON type. Unions with several object
    # alternatives need discriminator-specific review.
    if "anyOf" in upstream or "oneOf" in upstream:
        branches = upstream.get("anyOf", upstream.get("oneOf", []))
        candidates = sdk.get("anyOf", sdk.get("oneOf", [sdk]))
        problems = []
        object_branches = []
        for branch in branches:
            if "$ref" in branch and branch["$ref"].startswith("#/"):
                target = document
                try:
                    for part in branch["$ref"][2:].split("/"):
                        target = target[part.replace("~1", "/").replace("~0", "~")]
                except (KeyError, TypeError):
                    continue
            else:
                target = branch
            if "object" in (primitive_types(branch, document) or set()):
                object_branches.append(target)
        common_required = set.intersection(*(set(b.get("required", [])) for b in object_branches)) if object_branches else set()
        for branch in branches:
            kinds = primitive_types(branch, document) or set()
            if not kinds or kinds == {"null"}:
                continue
            candidate_types = [primitive_types(candidate) for candidate in candidates]
            accepted = set().union(*(types for types in candidate_types if types is not None))
            # Check the whole upstream type set, including integer's inclusion
            # in number, even when another branch already matches.
            if all(types is not None for types in candidate_types) and missing_non_null_types(kinds, accepted):
                problems.append((prefix, "type"))
            matches = [candidate for candidate, types in zip(candidates, candidate_types)
                       if kinds & ((types or set()) | ({"integer"} if "number" in (types or set()) else set()))]
            if len(matches) == 1:
                # Requirements of one union variant do not apply to all variants.
                if len(object_branches) > 1 and "object" in kinds:
                    branch = dict(branch)
                    if "$ref" in branch:
                        target = document
                        try:
                            for part in branch["$ref"][2:].split("/"):
                                target = target[part.replace("~1", "/").replace("~0", "~")]
                        except (KeyError, TypeError):
                            continue
                        branch = dict(target)
                    branch["required"] = sorted(common_required)
                problems.extend(nested_field_mismatches(branch, matches[0], document, prefix, seen))
        return list(dict.fromkeys(problems))
    problems = []
    if missing_enum_values(upstream, sdk):
        problems.append((prefix, "enum"))
    for bound in narrower_bounds(upstream, sdk):
        problems.append((prefix, bound))
    if "properties" in upstream and ("properties" in sdk or sdk.get("additionalProperties") is False):
        fields = sdk.get("properties", {})
        for name in sorted(set(upstream.get("required", [])) - set(sdk.get("required", []))):
            path = prefix + "." + name if prefix else name
            problems.append((path, "required"))
        for name, rule in sorted(upstream["properties"].items()):
            path = prefix + "." + name if prefix else name
            if name not in fields:
                # Open SDK objects forward additional upstream fields unchanged.
                if sdk.get("additionalProperties") is False:
                    problems.append((path, "missing"))
            else:
                expected, actual = primitive_types(rule, document), primitive_types(fields[name])
                if missing_non_null_types(expected, actual):
                    problems.append((path, "type"))
                problems.extend(nested_field_mismatches(rule, fields[name], document, path, seen))
    if "items" in upstream and "items" in sdk:
        if missing_non_null_types(primitive_types(upstream["items"], document), primitive_types(sdk["items"])):
            problems.append((prefix + "[]", "type"))
        problems.extend(nested_field_mismatches(upstream["items"], sdk["items"], document, prefix + "[]", seen))
    upstream_values, sdk_values = upstream.get("additionalProperties"), sdk.get("additionalProperties")
    if isinstance(upstream_values, dict):
        if sdk_values is False:
            problems.append((prefix + "{}", "additionalProperties"))
        elif isinstance(sdk_values, dict):
            path = prefix + "{}"
            if missing_non_null_types(primitive_types(upstream_values, document), primitive_types(sdk_values)):
                problems.append((path, "type"))
            problems.extend(nested_field_mismatches(upstream_values, sdk_values, document, path, seen))
    return problems


def missing_sdk_required_fields(document, contract, backend, common):
    """Check required upstream fields against SDK requirements and reviewed input alternatives."""
    mappings = {
        "vllm": {"responses": ("ResponsesRequest", {"input": ("body.input", "prompt"), "model": ("body.model", "model")}),
                 "chat": ("ChatCompletionRequest", {"messages": ("body.messages",)}),
                 "tokenize": ("TokenizeChatRequest", {"messages": ("body.messages", "prompt")}),
                 "messages": ("AnthropicMessagesRequest", {}),
                 "count-message-tokens": ("AnthropicCountTokensRequest", {})},
        "text-generation-webui": {"chat": ("ChatCompletionRequest", {"messages": ("body.messages",)}),
                                  "messages": ("AnthropicRequest", {})},
    }.get(backend, {})
    schemas = document.get("components", {}).get("schemas", {})
    common_fields = common.get("$defs", {}).get("request", {}).get("properties", {})
    routes = {r["properties"]["operation"]["const"]: r["properties"] for r in contract["oneOf"]}
    missing = []
    for operation, (schema, alternatives) in mappings.items():
        route = routes.get(operation, {})
        if schema not in schemas or not route:
            missing.append((operation, "<missing schema or route>"))
            continue
        body = route.get("body", {})
        fields = body.get("properties", {})
        for field in schemas[schema].get("required", []):
            if field in body.get("required", []) and field in fields:
                continue
            sources = alternatives.get(field, ())
            if sources and all((source[5:] in fields if source.startswith("body.") else source in route or source in common_fields)
                               for source in sources):
                continue
            missing.append((operation, field + " <required>"))
    return missing


def mismatched_sdk_types(document, contract, backend, require_all=False):
    """Compare directly typed body fields; nullable and referenced unions need separate review."""
    mappings = {"vllm": {"responses": "ResponsesRequest", "messages": "AnthropicMessagesRequest",
                          "count-message-tokens": "AnthropicCountTokensRequest", "tokenize": "TokenizeChatRequest",
                          "generate": "CompletionRequest", "chat": "ChatCompletionRequest"},
                "text-generation-webui": {"generate": "CompletionRequest", "chat": "ChatCompletionRequest",
                                            "tg-image": "ImageGenerationRequest", "logits": "LogitsRequest",
                                            "embeddings": "EmbeddingsRequest", "messages": "AnthropicRequest"},
                "stable-diffusion-webui": {"sd-generate": "StableDiffusionProcessingTxt2Img"}}[backend]
    schemas = document.get("components", {}).get("schemas", {})
    routes = {r["properties"]["operation"]["const"]: r["properties"] for r in contract["oneOf"]}
    mismatches = []
    for operation, schema in mappings.items():
        upstream = schemas.get(schema, {}).get("properties")
        route = routes.get(operation)
        if not isinstance(upstream, dict) or route is None or not isinstance(route.get("body", {}).get("properties"), dict):
            if require_all:
                mismatches.append((operation, "<missing schema or route>", ["missing"]))
            continue
        fields = route["body"]["properties"]
        for field in sorted(upstream.keys() & fields.keys()):
            expected, actual = primitive_types(upstream[field], document), primitive_types(fields[field])
            # The SDK may reject explicit null for flags whose omission preserves
            # the upstream default. Compare non-null types here.
            if missing_non_null_types(expected, actual):
                mismatches.append((operation, field, sorted(missing_non_null_types(expected, actual))))
            if missing_enum_values(upstream[field], fields[field]):
                mismatches.append((operation, field, ["enum"]))
            for bound in narrower_bounds(upstream[field], fields[field]):
                if (backend, operation, field, bound) not in REVIEWED_REQUEST_BOUNDS:
                    mismatches.append((operation, field, [bound]))
            for path, problem in nested_field_mismatches(upstream[field], fields[field], document, field):
                if path == field and (backend, operation, field, problem) in REVIEWED_REQUEST_BOUNDS:
                    continue
                if path == field and problem == "enum" and missing_enum_values(upstream[field], fields[field]):
                    continue
                mismatches.append((operation, path, [problem]))
    return mismatches


def style_voice_query_fields(document, contract, common):
    """Compare the voice query contract with SDK parameter types and constraints."""
    properties = common.get("$defs", {}).get("request", {}).get("properties", {})
    parameters = common.get("$defs", {}).get("parameters", {}).get("properties", {})
    route = next((r.get("properties", {}) for r in contract.get("oneOf", [])
                  if r.get("properties", {}).get("operation", {}).get("const") == "synthesize"), {})
    if not route or not parameters:
        return [("<voice>", "missing SDK contract")]
    # Text is supplied as prompt. Empty language means the server default is inherited.
    issues = []
    for method in ("get", "post"):
        operation = document.get("paths", {}).get("/voice", {}).get(method)
        if operation is None:
            issues.append((method, "missing operation"))
            continue
        seen = set()
        for raw in operation.get("parameters", []):
            param = resolve_parameter(document, raw)
            if param["in"] != "query":
                continue
            name = param["name"]
            seen.add(name)
            if bool(param.get("required")) != (name == "text"):
                issues.append((method + "." + name, "required"))
            if name != "text" and name not in STYLE_VOICE_PARAMETERS:
                issues.append((method + "." + name, "unreviewed"))
                continue
            sdk = (route.get("prompt", {}) if name == "text" else
                   route.get("parameters", {}).get("properties", {}).get(name, parameters.get(name)))
            if sdk is None:
                issues.append((method + "." + name, "missing"))
                continue
            upstream = param.get("schema", {})
            if missing_non_null_types(primitive_types(upstream, document), primitive_types(sdk)):
                issues.append((method + "." + name, "type"))
            resolved = upstream
            if "$ref" in upstream:
                ref = upstream["$ref"]
                if not ref.startswith("#/"):
                    issues.append((method + "." + name, "unsupported reference"))
                    continue
                resolved = document
                try:
                    for part in ref[2:].split("/"):
                        resolved = resolved[part.replace("~1", "/").replace("~0", "~")]
                except (KeyError, TypeError):
                    issues.append((method + "." + name, "unresolved reference"))
                    continue
            if missing_enum_values(resolved, sdk):
                issues.append((method + "." + name, "enum"))
            for bound in narrower_bounds(resolved, sdk):
                # IDs are limited to the native signed int range in Hermit.
                if name in ("model_id", "speaker_id") and bound == "minimum" and sdk.get(bound) == 0:
                    continue
                issues.append((method + "." + name, bound))
        for name in sorted((STYLE_VOICE_PARAMETERS | {"text"}) - seen):
            issues.append((method + "." + name, "removed upstream"))
    return issues


def missing_sd_img2img_fields(document, contract):
    """Check img2img fields, accounting for Hermit's explicit media bindings."""
    schemas = document.get("components", {}).get("schemas", {})
    upstream = schemas.get("StableDiffusionProcessingImg2Img", {}).get("properties")
    route = next((r["properties"] for r in contract.get("oneOf", [])
                  if r["properties"]["operation"]["const"] == "sd-generate"), {})
    if upstream is None or not route:
        return [("sd-generate", "<missing img2img schema or route>")]
    fields = route.get("body", {}).get("properties", {})
    parameters = route.get("parameters", {}).get("properties", {})
    media = {"init_images": "image", "mask": "mask"}
    missing = []
    for field, rule in sorted(upstream.items()):
        if field in media:
            if media[field] not in parameters:
                missing.append(("sd-generate", field + " <media binding>"))
            continue
        if field not in fields:
            missing.append(("sd-generate", field))
            continue
        expected, actual = primitive_types(rule, document), primitive_types(fields[field])
        if missing_non_null_types(expected, actual):
            missing.append(("sd-generate", field + " <type>"))
        for path, problem in nested_field_mismatches(rule, fields[field], document, field):
            missing.append(("sd-generate", path + " <" + problem + ">"))
    return missing


def missing_sdk_response_fields(document, index, backend="vllm"):
    schemas = document.get("components", {}).get("schemas", {})
    routes = {route["operation"]: route for route in index["routes"] if route["backend"] == backend}
    missing = []
    response_names = {"chat": "ChatCompletionResponse", "generate": "CompletionResponse"}
    if backend == "vllm":
        response_names["decision"] = "DecisionResponse"
        response_names["count-message-tokens"] = "AnthropicCountTokensResponse"
        response_names["token-generation"] = "GenerateTokensResponse"
    elif backend == "text-generation-webui":
        response_names.update({"chat-prompt": "ChatPromptResponse", "detokenize": "DecodeResponse",
                               "tokenize": "EncodeResponse", "model-info": "ModelInfoResponse",
                               "models": "ModelListResponse", "loras": "LoraListResponse", "logits": "LogitsResponse",
                               "tg-image": "ImageGenerationResponse"})
    for operation, name in response_names.items():
        upstream = schemas.get(name, {}).get("properties")
        if upstream is None or operation not in routes:
            missing.append((operation, "<missing schema or route>"))
            continue
        response = routes[operation].get("response_schema", {})
        # TextGen logits also accepts a bare numeric map. Compare the wrapped
        # response branch to the upstream object when it is present.
        if backend == "text-generation-webui" and operation == "logits":
            response = next((branch for branch in response.get("anyOf", [])
                             if set(upstream) <= set(branch.get("properties", {}))), response)
        fields = response.get("properties", {})
        for field in sorted(set(schemas[name].get("required", [])) - set(response.get("required", []))):
            missing.append((operation, field + " <required>"))
        for field, upstream_rule in sorted(upstream.items()):
            if field not in fields:
                missing.append((operation, field))
                continue
            expected, actual = primitive_types(upstream_rule, document), primitive_types(fields[field])
            if missing_non_null_types(expected, actual):
                missing.append((operation, field + " <type>"))
            for path, problem in missing_response_nulls(upstream_rule, fields[field], document, field):
                missing.append((operation, path + " <" + problem + ">"))
            for path, problem in nested_field_mismatches(upstream_rule, fields[field], document, field):
                missing.append((operation, path + " <" + problem + ">"))
    return missing


def missing_textgen_embedding_item_fields(document, index):
    """TextGen declares an embedding item in OpenAPI but returns a list envelope."""
    schema = document.get("components", {}).get("schemas", {}).get("EmbeddingsResponse")
    route = next((r for r in index["routes"] if r["backend"] == "text-generation-webui"
                  and r["operation"] == "embeddings"), {})
    item = route.get("response_schema", {}).get("properties", {}).get("data", {}).get("items")
    if not isinstance(schema, dict) or not isinstance(item, dict):
        return [("embeddings", "<missing item schema or route>")]
    problems = nested_field_mismatches(schema, item, document, "data[]")
    return [("embeddings", path + " <" + problem + ">") for path, problem in problems]


def missing_textgen_management_fields(document, contract):
    """Compare TextGen load action bodies with the published request models."""
    schemas = document.get("components", {}).get("schemas", {})
    routes = {r["properties"]["operation"]["const"]: r for r in contract["oneOf"]}
    problems = []
    for operation, name in (("model", "LoadModelRequest"), ("lora", "LoadLorasRequest")):
        upstream = schemas.get(name)
        branches = routes.get(operation, {}).get("allOf", [])
        load = next((b.get("then", {}) for b in branches
                     if b.get("if", {}).get("properties", {}).get("action", {}).get("const") == "load"), {})
        body = load.get("properties", {}).get("body", {})
        if not isinstance(upstream, dict) or not body:
            problems.append((operation, "<missing load schema>"))
            continue
        fields = body.get("properties", {})
        for field in sorted(set(upstream.get("required", [])) - set(body.get("required", []))):
            problems.append((operation, field + " <required>"))
        for field, rule in sorted(upstream.get("properties", {}).items()):
            if field not in fields:
                problems.append((operation, field))
                continue
            for path, problem in nested_field_mismatches(rule, fields[field], document, field):
                problems.append((operation, path + " <" + problem + ">"))
            if missing_non_null_types(primitive_types(rule, document), primitive_types(fields[field])):
                problems.append((operation, field + " <type>"))
    return problems


def missing_sd_response_fields(document, index):
    """Compare upstream JSON responses for the SDK actions that preserve them."""
    schemas = document.get("components", {}).get("schemas", {})
    route = next((r for r in index["routes"] if r["backend"] == "stable-diffusion-webui"
                  and r["operation"] == "stable-diffusion-api"), {})
    actions = route.get("action_response_schemas", {})
    paths = {
        "progress": ("get", "/sdapi/v1/progress"),
        "png-info": ("post", "/sdapi/v1/png-info"),
        "extra-single-image": ("post", "/sdapi/v1/extra-single-image"),
        "extra-batch-images": ("post", "/sdapi/v1/extra-batch-images"),
        "embeddings": ("get", "/sdapi/v1/embeddings"),
        "memory": ("get", "/sdapi/v1/memory"),
        "create-embedding": ("post", "/sdapi/v1/create/embedding"),
        "create-hypernetwork": ("post", "/sdapi/v1/create/hypernetwork"),
        "train-embedding": ("post", "/sdapi/v1/train/embedding"),
        "train-hypernetwork": ("post", "/sdapi/v1/train/hypernetwork"),
    }
    missing = []
    for action, (method, path) in paths.items():
        operation = document.get("paths", {}).get(path, {}).get(method, {})
        ref = (operation.get("responses", {}).get("200", {}).get("content", {})
               .get("application/json", {}).get("schema", {}).get("$ref", ""))
        upstream = schemas.get(ref.removeprefix("#/components/schemas/"), {}).get("properties")
        if not ref.startswith("#/components/schemas/") or upstream is None or action not in actions:
            missing.append((action, "<missing response schema>"))
            continue
        upstream_rule = schemas[ref.removeprefix("#/components/schemas/")]
        for field in sorted(set(upstream) - set(actions[action].get("properties", {}))):
            missing.append((action, field))
        for field in sorted(set(upstream) & set(actions[action].get("properties", {}))):
            for path, problem in missing_response_nulls(upstream[field], actions[action]["properties"][field], document, field):
                missing.append((action, path + " <" + problem + ">"))
        for field, problem in nested_field_mismatches(upstream_rule, actions[action], document):
            entry = (action, field + (" <" + problem + ">" if problem != "missing" else ""))
            if entry not in missing:
                missing.append(entry)
    return missing


def missing_sd_catalog_fields(document, index):
    """Compare array item schemas for Stable Diffusion catalog actions."""
    schemas = document.get("components", {}).get("schemas", {})
    route = next((r for r in index["routes"] if r["backend"] == "stable-diffusion-webui"
                  and r["operation"] == "stable-diffusion-api"), {})
    actions = route.get("action_response_schemas", {})
    catalogs = {
        "samplers": "samplers", "schedulers": "schedulers", "upscalers": "upscalers",
        "latent-upscale-modes": "latent-upscale-modes", "stable-diffusion-webui-models": "sd-models",
        "stable-diffusion-webui-vae": "sd-vae", "hypernetworks": "hypernetworks",
        "face-restorers": "face-restorers", "realesrgan-models": "realesrgan-models",
        "prompt-styles": "prompt-styles", "script-info": "script-info", "extensions": "extensions",
    }
    missing = []
    for action, endpoint in catalogs.items():
        operation = document.get("paths", {}).get("/sdapi/v1/" + endpoint, {}).get("get", {})
        response = (operation.get("responses", {}).get("200", {}).get("content", {})
                    .get("application/json", {}).get("schema", {}))
        ref = response.get("items", {}).get("$ref", "")
        upstream = schemas.get(ref.removeprefix("#/components/schemas/"), {}).get("properties")
        item = actions.get(action, {}).get("items", {})
        if response.get("type") != "array" or not ref.startswith("#/components/schemas/") or upstream is None or not item:
            missing.append((action, "<missing catalog schema>"))
            continue
        upstream_rule = {"type": "object", "properties": upstream}
        ref_name = ref.removeprefix("#/components/schemas/")
        upstream_rule["required"] = schemas[ref_name].get("required", [])
        for field in sorted(set(upstream) - set(item.get("properties", {}))):
            missing.append((action, "items." + field))
        for field in sorted(set(upstream) & set(item.get("properties", {}))):
            for path, problem in missing_response_nulls(upstream[field], item["properties"][field], document, "items." + field):
                missing.append((action, path + " <" + problem + ">"))
        for field, problem in nested_field_mismatches(upstream_rule, item, document, "items"):
            if problem != "missing":
                missing.append((action, field + " <" + problem + ">"))
            elif (action, field) not in missing:
                missing.append((action, field))
    return sorted(set(missing))


def missing_vllm_parse_context_fields(document, contract):
    """Resolve ParseContext explicitly even when GenerateRequest makes it nullable."""
    schemas = document.get("components", {}).get("schemas", {})
    upstream = schemas.get("ParseContext")
    routes = {r["properties"]["operation"]["const"]: r for r in contract.get("oneOf", [])}
    context = routes.get("token-generation", {}).get("properties", {}).get("body", {}).get(
        "properties", {}).get("parse_context", {})
    if upstream is None or not context:
        return [("token-generation", "parse_context <missing schema or route>")]
    return [("token-generation", path + " <" + problem + ">")
            for path, problem in nested_field_mismatches(upstream, context, document, "parse_context")]


def missing_vllm_nested_response_fields(document, index):
    """Check fields in the actual response choices and chat message schemas."""
    schemas = document.get("components", {}).get("schemas", {})
    routes = {r["operation"]: r for r in index["routes"] if r["backend"] == "vllm"}
    missing = []
    for operation, name in (("chat", "ChatCompletionResponseChoice"), ("generate", "CompletionResponseChoice"),
                            ("token-generation", "GenerateTokensChoice")):
        choice = routes.get(operation, {}).get("response_schema", {}).get("properties", {}).get("choices", {}).get("items", {})
        checks = [(name, choice, "choices")]
        if operation == "chat":
            checks.append(("ChatMessage", choice.get("properties", {}).get("message", {}), "choices.message"))
        for schema_name, rule, prefix in checks:
            upstream_schema = schemas.get(schema_name, {})
            upstream = upstream_schema.get("properties", {})
            fields = rule.get("properties", {})
            for field in sorted(set(schemas.get(schema_name, {}).get("required", [])) - set(rule.get("required", []))):
                missing.append((operation, prefix + "." + field + " <required>"))
            for field, upstream_rule in sorted(upstream.items()):
                if field not in fields:
                    missing.append((operation, prefix + "." + field))
                    continue
                expected, actual = primitive_types(upstream_rule, document), primitive_types(fields[field])
                if missing_non_null_types(expected, actual):
                    missing.append((operation, prefix + "." + field + " <type>"))
                for path, problem in nested_field_mismatches(upstream_rule, fields[field], document, prefix + "." + field):
                    missing.append((operation, path + " <" + problem + ">"))
    decision = routes.get("decision", {}).get("response_schema", {}).get("properties", {})
    answers = decision.get("answers", {}).get("items", {}).get("anyOf", [])
    for name in ("PredicateAnswer", "ChoiceAnswer", "ScoreAnswer"):
        tag = {"PredicateAnswer": "predicate", "ChoiceAnswer": "choice", "ScoreAnswer": "score"}[name]
        answer = next((a for a in answers if a.get("properties", {}).get("type", {}).get("const") == tag), {})
        fields = answer.get("properties", {})
        for field in sorted(set(schemas.get(name, {}).get("required", [])) - set(answer.get("required", []))):
            missing.append(("decision", name + "." + field + " <required>"))
        for field, rule in sorted(schemas.get(name, {}).get("properties", {}).items()):
            if field not in fields:
                missing.append(("decision", name + "." + field))
                continue
            expected, actual = primitive_types(rule, document), primitive_types(fields[field])
            if missing_non_null_types(expected, actual):
                missing.append(("decision", name + "." + field + " <type>"))
            for path, problem in nested_field_mismatches(rule, fields[field], document, name + "." + field):
                missing.append(("decision", path + " <" + problem + ">"))
            for path, problem in missing_response_nulls(rule, fields[field], document, name + "." + field):
                missing.append(("decision", path + " <" + problem + ">"))
    usage = decision.get("usage", {})
    for name, rule, prefix in (
        ("OpenAIDecisionUsage", usage, "usage"),
        ("InputTokensDetails", usage.get("properties", {}).get("input_tokens_details", {}), "usage.input_tokens_details"),
        ("OutputTokensDetails", usage.get("properties", {}).get("output_tokens_details", {}), "usage.output_tokens_details")):
        fields = rule.get("properties", {})
        for field in sorted(set(schemas.get(name, {}).get("required", [])) - set(rule.get("required", []))):
            missing.append(("decision", prefix + "." + field + " <required>"))
        for field, rule in sorted(schemas.get(name, {}).get("properties", {}).items()):
            if field not in fields:
                missing.append(("decision", prefix + "." + field))
                continue
            expected, actual = primitive_types(rule, document), primitive_types(fields[field])
            if missing_non_null_types(expected, actual):
                missing.append(("decision", prefix + "." + field + " <type>"))
            for path, problem in nested_field_mismatches(rule, fields[field], document, prefix + "." + field):
                missing.append(("decision", path + " <" + problem + ">"))
            for path, problem in missing_response_nulls(rule, fields[field], document, prefix + "." + field):
                missing.append(("decision", path + " <" + problem + ">"))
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
        branch = next((a.get("then", {}) for a in question.get("allOf", [])
                       if a.get("if", {}).get("properties", {}).get("type", {}).get("const") == discriminator), {})
        checks.append((name, {"properties": question.get("properties", {}) | branch.get("properties", {}),
                              "required": question.get("required", []) + branch.get("required", [])}, "questions"))
    checks += [("DecisionInputMessage", message, "input"), ("DecisionInputText", part, "input.content")]
    for name, container, prefix in (("ChoiceOption", "choices", "questions.choices"),
                                     ("ScoreLevel", "levels", "questions.levels")):
        branch = next((a.get("then", {}).get("properties", {}).get(container, {})
                       for a in question.get("allOf", [])
                       if container in a.get("then", {}).get("properties", {})), {})
        checks.append((name, branch.get("items", {}), prefix))
    missing = []
    for name, rule, prefix in checks:
        upstream_schema = schemas.get(name, {})
        upstream = upstream_schema.get("properties")
        if upstream is None:
            missing.append(("decision", name + ".<missing schema>"))
            continue
        fields = rule.get("properties", {})
        for field in sorted(set(upstream_schema.get("required", [])) - set(rule.get("required", []))):
            missing.append(("decision", prefix + "." + field + " <required>"))
        for field, upstream_rule in sorted(upstream.items()):
            if field not in fields:
                missing.append(("decision", prefix + "." + field))
                continue
            expected, actual = primitive_types(upstream_rule, document), primitive_types(fields[field])
            if missing_non_null_types(expected, actual):
                missing.append(("decision", prefix + "." + field + " <type>"))
            for path, problem in nested_field_mismatches(upstream_rule, fields[field], document, prefix + "." + field):
                missing.append(("decision", path + " <" + problem + ">"))
    return missing


def missing_vllm_systemone_request_fields(document, contract):
    """Check nested System One fields and directly comparable JSON types."""
    schemas = document.get("components", {}).get("schemas", {})
    route = next((r.get("properties", {}) for r in contract.get("oneOf", [])
                  if r.get("properties", {}).get("operation", {}).get("const") == "systemone"), {})
    body = route.get("body", {}).get("properties", {})
    question = body.get("questions", {}).get("additionalProperties", {})
    checks = (("StructuredDecisionRequest", route.get("body", {}), "body"), ("QuestionSpec", question, "questions"))
    problems = []
    for name, rule_schema, prefix in checks:
        fields = rule_schema.get("properties", {})
        upstream_schema = schemas.get(name, {})
        upstream = upstream_schema.get("properties")
        if upstream is None:
            problems.append(("systemone", prefix + ".<missing schema>"))
            continue
        for field in sorted(set(upstream_schema.get("required", [])) - set(rule_schema.get("required", []))):
            problems.append(("systemone", prefix + "." + field + " <required>"))
        for field, rule in sorted(upstream.items()):
            if field not in fields:
                problems.append(("systemone", prefix + "." + field))
                continue
            expected, actual = primitive_types(rule, document), primitive_types(fields[field])
            if missing_non_null_types(expected, actual):
                problems.append(("systemone", prefix + "." + field + " <type>"))
            if name == "StructuredDecisionRequest" and field == "questions":
                upstream_item = rule.get("additionalProperties", {})
                sdk_item = fields[field].get("additionalProperties", {})
                for path, problem in nested_field_mismatches(upstream_item, sdk_item, document, "questions.*"):
                    problems.append(("systemone", path + " <" + problem + ">"))
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("captures", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
    parser.add_argument("--vllm-sdk-contract", type=pathlib.Path)
    parser.add_argument("--textgen-sdk-contract", type=pathlib.Path)
    parser.add_argument("--sd-sdk-contract", type=pathlib.Path)
    parser.add_argument("--style-sdk-contract", type=pathlib.Path)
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
        if path.stem == "style-bert-vits2" and args.style_sdk_contract:
            contract = json.loads(args.style_sdk_contract.read_text(encoding="utf-8-sig"))
            common = json.loads(args.style_sdk_contract.with_name("common.json").read_text(encoding="utf-8-sig"))
            fields = style_voice_query_fields(document, contract, common)
            for field, problem in fields:
                print("Style voice SDK query:", field, problem)
            failed |= bool(fields)
        contract_path = {"vllm": args.vllm_sdk_contract, "text-generation-webui": args.textgen_sdk_contract,
                         "stable-diffusion-webui": args.sd_sdk_contract}.get(path.stem)
        if contract_path:
            contract = json.loads(contract_path.read_text(encoding="utf-8-sig"))
            mismatches = mismatched_sdk_types(document, contract, path.stem, require_all=True)
            for operation, field, types in mismatches:
                print("Missing SDK type:", operation, field, ", ".join(types))
            failed |= bool(mismatches)
        if path.stem == "vllm" and args.vllm_sdk_contract:
            contract = json.loads(args.vllm_sdk_contract.read_text(encoding="utf-8-sig"))
            common = json.loads(args.vllm_sdk_contract.with_name("common.json").read_text(encoding="utf-8-sig"))
            fields = missing_sdk_fields(document, contract, common)
            fields += missing_sdk_required_fields(document, contract, path.stem, common)
            index = json.loads(args.vllm_sdk_contract.with_name("index.json").read_text(encoding="utf-8-sig"))
            fields += missing_sdk_response_fields(document, index)
            fields += missing_vllm_nested_response_fields(document, index)
            fields += missing_vllm_parse_context_fields(document, contract)
            fields += missing_vllm_decision_request_fields(document, contract)
            fields += missing_vllm_systemone_request_fields(document, contract)
            for operation, field in fields:
                print("Missing SDK field:", operation, field)
            failed |= bool(fields)
        if path.stem == "text-generation-webui" and args.textgen_sdk_contract:
            contract = json.loads(args.textgen_sdk_contract.read_text(encoding="utf-8-sig"))
            common = json.loads(args.textgen_sdk_contract.with_name("common.json").read_text(encoding="utf-8-sig"))
            fields = missing_sdk_fields(document, contract, common, path.stem)
            fields += missing_sdk_required_fields(document, contract, path.stem, common)
            index = json.loads(args.textgen_sdk_contract.with_name("index.json").read_text(encoding="utf-8-sig"))
            fields += missing_sdk_response_fields(document, index, path.stem)
            fields += missing_textgen_embedding_item_fields(document, index)
            fields += missing_textgen_management_fields(document, contract)
            for operation, field in fields:
                print("Missing SDK field:", operation, field)
            failed |= bool(fields)
        if path.stem == "stable-diffusion-webui" and args.sd_sdk_contract:
            contract = json.loads(args.sd_sdk_contract.read_text(encoding="utf-8-sig"))
            common = json.loads(args.sd_sdk_contract.with_name("common.json").read_text(encoding="utf-8-sig"))
            fields = missing_sdk_fields(document, contract, common, path.stem)
            fields += missing_sd_img2img_fields(document, contract)
            index = json.loads(args.sd_sdk_contract.with_name("index.json").read_text(encoding="utf-8-sig"))
            fields += missing_sd_response_fields(document, index)
            fields += missing_sd_catalog_fields(document, index)
            for operation, field in fields:
                print("Missing SDK field:", operation, field)
            failed |= bool(fields)
    return failed


if __name__ == "__main__":
    raise SystemExit(main())
