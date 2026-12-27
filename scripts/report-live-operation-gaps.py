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
    successful = [item for item in passed
                  if item.get("kind") in ("hermit_operation", "dll_operation")]
    live = [item for item in successful if item.get("environment") == "local_server"]
    if live:
        return "local_success"
    if successful:
        return "conditional_success"
    if any(item.get("kind") == "expected_error" for item in passed):
        return "expected_error_only"
    return "no_success"


def classify_dll(evidence):
    passed = [item for item in evidence if item.get("status") == "passed"]
    # An operation probe may verify rejection rather than a successful route.
    if any(item.get("expected_behavior") == "permanently_unsupported" for item in passed):
        return "verified_unsupported"
    successful = [item for item in passed if item.get("kind") == "dll_operation"
                  and item.get("expected_behavior") != "permanently_unsupported"]
    if any(item.get("environment") == "local_server" for item in successful):
        return "local_success"
    if successful:
        return "conditional_success"
    if any(item.get("kind") == "expected_error" and (item.get("check", "").startswith("dll_")
           or "dll" in item.get("backend", "").split("-"))
           for item in passed):
        return "expected_error_only"
    return "no_success"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--gaps", action="store_true", help="List IDs without a local success")
    parser.add_argument("--dll-gaps", action="store_true", help="List IDs without a local DLL success")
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
    dll_counts = collections.Counter()
    for identifier in ids:
        if identifier in retired:
            counts["retired_duplicate"] += 1
            continue
        status = classify(evidence.get(identifier, []))
        dll_status = classify_dll(evidence.get(identifier, []))
        dll_counts[dll_status] += 1
        counts[status] += 1
        if args.gaps and status != "local_success":
            environments = sorted({item["environment"] for item in evidence.get(identifier, [])})
            print(identifier, status, ",".join(environments) or "none")
        if args.dll_gaps and dll_status != "local_success":
            environments = sorted({item["environment"] for item in evidence.get(identifier, [])
                                   if item.get("kind") == "dll_operation"})
            print(identifier, "dll_" + dll_status, ",".join(environments) or "none")
    print("Inventory IDs", len(ids))
    for status in ("local_success", "conditional_success", "verified_unsupported",
                   "expected_error_only", "no_success", "retired_duplicate"):
        print(status, counts[status])
    print("Local success is evidence for at least one route, not all routes or conditions.")
    print("DLL evidence (active IDs only)")
    for status in ("local_success", "conditional_success", "verified_unsupported",
                   "expected_error_only", "no_success"):
        print(status, dll_counts[status])


if __name__ == "__main__":
    main()
