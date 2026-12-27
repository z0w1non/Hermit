"""Compare Ollama's Gin route registrations with the API inventory."""
import argparse
import importlib.util
import pathlib
import re

spec = importlib.util.spec_from_file_location("inventory", pathlib.Path(__file__).with_name("check-openapi-inventory.py"))
inventory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inventory)

REGISTRATION = re.compile(r'\br\.(GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|Any)\(\s*"([^"\n]+)"')
PARAMETER = re.compile(r":([A-Za-z_][A-Za-z_0-9]*)|\*([A-Za-z_][A-Za-z_0-9]*)")


def normalize(path):
    return PARAMETER.sub(lambda m: "{" + (m[1] or m[2]) + "}", path)


def declared_routes(source):
    # Limit inspection to the route constructor, excluding handler implementations.
    section = source.split("func (s *Server) GenerateRoutes()", 1)
    if len(section) != 2:
        raise ValueError("Ollama GenerateRoutes not found")
    section = section[1].split("return r, nil", 1)[0]
    routes = {(method.upper(), normalize(path)) for method, path in REGISTRATION.findall(section)}
    if 'r.Any(proxy.CodexDesktopPathPrefix+"/*path"' in section:
        routes.add(("ANY", "/api/codex/{path}"))
    if not routes:
        raise ValueError("No Ollama routes found")
    return routes


def documented_routes(text):
    routes = set()
    for line in text.splitlines():
        cells = re.split(r"(?<!\\)\|", line)
        if len(cells) < 7 or not (cells[2].strip() == "ollama" or cells[2].strip().startswith("ollama ")):
            continue
        for methods, path in inventory.ROUTE.findall(cells[3]) + inventory.MULTI_ROUTE.findall(cells[3]):
            for method in methods.upper().split("/"):
                routes.add((method, normalize(path.split("?", 1)[0])))
        # Some existing rows identify the alternate method in prose.
        head = re.search(r"GET `([^`]+)` \(HEAD method\)", cells[3])
        if head:
            routes.add(("HEAD", normalize(head[1])))
        for path in re.findall(r"\bANY\s+(/[\w/]*\*\w+)", cells[3]):
            routes.add(("ANY", normalize(path)))
    return routes


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path)
    parser.add_argument("inventory", type=pathlib.Path)
    args = parser.parse_args()
    declared = declared_routes(args.source.read_text(encoding="utf-8-sig"))
    known = documented_routes(args.inventory.read_text(encoding="utf-8-sig"))
    missing = declared - known
    print("Ollama declared routes:", len(declared), "missing:", len(missing))
    for method, path in sorted(missing):
        print(method, path)
    return bool(missing)


if __name__ == "__main__":
    raise SystemExit(main())
