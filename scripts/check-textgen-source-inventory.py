"""Compare Text Generation Web UI API route declarations with the inventory."""
import argparse
import ast
import importlib.util
import pathlib

spec = importlib.util.spec_from_file_location("inventory", pathlib.Path(__file__).with_name("check-openapi-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)


def declared_routes(source):
    routes = set()
    for node in ast.walk(ast.parse(source)):
        if (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                and isinstance(node.func.value, ast.Name) and node.func.value.id == "app"
                and node.func.attr in inventory.METHODS and node.args
                and isinstance(node.args[0], ast.Constant) and isinstance(node.args[0].value, str)
                and node.args[0].value.startswith("/")):
            routes.add((node.func.attr, node.args[0].value))
    return routes


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path, help="TextGen modules/api directory")
    parser.add_argument("inventory", type=pathlib.Path)
    args = parser.parse_args()
    routes = set()
    for file in sorted(args.source.glob("*.py")):
        routes.update(declared_routes(file.read_text(encoding="utf-8-sig")))
    if not routes:
        raise ValueError("No TextGen API routes found")
    known = inventory.documented_routes(args.inventory.read_text(encoding="utf-8-sig"), "text-generation-webui")
    missing = routes - known
    print("TextGen declared routes:", len(routes), "missing:", len(missing))
    for method, path in sorted(missing):
        print(method.upper(), path)
    return bool(missing)


if __name__ == "__main__":
    raise SystemExit(main())
