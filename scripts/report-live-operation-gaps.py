"""Report gaps in live evidence without treating fixtures or errors as success."""
import argparse
import collections
import json
import pathlib
import re


def classify(evidence):
    passed = [item for item in evidence if item.get("status") == "passed"]
    if any(item.get("expected_behavior") == "permanently_unsupported" for item in passed):
        return "verified_unsupported"
    successful = [item for item in passed if item.get("kind") != "expected_error"]
    live = [item for item in successful if item.get("environment") == "local_server"]
    if live:
        return "local_success"
    if successful:
        return "conditional_success"
    if passed:
        return "expected_error_only"
    return "no_success"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--gaps", action="store_true", help="List IDs without a local success")
    args = parser.parse_args()
    root = pathlib.Path(__file__).resolve().parent.parent
    inventory = (root / "docs/BACKEND_WEB_API_COVERAGE.md").read_text(encoding="utf-8-sig")
    ids = re.findall(r"^\| ([A-Z]+-\d{3}) \|", inventory, re.MULTILINE)
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate inventory IDs")
    rows = json.loads((root / "docs/LIVE_OPERATION_EVIDENCE.json").read_text(encoding="utf-8-sig"))
    evidence = {row["id"]: row["evidence"] for row in rows}
    if len(evidence) != len(rows) or set(evidence) - set(ids):
        raise ValueError("Evidence IDs do not match the inventory")
    retired = {"LCP-028", "LCP-046", "KC-040"}
    counts = collections.Counter()
    for identifier in ids:
        if identifier in retired:
            counts["retired_duplicate"] += 1
            continue
        status = classify(evidence.get(identifier, []))
        counts[status] += 1
        if args.gaps and status != "local_success":
            environments = sorted({item["environment"] for item in evidence.get(identifier, [])})
            print(identifier, status, ",".join(environments) or "none")
    print("Inventory IDs", len(ids))
    for status in ("local_success", "conditional_success", "verified_unsupported",
                   "expected_error_only", "no_success", "retired_duplicate"):
        print(status, counts[status])
    print("Local success is evidence for at least one route, not all routes or conditions.")


if __name__ == "__main__":
    main()
