"""Compare built-in ComfyUI Python route declarations with the API inventory.

This source check does not import or start ComfyUI. Dynamic extension routes and
static mounts require separate runtime evidence.
"""
import argparse
import ast
import importlib.util
import pathlib
import re

spec = importlib.util.spec_from_file_location("inventory", pathlib.Path(__file__).with_name("check-openapi-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)

MODULES = ("server.py", "app/app_settings.py", "app/user_manager.py", "app/subgraph_manager.py",
           "app/model_manager.py", "app/custom_node_manager.py", "app/node_replace_manager.py", "app/chat.py")


def declared_routes(source, prefix=""):
    tree = ast.parse(source)
    routes = set()
    for node in ast.walk(tree):
        # Some modules register handlers with routes.get(path)(handler).
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Call):
            node = node.func
        if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                and node.func.attr in inventory.METHODS and node.args
                and isinstance(node.args[0], ast.Constant) and isinstance(node.args[0].value, str)):
            continue
        receiver = node.func.value
        if not (isinstance(receiver, ast.Name) and receiver.id == "routes"
                or isinstance(receiver, ast.Attribute) and receiver.attr == "routes"):
            continue
        path = node.args[0].value
        if path.startswith("/"):
            routes.add((node.func.attr, prefix + path))
    return routes


def documented_comfy_routes(text):
    routes = set()
    for line in text.splitlines():
        cells = re.split(r"(?<!\\)\|", line)
        if len(cells) < 7 or not cells[2].strip().startswith("comfyui"):
            continue
        for methods, path in inventory.ROUTE.findall(cells[3]) + inventory.MULTI_ROUTE.findall(cells[3]):
            for method in methods.lower().split("/"):
                routes.add((method, path.split("?", 1)[0]))
    return routes


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
    args = parser.parse_args()
    known = documented_comfy_routes(args.inventory.read_text(encoding="utf-8-sig"))
    declared = set()
    for module in MODULES:
        declared.update(declared_routes((args.source / module).read_text(encoding="utf-8-sig")))
    declared.update(declared_routes((args.source / "api_server/routes/internal/internal_routes.py").read_text(encoding="utf-8-sig"), "/internal"))
    # The root HTML page is a static frontend resource, covered by the fallback.
    missing = declared - known - {("get", "/")}
    print("ComfyUI declared routes:", len(declared), "missing:", len(missing))
    for method, path in sorted(missing):
        print(method.upper(), path)
    return bool(missing)


if __name__ == "__main__":
    raise SystemExit(main())
