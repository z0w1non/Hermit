"""Compare SDK structural validation with jsonschema Draft 2020-12, offline."""
import argparse
import json
from pathlib import Path
from urllib.parse import quote

from jsonschema import Draft202012Validator
from referencing import Registry, Resource
from referencing.jsonschema import DRAFT202012


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("cases", type=Path)
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent.parent / "library/contracts"
    documents = {p.name: json.loads(p.read_text(encoding="utf-8")) for p in directory.glob("*.json")}
    registry = Registry().with_resources(
        ((directory / name).as_uri(), Resource.from_contents(doc, default_specification=DRAFT202012))
        for name, doc in documents.items())
    validators = {}
    for name, doc in documents.items():
        if name == "index.json" or name == "abi-v1.json":
            continue
        Draft202012Validator.check_schema(doc)
        validators[name] = Draft202012Validator({"$ref": (directory / name).as_uri()}, registry=registry)
    response_count = 0
    for route in documents["index.json"]["routes"]:
        schemas = [route.get("response_schema"), *route.get("action_response_schemas", {}).values(),
                   *route.get("path_response_schemas", {}).values()]
        for schema in filter(None, schemas):
            Draft202012Validator.check_schema(schema)
            response_count += 1
    count = failures = 0
    with args.cases.open(encoding="utf-8-sig") as stream:
        for line in stream:
            case = json.loads(line)
            count += 1
            if "response_schema" in case:
                Draft202012Validator.check_schema(case["response_schema"])
                actual = Draft202012Validator(case["response_schema"], registry=registry).is_valid(case["value"])
            elif "pointer" in case:
                uri = (directory / case["schema"]).as_uri() + "#" + quote(case["pointer"], safe="/~")
                actual = Draft202012Validator({"$ref": uri}, registry=registry).is_valid(case["value"])
            else:
                actual = validators[case["schema"]].is_valid(case["value"])
            if actual != case["valid"]:
                failures += 1
                if failures <= 20:
                    print("Mismatch", count, case.get("schema", "response"),
                          "SDK", case["valid"], "Draft202012", actual)
    print(f"{count} structural cases; {failures} mismatches; {response_count} response schemas checked")
    return bool(failures or not count)


if __name__ == "__main__":
    raise SystemExit(main())
