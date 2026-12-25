"""Compare published evidence coverage with a freshly generated summary."""
import argparse
import json
import pathlib


def coverage(path):
    rows = json.loads(path.read_text(encoding="utf-8-sig"))
    result = set()
    for row in rows:
        for evidence in row["evidence"]:
            result.add((row["id"], evidence["kind"], evidence["status"]))
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("published", type=pathlib.Path)
    parser.add_argument("generated", type=pathlib.Path)
    args = parser.parse_args()
    published, generated = coverage(args.published), coverage(args.generated)
    missing, extra = published - generated, generated - published
    for label, differences in (("missing", missing), ("extra", extra)):
        for identifier, kind, status in sorted(differences):
            print(label, identifier, kind, status)
    print(f"{len(published)} published, {len(generated)} generated evidence classifications")
    return bool(missing or extra)


if __name__ == "__main__":
    raise SystemExit(main())
