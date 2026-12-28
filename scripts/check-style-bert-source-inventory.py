"""Compare Style-Bert-VITS2 server and editor route declarations with the inventory."""
import argparse
import ast
import importlib.util
import json
import pathlib
import re

spec = importlib.util.spec_from_file_location("inventory", pathlib.Path(__file__).with_name("check-openapi-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


def declared_routes(source, receiver, prefix=""):
    routes = set()
    for node in ast.walk(ast.parse(source)):
        if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                and isinstance(node.func.value, ast.Name) and node.func.value.id == receiver
                and node.args and isinstance(node.args[0], ast.Constant)
                and isinstance(node.args[0].value, str) and node.args[0].value.startswith("/")):
            continue
        method = node.func.attr
        methods = [method] if method in inventory.METHODS else []
        if method == "api_route":
            methods = ["get"]  # FastAPI defaults to GET.
            for keyword in node.keywords:
                if keyword.arg == "methods" and isinstance(keyword.value, (ast.List, ast.Tuple)):
                    methods = [item.value.lower() for item in keyword.value.elts
                               if isinstance(item, ast.Constant) and isinstance(item.value, str)]
        routes.update((method, prefix + node.args[0].value) for method in methods if method in inventory.METHODS)
    return routes


def router_prefix(source, receiver):
    prefixes = []
    for node in ast.walk(ast.parse(source)):
        if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                and node.func.attr == "include_router" and node.args
                and isinstance(node.args[0], ast.Name) and node.args[0].id == receiver):
            continue
        prefix = next((keyword.value for keyword in node.keywords if keyword.arg == "prefix"), ast.Constant(""))
        if not isinstance(prefix, ast.Constant) or not isinstance(prefix.value, str):
            raise ValueError("Dynamic router prefix requires runtime inspection")
        prefixes.append(prefix.value)
    if len(prefixes) != 1:
        raise ValueError("Expected one router inclusion")
    return prefixes[0]


def documented_routes(text):
    routes = set()
    for line in text.splitlines():
        cells = re.split(r"(?<!\\)\|", line)
        if len(cells) < 7 or not cells[2].strip().lower().startswith("style-bert-vits2"):
            continue
        for methods, path in inventory.ROUTE.findall(cells[3]) + inventory.MULTI_ROUTE.findall(cells[3]):
            routes.update((method, path.split("?")[0]) for method in methods.lower().split("/"))
    return routes


def editor_model_fields(source, class_name):
    """Read declared Pydantic fields without importing the upstream server."""
    classes = [node for node in ast.parse(source).body
               if isinstance(node, ast.ClassDef) and node.name == class_name]
    if len(classes) != 1:
        raise ValueError("Expected one editor model: " + class_name)
    fields = {}
    for node in classes[0].body:
        if isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name):
            fields[node.target.id] = (ast.unparse(node.annotation), node.value is None)
    if not fields:
        raise ValueError("No fields in editor model: " + class_name)
    return fields


def editor_schema_differences(source, contract):
    models = {"TextRequest": "/api/g2p", "SynthesisRequest": "/api/synthesis",
              "MultiSynthesisRequest": "/api/multi_synthesis", "UserDictWordRequest": "/api/user_dict_word"}
    types = {"str": "string", "int": "integer", "float": "number", "Optional[str]": "string", "Languages": "string",
             "list[MoraTone]": "array", "list[SynthesisRequest]": "array"}
    issues = []
    for model, route in models.items():
        fields = editor_model_fields(source, model)
        schema = contract.get(route, {})
        properties = schema.get("properties", {})
        for name in sorted(set(fields) | set(properties)):
            if name not in fields or name not in properties:
                issues.append((route, name, "field"))
                continue
            annotation, required = fields[name]
            expected = types.get(annotation)
            actual = properties[name].get("type")
            if annotation == "Languages" and properties[name].get("enum") == ["JP", "EN", "ZH"]:
                actual = "string"
            if expected is None or not (actual == expected or isinstance(actual, list) and expected in actual):
                issues.append((route, name, "type"))
            if required != (name in schema.get("required", [])):
                issues.append((route, name, "required"))
    if contract.get("/api/normalize") != contract.get("/api/g2p"):
        issues.append(("/api/normalize", "text", "shared text schema"))
    mora = editor_model_fields(source, "MoraTone")
    synthesis = contract.get("/api/synthesis", {}).get("properties", {}).get("moraToneList", {}).get("items", {})
    if set(mora) != set(synthesis.get("properties", {})):
        issues.append(("/api/synthesis", "moraToneList", "fields"))
    for name, (annotation, required) in mora.items():
        field = synthesis.get("properties", {}).get(name, {})
        if field.get("type") != types.get(annotation) and not (
                annotation == "int" and field.get("enum") == [0, 1]):
            issues.append(("/api/synthesis", "moraToneList." + name, "type"))
        if required != (name in synthesis.get("required", [])):
            issues.append(("/api/synthesis", "moraToneList." + name, "required"))
    multi = contract.get("/api/multi_synthesis", {}).get("properties", {}).get("lines", {}).get("items")
    expected_multi = json.loads(json.dumps(contract.get("/api/synthesis")))
    if isinstance(expected_multi, dict) and "speaker" in expected_multi.get("properties", {}):
        expected_multi["properties"]["speaker"] = {"type": "null"}
    if multi != expected_multi:
        issues.append(("/api/multi_synthesis", "lines", "item schema"))
    return issues


