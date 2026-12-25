"""Check named Google Test references in the backend API inventory."""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
REFERENCE = re.compile(r"\b([A-Za-z_]\w*)\.([A-Za-z_]\w*)")
TEST = re.compile(r"\bTEST(?:_F|_P)?\s*\(\s*(\w+)\s*,\s*(\w+)\s*\)")
ROW = re.compile(r"^\| ([A-Z]+-\d+) \|")


def missing_references(inventory, source_tests):
    suites = {suite for suite, _ in source_tests} | {"ExceptionSafeMain"}
    references = set()
    for line in inventory.splitlines():
        row = ROW.match(line)
        if not row:
            continue
        for suite, name in REFERENCE.findall(line):
            if suite in suites or name.startswith(("maps_", "validates_", "rejects_", "routes_")):
                references.add((row[1], suite, name))
    missing = sorted((identifier, suite, name) for identifier, suite, name in references
                     if (suite, name) not in source_tests)
    return references, missing


def main():
    source_tests = set()
    for file in (ROOT / "test").rglob("*.cpp"):
        source_tests.update(TEST.findall(file.read_text(encoding="utf-8-sig")))
    inventory = (ROOT / "docs/BACKEND_WEB_API_COVERAGE.md").read_text(encoding="utf-8-sig")
    references, missing = missing_references(inventory, source_tests)
    for identifier, suite, name in missing:
        print(identifier, suite + "." + name)
    print(f"{len(references)} named test references, {len(missing)} missing")
    return bool(missing)


if __name__ == "__main__":
    raise SystemExit(main())
