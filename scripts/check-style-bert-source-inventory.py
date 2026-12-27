"""Compare Style-Bert-VITS2 server and editor route declarations with the inventory."""
import argparse
import ast
import importlib.util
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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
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
    return bool(missing)


if __name__ == "__main__":
    raise SystemExit(main())