def editor_speaker_differences(source):
    functions = {node.name: node for node in ast.parse(source).body
                 if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef))}
    issues = []
    for name, expected in (("synthesis", True), ("multi_synthesis", False)):
        function = functions.get(name)
        calls = [] if function is None else [
            node for node in ast.walk(function) if isinstance(node, ast.Call)
            and isinstance(node.func, ast.Attribute) and node.func.attr == "infer"]
        if len(calls) != 1 or any(keyword.arg == "speaker_id" for keyword in calls[0].keywords) != expected:
            issues.append(("/api/" + name, "speaker", "inference mapping"))
    return issues


def editor_response_differences(source, models_source, words_source, responses):
    """Compare Editor JSON response fields with the upstream model declarations."""
    models = [
        (source, "MoraTone", "/api/g2p", "items"),
        (models_source, "TTSModelInfo", "/api/models_info", "items"),
        (words_source, "UserDictWord", "/api/user_dict", "additionalProperties"),
    ]
    types = {"str": "string", "int": "integer", "list[str]": "array", "Optional[int]": "integer"}
    issues = []
    for text, model, route, container in models:
        fields = editor_model_fields(text, model)
        item = responses.get(route, {}).get(container, {})
        properties = item.get("properties", {})
        for name in sorted(set(fields) | set(properties)):
            if name not in fields or name not in properties:
                issues.append((route, name, "field"))
                continue
            expected = types.get(fields[name][0])
            if expected is None or properties[name].get("type") != expected:
                issues.append((route, name, "type"))
            # These handlers serialize complete models. UserDictWord's
            # validator computes mora_count when it is absent.
            if name not in item.get("required", []):
                issues.append((route, name, "required"))
    return issues


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
    parser.add_argument("--sdk-index", type=pathlib.Path)
    args = parser.parse_args()
    server = (args.source / "server_fastapi.py").read_text(encoding="utf-8-sig")
    editor = (args.source / "server_editor.py").read_text(encoding="utf-8-sig")
    routes = declared_routes(server, "app") | declared_routes(editor, "router", router_prefix(editor, "router"))
    if not routes:
        raise ValueError("No Style-Bert-VITS2 routes found")
    missing = routes - documented_routes(args.inventory.read_text(encoding="utf-8-sig"))
    print("Style-Bert-VITS2 declared routes:", len(routes), "missing:", len(missing))
    for method, path in sorted(missing):
        print(method.upper(), path)
    differences = []
    if args.sdk_index:
        index = json.loads(args.sdk_index.read_text(encoding="utf-8-sig"))
        route = next(r for r in index["routes"] if r["backend"] == "style-bert-vits2" and r["operation"] == "request")
        differences = editor_schema_differences(editor, route.get("path_request_schemas", {}))
        differences += editor_speaker_differences(editor)
        models = (args.source / "style_bert_vits2/tts_model.py").read_text(encoding="utf-8-sig")
        words = (args.source / "style_bert_vits2/nlp/japanese/user_dict/word_model.py").read_text(encoding="utf-8-sig")
        differences += editor_response_differences(editor, models, words, route.get("path_response_schemas", {}))
        for path, field, problem in differences:
            print("Editor SDK schema:", path, field, problem)
    return bool(missing or differences)


if __name__ == "__main__":
    raise SystemExit(main())
