"""Compare captured OpenAPI paths with the documented backend inventory."""
import argparse
import json
import pathlib
import re

METHODS = {"get", "post", "put", "patch", "delete", "head", "options", "trace"}
ROUTE = re.compile(r"\b(GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|TRACE)\s+`([^`]+)`")
MULTI_ROUTE = re.compile(r"\b((?:GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|TRACE)(?:/(?:GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|TRACE))+)[ ]+`([^`]+)`")


def documented_routes(text, backend):
    routes = set()
    for line in text.splitlines():
        cells = line.split("|")
        if len(cells) < 7 or cells[2].strip() != backend:
            continue
        # Only the method/path column establishes inventory coverage.
        matches = ROUTE.findall(cells[3]) + MULTI_ROUTE.findall(cells[3])
        for methods, path in matches:
            for method in methods.lower().split("/"):
                routes.add((method, path))
                if backend == "stable-diffusion-webui" and path.startswith("/") and not path.startswith("/sdapi/"):
                    routes.add((method, "/sdapi/v1" + path))
    return routes


def missing_routes(document, inventory, backend):
    known = documented_routes(inventory, backend)
    return sorted((method, path) for path, entry in document.get("paths", {}).items()
                  for method in entry if method in METHODS and (method, path) not in known)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("captures", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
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
    return failed


if __name__ == "__main__":
    raise SystemExit(main())
