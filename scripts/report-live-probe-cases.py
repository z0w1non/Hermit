"""Report fingerprint-bound results for configured live probes, including repeated IDs."""
import argparse
import collections
import json
import pathlib

from live_evidence_groups import (EVIDENCE_ALIASES, evidence_group, matches_case_fingerprint, probe_case_status,
                                  resolve_case_indices, superseded_result)


def collect_cases(groups, evidence):
    attempts = collections.defaultdict(list)
    for file in sorted(evidence.glob("*-operations.json")):
        data = json.loads(file.read_text(encoding="utf-8-sig"))
        name = file.name.removesuffix("-operations.json")
        group = evidence_group(name, data["backend"], data["results"], groups)
        if group not in groups:
            continue
        backend = data["backend"] if group.startswith("dll-live-") else None
        cases = groups[group]
        for index, result in zip(resolve_case_indices(cases, data["results"], backend), data["results"]):
            if index is not None and matches_case_fingerprint(result, cases[index]):
                if result.get("valid") is False and superseded_result(evidence, name, result, groups):
                    continue
                attempts[group, index].append(result)
    return [(group, index, case["id"], probe_case_status(case, attempts[group, index]))
            for group, cases in groups.items() if group not in EVIDENCE_ALIASES
            for index, case in enumerate(cases) if not case.get("seed")]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("evidence", type=pathlib.Path)
    parser.add_argument("--details", action="store_true", help="List cases without a bound pass")
    args = parser.parse_args()
    if not args.evidence.is_dir():
        parser.error("evidence directory does not exist")
    groups = json.loads(pathlib.Path(__file__).with_name("live-operation-cases.json").read_text(encoding="utf-8-sig"))
    rows = collect_cases(groups, args.evidence)
    counts = collections.Counter(status for _, _, _, status in rows)
    print("Configured probes", len(rows))
    for status in ("passed", "failed", "unverified", "pending"):
        print(status, counts[status])
    if args.details:
        for group, index, identifier, status in rows:
            if status != "passed":
                print(group, index, identifier, status)
    print("Counts describe configured probes only; a pass may verify an expected rejection or fixture.")
    return int(bool(counts["failed"] or counts["unverified"]))


if __name__ == "__main__":
    raise SystemExit(main())
